// Il cuore del firmware: chi decide cosa fare e quando spegnersi.
//
// La Capsule passa quasi tutta la vita spenta. Si accende per uno di tre motivi (vedi WakeCause),
// fa quello che c'è da fare e prova a spegnersi togliendo HOLD. Se dopo mezzo secondo è ancora
// viva vuol dire che è alimentata dalla USB: allora resta in attesa ("in carica"), con la console
// e il Bluetooth a disposizione dell'app, e riprova a spegnersi dopo ogni lavoro.
#include "app.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "qk/battery.h"
#include "qk/gesture.h"
#include "qk/json.h"
#include "qk/uuid.h"
#include "qk_board/board.h"
#include "sdkconfig.h"

namespace qk::app {

namespace {
const char* TAG = "quacky";

// Tempo tra la pressione del tasto e il momento in cui il firmware comincia a guardarlo.
constexpr uint32_t kBootDelayMs = 250;
// Il bip d'inizio non deve finire nella nota.
constexpr uint32_t kBeepGuardMs = 110;
// Spazio lasciato libero sotto una nota, per la sua scheda e per quelle delle altre: senza, una nota
// che riempie la memoria fino all'ultimo byte non si potrebbe più salvare.
constexpr uint64_t kStorageMarginBytes = 64 * 1024;
constexpr uint64_t kAudioBytesPerSecond = uint64_t(board::mic::kSampleRate) * 2;
// A batteria, senza attività per tutto questo tempo qualcosa si è bloccato: ci si spegne.
constexpr uint32_t kDeadmanMs = 10 * 60 * 1000;
// Finestra in cui l'app può collegarsi via Bluetooth dopo aver messo la Capsule in carica.
constexpr uint32_t kBleWindowMs = 10 * 60 * 1000;
constexpr uint32_t kBleLingerMs = 2 * 60 * 1000;
// Un invio programmato può scattare un po' prima dell'ora prevista (l'orologio conta a minuti).
constexpr int64_t kScheduledSlackS = 120;
constexpr uint32_t kStuckMagic = 0x51554B21;
constexpr uint64_t kStuckSleepUs = 10ULL * 60 * 1000 * 1000;
// Se "in carica" la batteria cala di tanto, la USB in realtà non c'è: meglio dormire che scaricarla.
constexpr int kDockedDropMv = 300;
constexpr uint64_t kDrainSleepUs = 60ULL * 60 * 1000 * 1000;

// Sopravvive al sonno profondo ma non allo spegnimento: ricorda che il tasto era incastrato.
RTC_DATA_ATTR uint32_t g_stuck_button;

WakeCause g_cause = WakeCause::Power;
bool g_notes_ready = false;
uint32_t g_next_work_ms = 0;  // quando il piano prevede il prossimo lavoro (0 = mai)

void program_wake();

// ------------------------------------------------------------------ tasto incastrato

// Qualcosa tiene premuta la papera (un libro in borsa?). Il tasto alimenta la scheda da solo, quindi
// non ci si può spegnere: si dorme consumando quasi nulla. Al rilascio la corrente manca davvero.
[[noreturn]] void stuck_sleep() {
  ESP_LOGW(TAG, "tasto premuto da troppo tempo: a riposo finché non viene rilasciato");
  g_stuck_button = kStuckMagic;
  program_wake();  // le note in coda non devono aspettare la prossima pressione
  release_storage();
  board::led::off();
  board::buzzer::stop();
  board::power::hold(false);
  esp_sleep_enable_timer_wakeup(kStuckSleepUs);
  esp_deep_sleep_start();
  for (;;) {
  }
}

// ------------------------------------------------------------------ registrazione

void announce_note(const NoteMeta& meta) {
  json::Ptr event = json::make_object();
  json::set(event.get(), "ev", "nota");
  json::set(event.get(), "id", meta.id);
  json::set(event.get(), "durata_ms", meta.duration_ms);
  link_broadcast(json::dump(event.get()));
}

void record_once(uint32_t already_held_ms) {
  Context& c = ctx();
  Settings settings;
  {
    std::lock_guard<std::recursive_mutex> lock(c.state);
    settings = c.config.settings();
  }
  StartDetector detector(settings.start_hold_ms);
  detector.begin(uptime_ms(), already_held_ms);
  auto still_pending = [&] { return detector.update(c.button.pressed(), uptime_ms()) == StartDetector::State::Pending; };

  // Mentre la persona tiene premuto si prepara tutto: batteria, microSD, microfono.
  const int mv = board::battery::read_mv();
  c.battery_mv = mv;
  bool storage_ok = false, mic_ok = false;
  if (still_pending() || detector.state() == StartDetector::State::Started) {
    std::lock_guard<std::recursive_mutex> lock(c.state);
    storage_ok = ensure_storage();
  }
  if (still_pending() || detector.state() == StartDetector::State::Started) {
    mic_ok = c.recorder.warm_up(settings.mic_left != 0, uint16_t(settings.gain_q4));
  }
  while (still_pending()) vTaskDelay(pdMS_TO_TICKS(5));

  if (detector.state() != StartDetector::State::Started) {
    c.recorder.cool_down();  // pressione breve: un urto, non una nota
    return;
  }
  if (battery_level(mv) == BatteryLevel::Critical) {
    ESP_LOGW(TAG, "batteria troppo scarica per registrare (%d mV)", mv);
    c.signals.play(Signal::LowBattery);
    c.recorder.cool_down();
    return;
  }
  if (!storage_ok || !mic_ok) {
    ESP_LOGE(TAG, "impossibile registrare: microSD %s, microfono %s", storage_ok ? "ok" : "assente",
             mic_ok ? "ok" : "non avviato");
    c.signals.play(Signal::Error);
    c.recorder.cool_down();
    return;
  }

  // Con la memoria interna (o una microSD quasi piena) la nota si ferma da sola prima che lo
  // spazio finisca, e viene salvata come quando si arriva alla durata massima.
  RecordingRules rules = settings.recording_rules();
  uint64_t total = 0, free_bytes = 0;
  if (board::storage::info(total, free_bytes)) {
    const uint64_t usable = free_bytes > kStorageMarginBytes ? free_bytes - kStorageMarginBytes : 0;
    const uint64_t by_space_ms = usable * 1000 / kAudioBytesPerSecond;
    if (by_space_ms < rules.max_ms) rules.max_ms = uint32_t(by_space_ms);
  }
  if (rules.max_ms < rules.min_ms + 1000) {
    ESP_LOGE(TAG, "memoria piena: %u KB liberi", unsigned(free_bytes / 1024));
    c.signals.play(Signal::Error);
    c.recorder.cool_down();
    return;
  }
  if (board::storage::internal()) {
    ESP_LOGI(TAG, "nota nella memoria interna: al massimo %u s", unsigned(rules.max_ms / 1000));
  }

  NoteMeta meta;
  bool started;
  {
    std::lock_guard<std::recursive_mutex> lock(c.state);
    meta.seq = c.notes.allocate_seq();
    c.config.set_next_seq(c.notes.next_seq());
    uint8_t random[16];
    c.crypto.random(random, sizeof(random));
    meta.id = uuid_v4(random);
    meta.recorded_at = c.clock.now();
    meta.clock_valid = c.clock.valid();
    meta.clock_epoch = c.clock.epoch();
    meta.firmware = firmware_version();
    started = c.notes.begin(meta);
  }
  if (started) {
    c.signals.play(Signal::RecordStart);
    vTaskDelay(pdMS_TO_TICKS(kBeepGuardMs));
    started = c.recorder.begin(c.notes.temp_path(meta.seq));
  }
  if (!started) {
    ESP_LOGE(TAG, "nota non avviata: scrittura sulla microSD fallita");
    std::lock_guard<std::recursive_mutex> lock(c.state);
    c.notes.discard(meta.seq);
    c.signals.play(Signal::Error);
    c.recorder.cool_down();
    return;
  }

  RecordingControl control(rules);
  control.begin(uptime_ms(), c.button.pressed());
  uint32_t seen_presses = c.button.press_count();
  RecordingControl::Decision decision = RecordingControl::Decision::Continue;
  bool write_failed = false;
  while (decision == RecordingControl::Decision::Continue) {
    if (!c.recorder.pump(10)) {
      write_failed = true;
      break;
    }
    const uint32_t now = uptime_ms();
    const bool pressed = c.button.pressed();
    const uint32_t presses = c.button.press_count();
    // Una pressione intera avvenuta mentre la microSD teneva occupati: non va persa.
    if (presses != seen_presses && !pressed) decision = control.update(true, now);
    seen_presses = presses;
    if (decision == RecordingControl::Decision::Continue) decision = control.update(pressed, now);
  }

  RecordingStats stats;
  bool saved = false;
  if (decision == RecordingControl::Decision::Cancel) {
    c.recorder.abort();
  } else {
    // Anche dopo un errore di scrittura si prova a salvare ciò che è già sulla scheda.
    const bool closed = c.recorder.end(control.reason() == StopReason::Button, stats);
    meta.duration_ms = stats.duration_ms;
    if ((closed || write_failed) && stats.duration_ms >= settings.min_rec_ms) {
      std::lock_guard<std::recursive_mutex> lock(c.state);
      saved = c.notes.commit(meta);
    }
  }
  c.recorder.cool_down();

  if (saved) {
    ESP_LOGI(TAG, "nota %u salvata: %u ms, picco %u, livello %u", unsigned(meta.seq), unsigned(stats.duration_ms),
             unsigned(stats.peak), unsigned(stats.rms));
    c.last_recording = stats;
    c.has_last_recording = true;
    c.note_recorded = true;
    c.signals.play(write_failed ? Signal::Error : Signal::RecordSaved);
    announce_note(meta);
    bool paired;
    {
      std::lock_guard<std::recursive_mutex> lock(c.state);
      paired = c.config.paired() && !c.sync.auth_lost;
    }
    // La nota è al sicuro sulla scheda, ma la persona deve sapere se non partirà da sola.
    if (battery_level(mv) == BatteryLevel::Low) {
      c.signals.play_after(Signal::LowBattery);
    } else if (!paired) {
      c.signals.play_after(Signal::NotPaired);
    }
  } else {
    std::lock_guard<std::recursive_mutex> lock(c.state);
    c.notes.discard(meta.seq);
    c.signals.play(decision == RecordingControl::Decision::Cancel ? Signal::RecordCancelled : Signal::Error);
  }
}

void record_task(void*) {
  Context& c = ctx();
  bool at_boot = g_cause == WakeCause::Button;
  for (;;) {
    uint32_t already_held = 0;
    if (at_boot) {
      // Il tasto ha acceso la scheda: è premuto da prima che il firmware partisse.
      already_held = uptime_ms() + kBootDelayMs;
      at_boot = false;
    } else {
      while (!c.button.pressed() || c.confirming || c.updating) vTaskDelay(pdMS_TO_TICKS(10));
      c.recording = true;
    }
    board::power::hold(true);  // in carica HOLD è basso: se si stacca la USB a metà nota si resta accesi
    c.abort_sync = true;       // la registrazione ha la precedenza sull'invio in corso
    touch_activity();
    record_once(already_held);
    touch_activity();
    // Finché il tasto resta giù non è una pressione nuova. Se non si alza più, ci pensa chi spegne.
    c.button.wait_release(15000);
    c.recording = false;
    while (c.button.pressed()) vTaskDelay(pdMS_TO_TICKS(50));
  }
}

// ------------------------------------------------------------------ decisioni

void deadman(void*) {
  Context& c = ctx();
  if (c.docked || c.recording || c.updating || board::power::usb_host_connected()) return;
  if (uptime_ms() - c.last_activity_ms > kDeadmanMs) {
    ESP_LOGE(TAG, "nessuna attività da dieci minuti: spegnimento di sicurezza");
    board::power::hold(false);
  }
}

bool want_sync(bool forced, int64_t slack_s) {
  Context& c = ctx();
  PlanInput in = make_plan_input();
  if (!in.configured) return false;
  if (battery_level(c.battery_mv) == BatteryLevel::Critical) return false;
  if (forced) return true;
  in.now += slack_s;
  return sync_due(in);
}

// Un avviso dell'agenda è arrivato alla sua ora: suona, e non suonerà più. A batteria la Capsule si
// è svegliata apposta (l'orologio era programmato anche per questo); in carica è già sveglia.
void ring_due_alerts() {
  Context& c = ctx();
  bool due = false;
  {
    std::lock_guard<std::recursive_mutex> lock(c.state);
    if (!c.clock.valid() || c.alerts.at.empty()) return;
    due = c.alerts.take_due(c.clock.now());
    save_sync_state();
  }
  if (!due) return;
  ESP_LOGI(TAG, "avviso dell'agenda");
  touch_activity();
  c.signals.play(Signal::Reminder);
  c.signals.wait_idle(5000);
}

// Programma l'orologio per il prossimo risveglio (o lo disattiva se non c'è nulla da fare).
void program_wake() {
  const PlanInput in = make_plan_input();
  const WakePlan plan = plan_next_wake(in);
  if (plan.wake) {
    board::rtc::wake_in(plan.in_s);
    g_next_work_ms = uptime_ms() + plan.in_s * 1000;
    ESP_LOGI(TAG, "prossimo risveglio tra %u s (%u note in coda%s)", unsigned(plan.in_s), unsigned(in.pending),
             in.next_alert ? ", un avviso in arrivo" : "");
  } else {
    board::rtc::cancel_wake();
    g_next_work_ms = 0;
  }
}

// Prova a spegnersi. Ritorna vero se la Capsule è rimasta accesa perché alimentata dalla USB;
// falso se la prova non vale (qualcuno ha premuto il tasto nel frattempo).
bool try_power_off() {
  Context& c = ctx();
  // Il tasto premuto tiene accesa la scheda da solo: prima deve essere rilasciato.
  if (!c.button.wait_release(15000)) stuck_sleep();
  if (c.recording || c.sync_requested || c.note_recorded) return false;
  program_wake();
  c.signals.wait_idle(3000);
  {
    std::lock_guard<std::recursive_mutex> lock(c.state);
    save_sync_state();
    release_storage();
  }
  if (c.recording) return false;
  board::power::cut();
  return !c.recording && !c.button.pressed();
}

void handle_restart_requests() {
  Context& c = ctx();
  if (!c.restart_requested && !c.power_off_requested) return;
  vTaskDelay(pdMS_TO_TICKS(400));  // il tempo di far arrivare la risposta all'app
  c.signals.wait_idle(2000);
  release_storage();
  if (c.power_off_requested.exchange(false)) {
    board::rtc::cancel_wake();
    board::power::cut();  // con la USB collegata non ci si spegne: si resta in attesa
    return;
  }
  ESP_LOGI(TAG, "riavvio");
  // A batteria un riavvio spegne la scheda (HOLD cade): l'orologio la riaccende dopo due secondi.
  board::rtc::wake_in(2);
  esp_restart();
}

// Rete di sicurezza. La Capsule si crede in carica perché togliendo HOLD è rimasta accesa; se però la
// batteria scende, quell'ipotesi è sbagliata (una scheda diversa, un guasto) e restare svegli la
// svuoterebbe in poche ore. Si dorme un'ora consumando quasi nulla, poi si riparte da capo.
void sleep_if_draining(int docked_mv) {
  Context& c = ctx();
  const int mv = c.battery_mv;
  if (!battery_reading_plausible(mv) || !battery_reading_plausible(docked_mv)) return;
  if (mv > docked_mv - kDockedDropMv || board::power::usb_host_connected()) return;
  ESP_LOGW(TAG, "batteria in calo (%d -> %d mV) pur risultando in carica: a riposo per un'ora", docked_mv, mv);
  ble::stop();
  release_storage();
  board::led::off();
  board::buzzer::stop();
  board::power::hold(false);
  esp_sleep_enable_timer_wakeup(kDrainSleepUs);
  esp_deep_sleep_start();
}

// In carica: si aspetta che ci sia qualcosa da fare, con Bluetooth e console a disposizione.
void docked_wait(uint32_t& ble_deadline_ms, int docked_mv) {
  Context& c = ctx();
  uint32_t ticks = 0;
  bool was_connected = false;
  for (;;) {
    if (c.recording || c.confirming) return;
    if (c.sync_requested || c.note_recorded || c.restart_requested || c.power_off_requested) break;
    if (g_next_work_ms && int32_t(uptime_ms() - g_next_work_ms) >= 0) break;

    // Bluetooth: resta aperto finché serve, poi si spegne (una Capsule configurata non ha motivo
    // di farsi vedere da tutti per ore).
    if (ble::active()) {
      const bool connected = ble::connected();
      const bool configured = [&] {
        std::lock_guard<std::recursive_mutex> lock(c.state);
        return c.config.configured();
      }();
      if (connected) ble_deadline_ms = uptime_ms() + kBleLingerMs;
      if (connected != was_connected && !c.updating) c.signals.play(connected ? Signal::None : Signal::PairingOpen);
      was_connected = connected;
      if (!connected && configured && int32_t(uptime_ms() - ble_deadline_ms) >= 0) {
        ESP_LOGI(TAG, "finestra Bluetooth chiusa");
        ble::stop();
        c.signals.stop();
      }
    }

    if (++ticks % 20 == 0) {
      // L'orologio è scattato mentre si era in carica: è ora di lavorare.
      board::rtc::WakeFlags flags;
      if (board::rtc::peek_wake(flags) && (flags.timer || flags.alarm)) break;
    }
    if (ticks % 300 == 0 && !c.syncing && !c.updating) {
      c.battery_mv = board::battery::read_mv();
      sleep_if_draining(docked_mv);
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  board::power::hold(true);  // c'è da lavorare: da qui in poi si regge anche senza USB
}

}  // namespace

// ------------------------------------------------------------------ servizi comuni

Context& ctx() {
  static Context context;
  return context;
}

bool ensure_storage() {
  Context& c = ctx();
  std::lock_guard<std::recursive_mutex> lock(c.state);
  if (board::storage::mounted() && g_notes_ready) return true;
  if (!board::storage::mount()) return false;
  if (!c.notes.init(c.config.next_seq())) {
    ESP_LOGE(TAG, "cartella delle note non utilizzabile");
    return false;
  }
  g_notes_ready = true;
  const NoteStore::Recovery& r = c.notes.last_recovery();
  if (r.recovered || r.dropped || r.quarantined) {
    ESP_LOGW(TAG, "microSD rimessa in ordine: %d note recuperate, %d resti eliminati, %d tra gli scarti", r.recovered,
             r.dropped, r.quarantined);
    if (r.recovered) c.note_recorded = true;
  }
  return true;
}

void release_storage() {
  Context& c = ctx();
  std::lock_guard<std::recursive_mutex> lock(c.state);
  if (c.recording || c.syncing) return;
  board::storage::unmount();
  g_notes_ready = false;
}

int battery_percent_now() {
  const int mv = ctx().battery_mv;
  return battery_reading_plausible(mv) ? battery_percent(mv) : -1;
}

void touch_activity() { ctx().last_activity_ms = uptime_ms(); }

bool resume_after_stuck_button() {
  if (g_stuck_button != kStuckMagic) return false;
  if (board::button::raw_pressed()) {
    // Ancora premuto: di nuovo a riposo, senza registrare nulla.
    board::power::hold(false);
    esp_sleep_enable_timer_wakeup(kStuckSleepUs);
    esp_deep_sleep_start();
  }
  g_stuck_button = 0;
  return true;
}

// ------------------------------------------------------------------ ciclo principale

[[noreturn]] void run(WakeCause cause) {
  Context& c = ctx();
  g_cause = cause;
  // Con il tasto premuto all'accensione nessuno deve spegnere prima che l'attività del tasto decida.
  c.recording = cause == WakeCause::Button;
  touch_activity();

  if (!c.store.open()) ESP_LOGE(TAG, "memoria delle impostazioni non disponibile");
  c.config.load();
  c.keys.load();
  if (!c.crypto.init()) ESP_LOGE(TAG, "crittografia non avviata");
  c.clock.init(c.config);
  load_sync_state();

  board::battery::init();
  c.battery_mv = board::battery::read_mv();
  board::led::init();
  board::buzzer::init();
  c.signals.set_levels(uint8_t(c.config.settings().led), uint8_t(c.config.settings().volume));
  c.signals.start();
  c.button.start();
  if (xTaskCreate(record_task, "tasto", 6144, nullptr, 6, nullptr) != pdPASS) {
    ESP_LOGE(TAG, "attività del tasto non avviata");
    c.recording = false;  // altrimenti nessuno spegnerebbe più la Capsule
  }

  link::DispatcherOptions options;
#ifdef CONFIG_QK_USB_TRUSTED
  options.usb_trusted = true;
#endif
#ifdef CONFIG_QK_ALLOW_HTTP
  options.allow_http = true;
#endif
  options.state_mutex = &c.state;
  static link::Dispatcher dispatcher(c.config, c.keys, services(),
                                     link::DeviceInfo{device_id(), firmware_version(), kModel, false}, options);
  link_start(dispatcher);

  esp_timer_create_args_t deadman_args = {};
  deadman_args.callback = &deadman;
  deadman_args.name = "sicurezza";
  esp_timer_handle_t deadman_timer = nullptr;
  if (esp_timer_create(&deadman_args, &deadman_timer) == ESP_OK) esp_timer_start_periodic(deadman_timer, 30ULL * 1000 * 1000);

  ESP_LOGI(TAG, "Quacky %s, Capsule %s, avvio per %s, batteria %d mV", firmware_version().c_str(), device_id().c_str(),
           cause == WakeCause::Button ? "tasto" : cause == WakeCause::Scheduled ? "orologio" : "alimentazione",
           c.battery_mv.load());

  int64_t slack_s = cause == WakeCause::Scheduled ? kScheduledSlackS : 0;
  bool confirmed_healthy = false;
  bool docked_before = false;
  uint32_t ble_deadline_ms = 0;
  int docked_mv = -1;

  for (;;) {
    while (c.recording || c.confirming) vTaskDelay(pdMS_TO_TICKS(20));
    handle_restart_requests();
    if (!c.updating) ring_due_alerts();

    if (c.note_recorded.exchange(false)) {
      // Nota nuova: le attese accumulate senza rete non valgono più, si prova subito.
      std::lock_guard<std::recursive_mutex> lock(c.state);
      c.sync.failures = 0;
      c.sync.not_before = 0;
    }

    const bool forced = c.sync_requested.exchange(false);
    if (!c.updating && want_sync(forced, slack_s)) {
      slack_s = 0;
      board::power::hold(true);
      c.signals.play(Signal::SyncStart);
      const SyncReport report = run_sync(forced);
      c.signals.play(report.sent > 0 ? Signal::SyncDone : Signal::None);
      if (!report.attempted) vTaskDelay(pdMS_TO_TICKS(500));  // radio occupata da un comando dell'app
      continue;
    }
    slack_s = 0;

    if (!confirmed_healthy) {
      // Arrivati fin qui il firmware funziona: un aggiornamento appena installato diventa definitivo.
      esp_ota_mark_app_valid_cancel_rollback();
      confirmed_healthy = true;
    }
    if (c.updating) {
      vTaskDelay(pdMS_TO_TICKS(200));
      continue;
    }

    if (!try_power_off()) continue;

    // Ancora accesa: è alimentata dalla USB.
    c.docked = true;
    if (!docked_before) {
      docked_before = true;
      docked_mv = board::battery::read_mv();
      c.battery_mv = docked_mv;
      ESP_LOGI(TAG, "in carica: console USB attiva");
      bool use_ble;
      {
        std::lock_guard<std::recursive_mutex> lock(c.state);
        use_ble = c.config.settings().ble != 0;
      }
      if (use_ble && ble::start()) {
        ble_deadline_ms = uptime_ms() + kBleWindowMs;
        c.signals.play(Signal::PairingOpen);
      } else {
        c.signals.play(Signal::Hello);
      }
    }
    docked_wait(ble_deadline_ms, docked_mv);
  }
}

}  // namespace qk::app
