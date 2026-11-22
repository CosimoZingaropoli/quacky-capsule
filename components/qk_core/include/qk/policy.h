// Regole dell'invio: cosa fare dopo ogni risposta del server, quanto aspettare prima di riprovare
// e quando la Capsule deve risvegliarsi.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace qk {

enum class UploadAction : uint8_t {
  Sent,        // ricevuta: la nota si elimina dalla microSD
  Retry,       // problema passeggero: si riprova più tardi
  Quarantine,  // il server non l'accetterà mai (vuota, troppo grande...): tra gli scarti
  AuthLost,    // token non valido o revocato: serve un nuovo collegamento dall'app
  Pause,       // consensi mancanti, tetto del mese...: inutile insistere, si aspetta
};

struct UploadOutcome {
  UploadAction action = UploadAction::Retry;
  uint32_t delay_s = 0;        // attesa per Retry (nota) o Pause (tutta la Capsule)
  bool stop_session = false;   // inutile provare le altre note adesso
};

// http_status 0 = nessuna risposta (rete, TLS, tempo scaduto). code = campo "codice" della risposta.
// retry_after_s = intestazione Retry-After, 0 se assente. attempts = tentativi già falliti.
UploadOutcome classify_upload(int http_status, std::string_view code, uint32_t retry_after_s,
                              int attempts);

// Attesa dopo l'ennesimo tentativo fallito di una nota.
uint32_t note_backoff_s(int attempts);
// Attesa dopo l'ennesima sessione senza rete, fino a cap_s.
uint32_t session_backoff_s(int failures, uint32_t cap_s);

// Stato dell'invio che sopravvive allo spegnimento. Tutti gli istanti sono sull'orologio della Capsule.
struct SyncState {
  int failures = 0;          // sessioni consecutive senza rete
  int64_t not_before = 0;    // non tentare prima (attesa tra sessioni)
  int64_t pause_until = 0;   // il server ha chiesto di aspettare
  bool auth_lost = false;    // serve ricollegare la Capsule
  int64_t last_contact = 0;  // ultimo contatto riuscito col server
  std::string last_error;    // ultimo problema, per l'app

  std::string to_json() const;
  static SyncState from_json(std::string_view text);
  void rebase(int64_t delta_s);
};

struct PlanInput {
  int64_t now = 0;
  bool configured = false;       // token, indirizzo del server e almeno una rete
  size_t pending = 0;
  int64_t earliest_note_due = 0; // minimo next_attempt tra le note in coda
  uint32_t heartbeat_s = 0;      // contatto periodico anche senza note (0 = mai)
  int64_t next_alert = 0;        // prossimo avviso dell'agenda da suonare (0 = nessuno), vedi qk/alerts.h
  SyncState sync;
};

// C'è qualcosa da inviare adesso?
bool sync_due(const PlanInput& in);

struct WakePlan {
  bool wake = false;
  uint32_t in_s = 0;
};
// Tra quanto risvegliarsi per il prossimo tentativo o il prossimo avviso; wake = false se non c'è
// nulla da fare. Gli avvisi suonano anche con il token revocato: la lista è quella dell'ultimo contatto.
WakePlan plan_next_wake(const PlanInput& in);

constexpr uint32_t kMinWakeS = 60;
constexpr uint32_t kMaxWakeS = 24 * 3600;

}  // namespace qk
