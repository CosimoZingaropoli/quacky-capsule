// Orologio BM8563 (compatibile con il PCF8563) sul bus I2C interno.
//
// Registri usati:
//   0x00 controllo 1      sempre 0 (orologio in marcia)
//   0x01 controllo 2      bit 3 AF (allarme scattato), bit 2 TF (timer scaduto),
//                         bit 1 AIE e bit 0 TIE (abilitano la linea INT, che accende la scheda)
//   0x02..0x08            secondi (bit 7 = VL, "ho perso il conto"), minuti, ore, giorno,
//                         giorno della settimana, mese (bit 7 = secolo), anno, tutti in BCD
//   0x09..0x0C            allarme: minuto, ora, giorno, giorno della settimana (bit 7 = ignorare)
//   0x0E, 0x0F            timer: controllo (bit 7 acceso; 0b10 = 1 Hz, 0b11 = 1/60 Hz) e conteggio
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "qk/timeutil.h"
#include "qk_board/board.h"

namespace qk::board {

namespace {
const char* TAG = "rtc";
constexpr uint16_t kAddress = 0x51;
constexpr int kTimeoutMs = 50;

i2c_master_bus_handle_t g_bus = nullptr;
i2c_master_dev_handle_t g_dev = nullptr;

bool write_regs(uint8_t reg, const uint8_t* data, size_t len) {
  uint8_t buf[9];
  if (!g_dev || len > sizeof(buf) - 1) return false;
  buf[0] = reg;
  for (size_t i = 0; i < len; ++i) buf[1 + i] = data[i];
  return i2c_master_transmit(g_dev, buf, len + 1, kTimeoutMs) == ESP_OK;
}

bool write_reg(uint8_t reg, uint8_t value) { return write_regs(reg, &value, 1); }

bool read_regs(uint8_t reg, uint8_t* data, size_t len) {
  return g_dev && i2c_master_transmit_receive(g_dev, &reg, 1, data, len, kTimeoutMs) == ESP_OK;
}

// Ferma timer e allarme e azzera i loro segnali: la linea INT torna a riposo.
bool release_irq() {
  static const uint8_t alarm_off[4] = {0x80, 0x80, 0x80, 0x80};
  bool ok = write_reg(0x0E, 0x03);  // timer spento, sulla frequenza che consuma meno
  ok = write_regs(0x09, alarm_off, sizeof(alarm_off)) && ok;
  ok = write_reg(0x01, 0x00) && ok;
  return ok;
}
}  // namespace

bool rtc::init() {
  if (g_dev) return true;
  i2c_master_bus_config_t bus_cfg = {};
  bus_cfg.i2c_port = I2C_NUM_0;
  bus_cfg.sda_io_num = pin::kI2cSda;
  bus_cfg.scl_io_num = pin::kI2cScl;
  bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
  bus_cfg.glitch_ignore_cnt = 7;
  bus_cfg.flags.enable_internal_pullup = true;
  if (i2c_new_master_bus(&bus_cfg, &g_bus) != ESP_OK) {
    ESP_LOGE(TAG, "bus I2C non avviato");
    return false;
  }
  i2c_device_config_t dev_cfg = {};
  dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  dev_cfg.device_address = kAddress;
  dev_cfg.scl_speed_hz = 100000;
  if (i2c_master_bus_add_device(g_bus, &dev_cfg, &g_dev) != ESP_OK) {
    g_dev = nullptr;
    return false;
  }
  if (!write_reg(0x00, 0x00)) {
    ESP_LOGE(TAG, "l'orologio non risponde");
    i2c_master_bus_rm_device(g_dev);
    g_dev = nullptr;
    return false;
  }
  return true;
}

bool rtc::available() { return g_dev != nullptr; }

bool rtc::peek_wake(WakeFlags& flags) {
  uint8_t control2 = 0;
  if (!read_regs(0x01, &control2, 1)) return false;
  flags.alarm = control2 & 0x08;
  flags.timer = control2 & 0x04;
  return true;
}

bool rtc::read_and_clear_wake(WakeFlags& flags) { return peek_wake(flags) && release_irq(); }

bool rtc::get(int64_t& unix_s, bool& lost) {
  uint8_t r[7];
  if (!read_regs(0x02, r, sizeof(r))) return false;
  lost = r[0] & 0x80;
  const uint8_t sec = r[0] & 0x7F, min = r[1] & 0x7F, hour = r[2] & 0x3F, day = r[3] & 0x3F;
  const uint8_t month = r[5] & 0x1F, year = r[6];
  if (!bcd_is_valid(sec) || !bcd_is_valid(min) || !bcd_is_valid(hour) || !bcd_is_valid(day) ||
      !bcd_is_valid(month) || !bcd_is_valid(year)) {
    lost = true;
    unix_s = 0;
    return true;
  }
  Civil c;
  c.second = from_bcd(sec);
  c.minute = from_bcd(min);
  c.hour = from_bcd(hour);
  c.day = from_bcd(day);
  c.month = from_bcd(month);
  c.year = 2000 + from_bcd(year);
  if (!civil_is_valid(c)) {
    lost = true;
    unix_s = 0;
    return true;
  }
  unix_s = civil_to_unix(c);
  return true;
}

bool rtc::set(int64_t unix_s) {
  const Civil c = unix_to_civil(unix_s);
  if (c.year < 2000 || c.year > 2099) return false;
  const uint8_t r[7] = {
      to_bcd(c.second),  // scrivere i secondi azzera anche VL
      to_bcd(c.minute),
      to_bcd(c.hour),
      to_bcd(c.day),
      uint8_t(weekday_of(unix_s)),
      to_bcd(c.month),
      to_bcd(c.year - 2000),
  };
  return write_regs(0x02, r, sizeof(r));
}

bool rtc::cancel_wake() { return release_irq(); }

bool rtc::wake_in(uint32_t seconds) {
  if (!release_irq()) return false;
  if (seconds < 1) seconds = 1;

  if (seconds <= 255 * 60) {
    uint8_t control, count;
    if (seconds <= 255) {
      control = 0x82;  // 1 Hz
      count = uint8_t(seconds);
    } else {
      control = 0x83;  // 1/60 Hz: il primo minuto può durare meno, quindi si arrotonda in su
      count = uint8_t((seconds + 59) / 60);
    }
    return write_reg(0x0F, count) && write_reg(0x0E, control) && write_reg(0x01, 0x01);  // TIE
  }

  // Oltre le quattro ore: allarme a ora e minuto (e giorno) esatti.
  int64_t now = 0;
  bool lost = false;
  if (!rtc::get(now, lost)) return false;
  const int64_t at = ((now + seconds + 59) / 60) * 60;
  const Civil c = unix_to_civil(at);
  const uint8_t alarm[4] = {to_bcd(c.minute), to_bcd(c.hour), to_bcd(c.day), 0x80};
  return write_regs(0x09, alarm, sizeof(alarm)) && write_reg(0x01, 0x02);  // AIE
}

}  // namespace qk::board
