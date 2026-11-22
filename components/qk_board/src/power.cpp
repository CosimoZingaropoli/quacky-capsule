#include <atomic>

#include "driver/usb_serial_jtag.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "qk_board/board.h"

namespace qk::board {

namespace {
std::atomic<bool> g_held{false};
void output_pin(gpio_num_t pin, int level) {
  gpio_set_level(pin, level);
  gpio_config_t cfg = {};
  cfg.pin_bit_mask = 1ULL << pin;
  cfg.mode = GPIO_MODE_OUTPUT;
  gpio_config(&cfg);
  gpio_set_level(pin, level);
}
}  // namespace

void power::early_init() {
  output_pin(pin::kHold, 1);
  g_held = true;
  output_pin(pin::kInfrared, 0);
  output_pin(pin::kLedPower, 0);
}

void power::hold(bool on) {
  gpio_set_level(pin::kHold, on ? 1 : 0);
  g_held = on;
}

bool power::is_held() { return g_held; }

bool power::usb_host_connected() { return usb_serial_jtag_is_connected(); }

void power::cut() {
  hold(false);
  // A batteria la corrente manca entro pochi millisecondi; con la USB si continua.
  vTaskDelay(pdMS_TO_TICKS(500));
}

void button::init() {
  gpio_config_t cfg = {};
  cfg.pin_bit_mask = 1ULL << pin::kButton;
  cfg.mode = GPIO_MODE_INPUT;
  cfg.pull_up_en = GPIO_PULLUP_ENABLE;
  gpio_config(&cfg);
}

bool button::raw_pressed() { return gpio_get_level(pin::kButton) == 0; }

}  // namespace qk::board
