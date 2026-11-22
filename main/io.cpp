#include "io.h"

#include "platform.h"
#include "qk_board/board.h"

namespace qk {

// ------------------------------------------------------------------ tasto

void ButtonMonitor::start() {
  pressed_ = board::button::raw_pressed();
  esp_timer_create_args_t args = {};
  args.callback = &ButtonMonitor::tick;
  args.arg = this;
  args.name = "tasto";
  if (esp_timer_create(&args, &timer_) == ESP_OK) esp_timer_start_periodic(timer_, 5000);
}

void ButtonMonitor::tick(void* arg) {
  auto* self = static_cast<ButtonMonitor*>(arg);
  const bool raw = board::button::raw_pressed();
  const bool current = self->pressed_.load(std::memory_order_relaxed);
  if (raw == current) {
    self->stable_ = 0;
    return;
  }
  if (++self->stable_ >= 4) {
    self->stable_ = 0;
    self->pressed_.store(raw, std::memory_order_relaxed);
    if (raw) self->presses_.fetch_add(1, std::memory_order_relaxed);
  }
}

bool ButtonMonitor::wait_release(uint32_t timeout_ms) const {
  const uint32_t start = uptime_ms();
  while (pressed()) {
    if (uptime_ms() - start > timeout_ms) return false;
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  return true;
}

// ------------------------------------------------------------------ segnali

void SignalPlayer::start() {
  queue_ = xQueueCreate(6, sizeof(Item));
  xTaskCreate(&SignalPlayer::task, "segnali", 3072, this, 4, nullptr);
}

void SignalPlayer::set_levels(uint8_t led, uint8_t volume) {
  led_level_ = led;
  volume_ = volume;
}

void SignalPlayer::play(Signal signal) {
  if (!queue_) return;
  const Item item{signal, true};
  busy_ = true;
  if (xQueueSend(queue_, &item, 0) != pdTRUE) {
    xQueueReset(queue_);
    xQueueSend(queue_, &item, 0);
  }
}

void SignalPlayer::play_after(Signal signal) {
  if (!queue_) return;
  const Item item{signal, false};
  busy_ = true;
  xQueueSend(queue_, &item, 0);
}

void SignalPlayer::wait_idle(uint32_t timeout_ms) {
  const uint32_t start = uptime_ms();
  while (busy_ && uptime_ms() - start < timeout_ms) vTaskDelay(pdMS_TO_TICKS(10));
}

void SignalPlayer::task(void* self) { static_cast<SignalPlayer*>(self)->run(); }

void SignalPlayer::run() {
  const SignalPattern* pattern = nullptr;
  size_t step = 0;
  Item pending{Signal::None, false};
  bool have_pending = false;

  for (;;) {
    // Niente in corso: si aspetta il prossimo segnale a luci spente.
    if (!pattern) {
      board::led::off();
      board::buzzer::stop();
      Item item;
      if (have_pending) {
        item = pending;
        have_pending = false;
      } else {
        busy_ = uxQueueMessagesWaiting(queue_) > 0;
        xQueueReceive(queue_, &item, portMAX_DELAY);
      }
      if (item.signal == Signal::None) continue;
      pattern = &signal_pattern(item.signal);
      step = 0;
    }
    busy_ = pattern->loop_from < 0;  // un segnale che si ripeterebbe all'infinito non è "in corso"

    const SignalStep& s = pattern->steps[step];
    board::led::set(s.r, s.g, s.b, led_level_);
    board::buzzer::tone(s.tone_hz, volume_);

    // Il passo dura s.ms, ma un segnale nuovo può interromperlo.
    const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(s.ms);
    bool replaced = false;
    for (;;) {
      const int32_t remaining = int32_t(deadline - xTaskGetTickCount());
      Item item;
      if (remaining <= 0 || xQueueReceive(queue_, &item, TickType_t(remaining)) != pdTRUE) break;
      if (item.interrupt || pattern->loop_from >= 0) {
        pattern = item.signal == Signal::None ? nullptr : &signal_pattern(item.signal);
        step = 0;
        replaced = true;
        break;
      }
      // Segnale "dopo": si finisce quello in corso, poi tocca a lui (ne resta in attesa uno solo).
      pending = item;
      have_pending = true;
    }
    if (replaced) continue;

    ++step;
    if (step >= pattern->count) {
      if (pattern->loop_from >= 0 && !have_pending) {
        step = size_t(pattern->loop_from);
      } else {
        pattern = nullptr;
      }
    }
  }
}

}  // namespace qk
