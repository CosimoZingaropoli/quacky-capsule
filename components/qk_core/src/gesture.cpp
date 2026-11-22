#include "qk/gesture.h"

namespace qk {

void StartDetector::begin(uint32_t now_ms, uint32_t already_held_ms) {
  since_ms_ = now_ms - already_held_ms;
  state_ = State::Pending;
}

StartDetector::State StartDetector::update(bool pressed, uint32_t now_ms) {
  if (state_ != State::Pending) return state_;
  if (!pressed) {
    state_ = State::Aborted;
  } else if (now_ms - since_ms_ >= hold_ms_) {
    state_ = State::Started;
  }
  return state_;
}

void RecordingControl::begin(uint32_t now_ms, bool pressed) {
  start_ms_ = now_ms;
  was_pressed_ = pressed;
  released_once_ = !pressed;
  // Avviata con il tasto già rilasciato (o in modalità interruttore): si ferma alla prossima pressione.
  toggle_ = !pressed || rules_.mode == ButtonMode::Toggle;
  reason_ = StopReason::None;
}

RecordingControl::Decision RecordingControl::stop(uint32_t now_ms, StopReason reason) {
  reason_ = reason;
  if (reason == StopReason::MaxDuration) return Decision::Save;
  return now_ms - start_ms_ < rules_.min_ms ? Decision::Cancel : Decision::Save;
}

RecordingControl::Decision RecordingControl::update(bool pressed, uint32_t now_ms) {
  if (reason_ != StopReason::None) {
    return reason_ == StopReason::MaxDuration || now_ms - start_ms_ >= rules_.min_ms ? Decision::Save
                                                                                     : Decision::Cancel;
  }
  const uint32_t elapsed = now_ms - start_ms_;
  if (elapsed >= rules_.max_ms) return stop(now_ms, StopReason::MaxDuration);

  const bool released_now = was_pressed_ && !pressed;
  const bool pressed_now = !was_pressed_ && pressed;
  was_pressed_ = pressed;

  if (released_now && !released_once_) {
    released_once_ = true;
    // Primo rilascio dopo il bip: decide il modo.
    const bool hold = rules_.mode == ButtonMode::Hold ||
                      (rules_.mode == ButtonMode::Auto && elapsed >= rules_.hold_mode_ms);
    if (hold) return stop(now_ms, StopReason::Button);
    toggle_ = true;
    return Decision::Continue;
  }
  if (pressed_now && toggle_ && released_once_) return stop(now_ms, StopReason::Button);
  return Decision::Continue;
}

}  // namespace qk
