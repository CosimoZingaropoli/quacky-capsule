// Quacky - firmware della Capsule. Punto d'ingresso: capire perché ci si è accesi.
#include "app.h"
#include "qk_board/board.h"

extern "C" void app_main(void) {
  using namespace qk;
  // Prima di tutto: restare accesi. A batteria la scheda si spegne appena si rilascia il tasto,
  // se il firmware non tiene alto HOLD.
  board::power::early_init();
  board::button::init();

  const bool recovering = app::resume_after_stuck_button();
  const bool pressed = !recovering && board::button::raw_pressed();

  // L'orologio dice se è stato lui a risvegliarci; va liberato subito, altrimenti terrebbe accesa
  // la scheda per sempre.
  board::rtc::WakeFlags flags;
  const bool rtc_ok = board::rtc::init() && board::rtc::read_and_clear_wake(flags);

  app::WakeCause cause = app::WakeCause::Power;
  if (pressed) {
    cause = app::WakeCause::Button;
  } else if (rtc_ok && (flags.timer || flags.alarm)) {
    cause = app::WakeCause::Scheduled;
  }
  app::run(cause);
}
