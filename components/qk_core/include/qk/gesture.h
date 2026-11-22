// Il tasto a papera: come una pressione diventa "inizia", "ferma" o "annulla".
//
// Avvio: il tasto va tenuto premuto finché la Capsule fa bip. Una pressione breve (un urto in
// borsa) non avvia nulla.
//
// Durante la registrazione, in modalità automatica:
//   - chi rilascia subito dopo il bip registra "a interruttore": si ferma premendo di nuovo;
//   - chi continua a tenere premuto registra "a pressione": si ferma rilasciando.
// Una registrazione più corta del minimo è un ripensamento e viene annullata.
#pragma once

#include <cstdint>

namespace qk {

enum class ButtonMode : uint8_t {
  Auto = 0,    // interruttore o pressione, decide il gesto
  Toggle = 1,  // sempre a interruttore
  Hold = 2,    // sempre a pressione
};

// Riconosce la pressione lunga che avvia la registrazione.
class StartDetector {
 public:
  enum class State : uint8_t { Idle, Pending, Started, Aborted };

  explicit StartDetector(uint32_t hold_ms) : hold_ms_(hold_ms) {}

  // already_held_ms: da quanto il tasto è premuto quando il firmware comincia a guardarlo
  // (all'accensione il tasto ha già tenuto accesa la scheda per tutto l'avvio).
  void begin(uint32_t now_ms, uint32_t already_held_ms = 0);
  State update(bool pressed, uint32_t now_ms);
  State state() const { return state_; }

 private:
  uint32_t hold_ms_;
  uint32_t since_ms_ = 0;
  State state_ = State::Idle;
};

enum class StopReason : uint8_t { None, Button, MaxDuration };

struct RecordingRules {
  ButtonMode mode = ButtonMode::Auto;
  uint32_t hold_mode_ms = 1500;   // oltre questo tempo di pressione dopo il bip, vale "a pressione"
  uint32_t min_ms = 1200;         // sotto questa durata la nota è annullata
  uint32_t max_ms = 300000;       // durata massima
};

// Segue il tasto durante una registrazione già avviata (con il tasto ancora premuto).
class RecordingControl {
 public:
  enum class Decision : uint8_t { Continue, Save, Cancel };

  explicit RecordingControl(const RecordingRules& rules) : rules_(rules) {}

  void begin(uint32_t now_ms, bool pressed = true);
  Decision update(bool pressed, uint32_t now_ms);

  StopReason reason() const { return reason_; }
  bool latched_toggle() const { return toggle_; }
  uint32_t elapsed_ms(uint32_t now_ms) const { return now_ms - start_ms_; }

 private:
  Decision stop(uint32_t now_ms, StopReason reason);

  RecordingRules rules_;
  uint32_t start_ms_ = 0;
  bool was_pressed_ = true;
  bool released_once_ = false;
  bool toggle_ = false;
  StopReason reason_ = StopReason::None;
};

}  // namespace qk
