// Le due chiamate alla funzione "dispositivo" del server (protocollo in docs/protocollo.md):
//   POST  corpo = audio della nota      -> 201 creata, 200 già ricevuta
//   GET   contatto periodico senza note -> 200 con l'ora del server
// Tutte e due le risposte portano anche "avvisi": gli istanti dei prossimi avvisi dell'agenda.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "qk/note.h"

namespace qk::net {

struct Response {
  int status = 0;            // 0 = nessuna risposta (rete, TLS, tempo scaduto)
  std::string code;          // campo "codice" della risposta, se c'è
  int64_t server_time = 0;   // campo "ora_server" (unix), 0 se manca
  uint32_t received_ms = 0;  // quando è arrivata (uptime), per non perdere secondi regolando l'orologio
  uint32_t retry_after_s = 0;
  std::string error;         // descrizione dell'errore di rete
  bool has_alerts = false;   // la risposta ha il campo "avvisi" (anche vuoto: nessun avviso)
  std::vector<int64_t> alerts;  // istanti unix dei prossimi avvisi dell'agenda
};

struct DeviceState {
  int battery_pct = -1;      // -1 = non nota
  std::string firmware;
  size_t pending = 0;        // note ancora in coda dopo questa
};

struct NoteTiming {
  bool send_recorded_at = false;  // l'orologio era regolato: si manda l'ora della registrazione
  int64_t recorded_at = 0;
  bool send_age = false;          // l'orologio non si è mai interrotto da allora: si manda l'età
  int64_t age_s = 0;
};

Response post_note(const std::string& url, const std::string& token, const NoteMeta& note,
                   const std::string& audio_path, const NoteTiming& timing, const DeviceState& state,
                   const std::atomic<bool>* abort);

Response get_status(const std::string& url, const std::string& token, const DeviceState& state);

}  // namespace qk::net
