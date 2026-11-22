// Una sessione d'invio: accendere il WiFi, mandare le note in coda dalla più vecchia, sentire che
// ora è dal server, spegnere il WiFi. Le regole (cosa riprovare, quando) stanno in qk/policy.h.
#include <algorithm>
#include <cstdlib>

#include "app.h"
#include "esp_log.h"
#include "net.h"
#include "qk/battery.h"
#include "qk/timeutil.h"
#include "wifi.h"

namespace qk::app {

namespace {
const char* TAG = "invio";
constexpr const char* kKeySync = "invio";
constexpr const char* kKeyAlerts = "avvisi";
// Senza note in coda un contatto fallito non merita tentativi ravvicinati.
constexpr uint32_t kHeartbeatRetryS = 6 * 3600;
// Sotto questa correzione l'orologio non si tocca: sarebbe solo usura e rumore.
constexpr int64_t kClockToleranceS = 2;

net::DeviceState device_state(size_t pending) {
  net::DeviceState state;
  state.battery_pct = battery_percent_now();
  state.firmware = firmware_version();
  state.pending = pending;
  return state;
}
}  // namespace

void load_sync_state() {
  Context& c = ctx();
  std::string text;
  c.sync = c.store.get(kKeySync, text) ? SyncState::from_json(text) : SyncState{};
  text.clear();
  c.alerts = c.store.get(kKeyAlerts, text) ? Alerts::from_json(text) : Alerts{};
}

void save_sync_state() {
  Context& c = ctx();
  // Si scrive solo se è cambiato qualcosa: la memoria flash non ama le scritture inutili.
  static std::string last;
  const std::string text = c.sync.to_json();
  if (text != last) {
    last = text;
    c.store.set(kKeySync, text);
  }
  static std::string last_alerts;
  const std::string alerts = c.alerts.to_json();
  if (alerts != last_alerts) {
    last_alerts = alerts;
    c.store.set(kKeyAlerts, alerts);
  }
}

PlanInput make_plan_input() {
  Context& c = ctx();
  std::lock_guard<std::recursive_mutex> lock(c.state);
  PlanInput in;
  in.now = c.clock.now();
  in.configured = c.config.configured();
  in.heartbeat_s = c.config.settings().heartbeat_h * 3600;
  in.sync = c.sync;
  // Con l'orologio che ha perso il conto gli avvisi non hanno un'ora affidabile: si aspetta il server.
  if (c.clock.valid()) in.next_alert = c.alerts.next(in.now);
  if (ensure_storage()) {
    const std::vector<NoteMeta> notes = c.notes.pending();
    in.pending = notes.size();
    if (!notes.empty()) {
      in.earliest_note_due = notes.front().next_attempt;
      for (const NoteMeta& n : notes) in.earliest_note_due = std::min(in.earliest_note_due, n.next_attempt);
    }
  }
  return in;
}

void apply_server_time(int64_t unix_s, uint32_t received_ms) {
  if (unix_s < kMinPlausibleUnix) return;
  Context& c = ctx();
  std::lock_guard<std::recursive_mutex> lock(c.state);
  // Dalla risposta è passato del tempo (altre note inviate): l'ora del server va portata ad adesso.
  const int64_t target = unix_s + int64_t(uptime_ms() - received_ms) / 1000;
  const int64_t drift = target - c.clock.now();
  if (c.clock.valid() && std::llabs(drift) < kClockToleranceS) return;
  const uint32_t epoch = c.clock.epoch();
  const int64_t delta = c.clock.set(target);
  ESP_LOGI(TAG, "orologio regolato di %lld s", static_cast<long long>(delta));
  // Le note registrate prima, nella stessa epoca, passano all'ora vera; così le attese salvate.
  if (ensure_storage()) c.notes.rebase_clock(delta, epoch);
  c.sync.rebase(delta);
  save_sync_state();
}

SyncReport run_sync(bool force_contact) {
  Context& c = ctx();
  SyncReport report;

  std::unique_lock<std::timed_mutex> radio(c.radio, std::chrono::milliseconds(200));
  if (!radio.owns_lock()) {
    report.error = "occupata";
    return report;
  }

  std::string url, token;
  std::vector<WifiNetwork> networks;
  uint32_t session_cap_s;
  {
    std::lock_guard<std::recursive_mutex> lock(c.state);
    if (!c.config.configured()) {
      report.error = "non_configurata";
      return report;
    }
    url = c.config.api_url();
    token = c.config.token();
    networks = c.config.networks();
    session_cap_s = c.config.settings().sync_max_min * 60;
  }
  if (battery_level(c.battery_mv) == BatteryLevel::Critical) {
    report.error = "batteria_scarica";
    return report;
  }

  report.attempted = true;
  c.syncing = true;
  c.abort_sync = false;
  touch_activity();
  ESP_LOGI(TAG, "inizio sessione");

  const wifi::Result link = wifi::connect_best(networks);
  size_t pending_before = 0;
  {
    std::lock_guard<std::recursive_mutex> lock(c.state);
    if (ensure_storage()) pending_before = c.notes.pending_count();
    if (!link.ok) {
      c.sync.failures += 1;
      const uint32_t wait = pending_before > 0 ? session_backoff_s(c.sync.failures, session_cap_s)
                                               : std::max(kHeartbeatRetryS, session_cap_s);
      c.sync.not_before = c.clock.now() + wait;
      c.sync.last_error = link.error;
      save_sync_state();
    } else {
      c.config.promote_network(link.ssid);
    }
  }
  if (!link.ok) {
    wifi::disconnect();
    report.error = link.error;
    report.kept = int(pending_before);
    c.syncing = false;
    ESP_LOGI(TAG, "nessuna rete: %s", link.error.c_str());
    return report;
  }
  report.connected = true;

  int64_t server_time = 0;
  uint32_t server_time_ms = 0;
  bool got_alerts = false;            // l'ultima risposta riuscita con il campo "avvisi"
  std::vector<int64_t> alerts;
  bool auth_lost = false;
  uint32_t pause_s = 0;
  std::string last_error;

  std::vector<NoteMeta> notes;
  {
    std::lock_guard<std::recursive_mutex> lock(c.state);
    if (ensure_storage()) notes = c.notes.pending();
  }
  size_t remaining = notes.size();

  for (NoteMeta& note : notes) {
    if (c.abort_sync) {
      last_error = "interrotto";
      break;
    }
    const int64_t now = c.clock.now();
    if (note.next_attempt > now) continue;  // ha la sua attesa dopo un errore del server

    net::NoteTiming timing;
    timing.send_recorded_at = note.clock_valid;
    timing.recorded_at = note.recorded_at;
    // L'età vale solo se l'orologio non ha perso il conto tra la registrazione e adesso.
    timing.send_age = note.clock_epoch == c.clock.epoch() && now >= note.recorded_at;
    timing.age_s = now - note.recorded_at;

    const net::Response res = net::post_note(url, token, note, c.notes.audio_path(note.seq), timing,
                                             device_state(remaining - 1), &c.abort_sync);
    if (res.server_time) {
      server_time = res.server_time;
      server_time_ms = res.received_ms;
    }
    if (res.has_alerts && (res.status == 200 || res.status == 201)) {
      got_alerts = true;
      alerts = res.alerts;
    }
    if (res.status != 0) report.contacted = true;
    touch_activity();  // con molte note in coda la sessione è lunga, ma non è bloccata
    if (c.abort_sync && res.status == 0) {
      last_error = "interrotto";
      break;  // interrotto per far posto a una registrazione: non è un errore della nota
    }

    const UploadOutcome outcome = classify_upload(res.status, res.code, res.retry_after_s, note.attempts);
    std::lock_guard<std::recursive_mutex> lock(c.state);
    switch (outcome.action) {
      case UploadAction::Sent:
        c.notes.remove(note.seq);
        ++report.sent;
        --remaining;
        break;
      case UploadAction::Quarantine:
        ESP_LOGW(TAG, "nota %u rifiutata dal server (%d): tra gli scarti", unsigned(note.seq), res.status);
        c.notes.quarantine(note.seq, res.code.empty() ? std::to_string(res.status) : res.code);
        --remaining;
        break;
      case UploadAction::Retry:
        note.last_error = res.status ? std::to_string(res.status) : res.error;
        // L'attesa per nota vale solo se è il server a rifiutarla; se è caduta la rete basta
        // l'attesa tra sessioni, altrimenti una rete ballerina terrebbe ferma la nota per un'ora.
        if (res.status != 0) {
          note.attempts += 1;
          note.next_attempt = c.clock.now() + outcome.delay_s;
        }
        c.notes.save(note);
        last_error = note.last_error;
        break;
      case UploadAction::AuthLost:
        auth_lost = true;
        last_error = "token_non_valido";
        break;
      case UploadAction::Pause:
        pause_s = outcome.delay_s;
        last_error = res.code.empty() ? std::to_string(res.status) : res.code;
        break;
    }
    if (outcome.stop_session) break;
  }

  // Nessuna nota ha parlato col server: contatto semplice, per l'ora e per far sapere all'app
  // quanta batteria resta.
  if (!report.contacted && !c.abort_sync && (force_contact || notes.empty())) {
    const net::Response res = net::get_status(url, token, device_state(remaining));
    if (res.status != 0) report.contacted = true;
    if (res.server_time) {
      server_time = res.server_time;
      server_time_ms = res.received_ms;
    }
    if (res.has_alerts && res.status == 200) {
      got_alerts = true;
      alerts = res.alerts;
    }
    if (res.status == 401) {
      auth_lost = true;
      last_error = "token_non_valido";
    } else if (res.status == 0) {
      last_error = res.error;
    } else if (res.status != 200) {
      const UploadOutcome outcome = classify_upload(res.status, res.code, res.retry_after_s, 0);
      if (outcome.action == UploadAction::Pause) pause_s = outcome.delay_s;
      last_error = res.code.empty() ? std::to_string(res.status) : res.code;
    }
  }

  wifi::disconnect();

  {
    std::lock_guard<std::recursive_mutex> lock(c.state);
    const int64_t now = c.clock.now();
    if (report.contacted) {
      c.sync.failures = 0;
      c.sync.not_before = 0;
      c.sync.last_contact = now;
    } else {
      // Rete trovata ma server muto: stessa attesa di una sessione senza rete.
      c.sync.failures += 1;
      c.sync.not_before = now + session_backoff_s(c.sync.failures, session_cap_s);
    }
    if (auth_lost) {
      c.sync.auth_lost = true;
    } else if (report.contacted) {
      c.sync.auth_lost = false;  // il server ha accettato il token
    }
    if (pause_s) c.sync.pause_until = now + pause_s;
    c.sync.last_error = last_error;
    save_sync_state();
  }
  // L'orologio si regola alla fine: durante la sessione le età delle note usano un solo riferimento.
  if (server_time) apply_server_time(server_time, server_time_ms);
  // Gli avvisi sono istanti veri (UTC): si confrontano con l'orologio appena regolato.
  if (got_alerts) {
    std::lock_guard<std::recursive_mutex> lock(c.state);
    c.alerts.replace(alerts, c.clock.now());
    save_sync_state();
    ESP_LOGI(TAG, "%u avvisi dell'agenda in memoria", unsigned(c.alerts.at.size()));
  }

  report.kept = int(remaining);
  report.error = last_error;
  c.syncing = false;
  touch_activity();
  ESP_LOGI(TAG, "fine sessione: %d inviate, %d in coda%s%s", report.sent, report.kept,
           last_error.empty() ? "" : ", ", last_error.c_str());
  return report;
}

}  // namespace qk::app
