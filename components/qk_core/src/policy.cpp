#include "qk/policy.h"

#include <algorithm>

#include "qk/alerts.h"
#include "qk/json.h"
#include "qk/util.h"

namespace qk {

namespace {
constexpr uint32_t kHour = 3600;
}

uint32_t note_backoff_s(int attempts) {
  static const uint32_t kSteps[] = {60, 300, 900, 1800, 3600};
  if (attempts < 1) attempts = 1;
  const int n = int(sizeof(kSteps) / sizeof(kSteps[0]));
  return kSteps[std::min(attempts, n) - 1];
}

uint32_t session_backoff_s(int failures, uint32_t cap_s) {
  static const uint32_t kSteps[] = {120, 300, 600, 1200, 1800, 3600, 7200, 14400};
  if (failures < 1) failures = 1;
  const int n = int(sizeof(kSteps) / sizeof(kSteps[0]));
  const uint32_t step = kSteps[std::min(failures, n) - 1];
  return std::min(step, std::max(cap_s, kSteps[0]));
}

UploadOutcome classify_upload(int status, std::string_view code, uint32_t retry_after_s, int attempts) {
  UploadOutcome out;
  if (status == 200 || status == 201) {
    out.action = UploadAction::Sent;
    return out;
  }
  if (status == 0) {  // nessuna risposta: la rete è caduta, inutile provare le altre note
    out.action = UploadAction::Retry;
    out.delay_s = note_backoff_s(attempts + 1);
    out.stop_session = true;
    return out;
  }
  if (status == 401) {
    out.action = UploadAction::AuthLost;
    out.stop_session = true;
    return out;
  }
  if (status == 400 || status == 409 || status == 413 || status == 415 || status == 422) {
    out.action = UploadAction::Quarantine;
    return out;
  }
  if (status == 402 || status == 403 || status == 404) {
    // Consensi mancanti, account sospeso o da professionista, indirizzo sbagliato: lo sblocca la
    // persona dall'app, non un nuovo tentativo tra un minuto.
    out.action = UploadAction::Pause;
    out.delay_s = 6 * kHour;
    out.stop_session = true;
    return out;
  }
  if (status == 429) {
    out.action = UploadAction::Pause;
    out.stop_session = true;
    if (retry_after_s > 0) {
      out.delay_s = clamp<uint32_t>(retry_after_s, 60, 24 * kHour);
    } else if (code == "tetto_mensile") {
      out.delay_s = 12 * kHour;
    } else if (code == "gratuito_esaurito") {
      out.delay_s = 6 * kHour;
    } else {
      out.delay_s = kHour;
    }
    return out;
  }
  // 408, 5xx e tutto il resto: errore del server o di passaggio.
  out.action = UploadAction::Retry;
  out.delay_s = note_backoff_s(attempts + 1);
  out.stop_session = status >= 500;
  return out;
}

std::string SyncState::to_json() const {
  json::Ptr obj = json::make_object();
  json::set(obj.get(), "falliti", failures);
  json::set(obj.get(), "non_prima", not_before);
  json::set(obj.get(), "pausa", pause_until);
  json::set(obj.get(), "ricollega", auth_lost);
  json::set(obj.get(), "contatto", last_contact);
  if (!last_error.empty()) json::set(obj.get(), "errore", last_error);
  return json::dump(obj.get());
}

SyncState SyncState::from_json(std::string_view text) {
  SyncState s;
  json::Ptr obj = json::parse_object(text);
  if (!obj) return s;
  int64_t failures = 0;
  json::get_int(obj.get(), "falliti", failures);
  s.failures = int(clamp<int64_t>(failures, 0, 1000));
  json::get_int(obj.get(), "non_prima", s.not_before);
  json::get_int(obj.get(), "pausa", s.pause_until);
  json::get_bool(obj.get(), "ricollega", s.auth_lost);
  json::get_int(obj.get(), "contatto", s.last_contact);
  json::get_string(obj.get(), "errore", s.last_error);
  return s;
}

void SyncState::rebase(int64_t delta_s) {
  if (not_before) not_before += delta_s;
  if (pause_until) pause_until += delta_s;
  if (last_contact) last_contact += delta_s;
}

namespace {

// Istante del prossimo lavoro utile, oppure -1 se non c'è nulla da fare.
int64_t next_work_at(const PlanInput& in) {
  if (!in.configured || in.sync.auth_lost) return -1;
  const int64_t gate = std::max(in.sync.not_before, in.sync.pause_until);
  int64_t at = -1;
  if (in.pending > 0) at = std::max(in.earliest_note_due, gate);
  if (in.heartbeat_s > 0) {
    // Mai sentito il server (appena collegata): il primo contatto è subito.
    const int64_t due = in.sync.last_contact ? in.sync.last_contact + int64_t(in.heartbeat_s) : in.now;
    const int64_t hb = std::max(due, gate);
    if (at < 0 || hb < at) at = hb;
  }
  return at;
}

}  // namespace

bool sync_due(const PlanInput& in) {
  const int64_t at = next_work_at(in);
  return at >= 0 && at <= in.now;
}

WakePlan plan_next_wake(const PlanInput& in) {
  WakePlan plan;
  int64_t at = next_work_at(in);
  if (in.next_alert > 0) {
    // Oltre i quattro minuti l'orologio sveglia al minuto, arrotondando in su: ci si alza un po' prima.
    const int64_t alert_at = in.next_alert - in.now > 255 ? in.next_alert - kAlertLeadS : in.next_alert;
    if (at < 0 || alert_at < at) at = alert_at;
  }
  if (at < 0) return plan;
  plan.wake = true;
  const int64_t wait = at - in.now;
  plan.in_s = uint32_t(clamp<int64_t>(wait, kMinWakeS, kMaxWakeS));
  return plan;
}

}  // namespace qk
