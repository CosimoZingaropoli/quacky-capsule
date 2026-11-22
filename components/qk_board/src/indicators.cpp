// LED RGB (WS2812 pilotato con il modulo RMT) e cicalino (onda quadra dal modulo LEDC).
#include "driver/ledc.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "qk_board/board.h"

namespace qk::board {

namespace {
const char* TAG = "segnali";

rmt_channel_handle_t g_led_channel = nullptr;
rmt_encoder_handle_t g_led_encoder = nullptr;
bool g_led_powered = false;

// Luminosità per livello: il LED è molto intenso, bastano pochi centesimi della piena scala.
constexpr uint8_t kLedScale[4] = {0, 10, 28, 80};

bool g_buzzer_ready = false;
bool g_buzzer_on = false;
constexpr ledc_mode_t kBuzzerMode = LEDC_LOW_SPEED_MODE;
constexpr ledc_timer_t kBuzzerTimer = LEDC_TIMER_0;
constexpr ledc_channel_t kBuzzerChannel = LEDC_CHANNEL_0;
constexpr ledc_timer_bit_t kBuzzerBits = LEDC_TIMER_10_BIT;
// Duty per volume: il 50% è il massimo per un cicalino passivo.
constexpr uint32_t kBuzzerDuty[4] = {0, 40, 160, 512};

void led_write(uint8_t r, uint8_t g, uint8_t b) {
  if (!g_led_channel) return;
  const uint8_t grb[3] = {g, r, b};  // il WS2812 vuole verde, rosso, blu
  rmt_transmit_config_t tx = {};
  if (rmt_transmit(g_led_channel, g_led_encoder, grb, sizeof(grb), &tx) == ESP_OK) {
    rmt_tx_wait_all_done(g_led_channel, 20);
  }
}
}  // namespace

void led::init() {
  if (g_led_channel) return;
  rmt_tx_channel_config_t cfg = {};
  cfg.gpio_num = pin::kLedData;
  cfg.clk_src = RMT_CLK_SRC_DEFAULT;
  cfg.resolution_hz = 10 * 1000 * 1000;  // passi da 0,1 µs
  cfg.mem_block_symbols = 64;
  cfg.trans_queue_depth = 1;
  if (rmt_new_tx_channel(&cfg, &g_led_channel) != ESP_OK) {
    ESP_LOGE(TAG, "canale del LED non creato");
    g_led_channel = nullptr;
    return;
  }
  // Tempi del WS2812B: zero = 0,4 µs alto + 0,8 basso; uno = 0,8 alto + 0,4 basso.
  rmt_bytes_encoder_config_t enc = {};
  enc.bit0.level0 = 1;
  enc.bit0.duration0 = 4;
  enc.bit0.level1 = 0;
  enc.bit0.duration1 = 8;
  enc.bit1.level0 = 1;
  enc.bit1.duration0 = 8;
  enc.bit1.level1 = 0;
  enc.bit1.duration1 = 4;
  enc.flags.msb_first = 1;
  if (rmt_new_bytes_encoder(&enc, &g_led_encoder) != ESP_OK || rmt_enable(g_led_channel) != ESP_OK) {
    ESP_LOGE(TAG, "LED non avviato");
    rmt_del_channel(g_led_channel);
    g_led_channel = nullptr;
  }
}

void led::set(uint8_t r, uint8_t g, uint8_t b, uint8_t level) {
  if (level > 3) level = 3;
  const uint16_t scale = kLedScale[level];
  const uint8_t rr = uint8_t(r * scale / 255), gg = uint8_t(g * scale / 255), bb = uint8_t(b * scale / 255);
  if ((rr | gg | bb) == 0) {
    off();
    return;
  }
  if (!g_led_powered) {
    // Sullo StampS3A il LED è alimentato solo con questo pin alto; gli serve un attimo per svegliarsi.
    gpio_set_level(pin::kLedPower, 1);
    g_led_powered = true;
    vTaskDelay(pdMS_TO_TICKS(2));
  }
  led_write(rr, gg, bb);
}

void led::off() {
  if (!g_led_powered) return;
  led_write(0, 0, 0);
  // Anche spento il WS2812 assorbe circa un milliampere: gli si toglie la corrente.
  gpio_set_level(pin::kLedPower, 0);
  g_led_powered = false;
}

void buzzer::init() {
  if (g_buzzer_ready) return;
  ledc_timer_config_t timer = {};
  timer.speed_mode = kBuzzerMode;
  timer.duty_resolution = kBuzzerBits;
  timer.timer_num = kBuzzerTimer;
  timer.freq_hz = 4000;
  timer.clk_cfg = LEDC_AUTO_CLK;
  if (ledc_timer_config(&timer) != ESP_OK) {
    ESP_LOGE(TAG, "timer del cicalino non configurato");
    return;
  }
  ledc_channel_config_t channel = {};
  channel.gpio_num = pin::kBuzzer;
  channel.speed_mode = kBuzzerMode;
  channel.channel = kBuzzerChannel;
  channel.timer_sel = kBuzzerTimer;
  channel.duty = 0;
  channel.hpoint = 0;
  if (ledc_channel_config(&channel) != ESP_OK) {
    ESP_LOGE(TAG, "cicalino non configurato");
    return;
  }
  g_buzzer_ready = true;
}

void buzzer::tone(uint16_t hz, uint8_t volume) {
  if (!g_buzzer_ready) return;
  if (volume > 3) volume = 3;
  if (hz == 0 || volume == 0) {
    stop();
    return;
  }
  ledc_set_freq(kBuzzerMode, kBuzzerTimer, hz);
  ledc_set_duty(kBuzzerMode, kBuzzerChannel, kBuzzerDuty[volume]);
  ledc_update_duty(kBuzzerMode, kBuzzerChannel);
  g_buzzer_on = true;
}

void buzzer::stop() {
  if (!g_buzzer_ready || !g_buzzer_on) return;
  ledc_set_duty(kBuzzerMode, kBuzzerChannel, 0);
  ledc_update_duty(kBuzzerMode, kBuzzerChannel);
  g_buzzer_on = false;
}

}  // namespace qk::board
