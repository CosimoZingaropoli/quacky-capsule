// Tasto filtrato e riproduzione dei segnali (LED e cicalino).
#pragma once

#include <atomic>
#include <cstdint>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "qk/signals.h"

namespace qk {

// Legge il tasto ogni 5 ms e ne toglie i rimbalzi: lo stato cambia solo dopo 20 ms stabili.
// Conta le pressioni, così chi è rimasto bloccato (una scrittura lenta sulla microSD) si accorge
// anche di una pressione intera avvenuta nel frattempo.
class ButtonMonitor {
 public:
  void start();
  bool pressed() const { return pressed_.load(std::memory_order_relaxed); }
  uint32_t press_count() const { return presses_.load(std::memory_order_relaxed); }
  // Aspetta il rilascio; falso se dopo timeout_ms è ancora premuto.
  bool wait_release(uint32_t timeout_ms) const;

 private:
  static void tick(void* self);
  esp_timer_handle_t timer_ = nullptr;
  std::atomic<bool> pressed_{false};
  std::atomic<uint32_t> presses_{0};
  uint8_t stable_ = 0;
};

class SignalPlayer {
 public:
  void start();
  void set_levels(uint8_t led, uint8_t volume);
  // Interrompe il segnale in corso e suona questo.
  void play(Signal signal);
  // Suona dopo che il segnale in corso (se non è di quelli che si ripetono) è finito.
  void play_after(Signal signal);
  void stop() { play(Signal::None); }
  // Aspetta che i segnali non ripetitivi siano finiti (prima di spegnere).
  void wait_idle(uint32_t timeout_ms);

 private:
  struct Item {
    Signal signal;
    bool interrupt;
  };
  static void task(void* self);
  void run();

  QueueHandle_t queue_ = nullptr;
  std::atomic<bool> busy_{false};
  std::atomic<uint8_t> led_level_{2};
  std::atomic<uint8_t> volume_{2};
};

}  // namespace qk
