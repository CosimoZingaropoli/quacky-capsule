// Lo stato condiviso del firmware e i punti d'ingresso dei suoi pezzi.
//
// Attività (task) in gioco:
//   principale   decide: inviare, aspettare, spegnersi (app.cpp)
//   tasto        segue la papera e registra (app.cpp)
//   microfono    legge l'audio mentre si registra (recorder.cpp)
//   collegamento esegue i comandi arrivati da USB o Bluetooth (link.cpp)
//   console      legge le righe dalla USB (link.cpp)
//   segnali      LED e cicalino (io.cpp)
//   aggiornamento scarica un firmware nuovo, quando richiesto (ota.cpp)
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "io.h"
#include "platform.h"
#include "qk/config.h"
#include "qk/link/commands.h"
#include "qk/link/session.h"
#include "qk/note.h"
#include "qk/alerts.h"
#include "qk/policy.h"
#include "recorder.h"

namespace qk::app {

enum class WakeCause : uint8_t {
  Button,     // la persona ha premuto la papera
  Scheduled,  // l'orologio ha risvegliato la Capsule per un invio
  Power,      // USB collegata, tasto di reset, riavvio
};

struct Context {
  NvsStore store;
  Config config{store};
  link::LinkKeys keys{store};
  PsaCrypto crypto;
  DeviceClock clock;
  NoteStore notes{"/sd/QUACKY"};
  SyncState sync;
  Alerts alerts;             // avvisi dell'agenda dall'ultimo contatto (qk/alerts.h)
  SignalPlayer signals;
  ButtonMonitor button;
  Recorder recorder;

  // Protegge configurazione, coda delle note e stato dell'invio tra le attività.
  std::recursive_mutex state;
  // Uno solo alla volta usa il WiFi: invio, prove chieste dall'app, aggiornamento.
  std::timed_mutex radio;

  std::atomic<bool> recording{false};       // dalla pressione alla fine della nota
  std::atomic<bool> confirming{false};      // si aspetta una pressione di conferma: non è una nota
  std::atomic<bool> note_recorded{false};   // c'è una nota nuova da inviare
  std::atomic<bool> sync_requested{false};  // l'app ha chiesto di inviare adesso
  std::atomic<bool> abort_sync{false};      // serve la precedenza: l'invio in corso si interrompe
  std::atomic<bool> syncing{false};
  std::atomic<bool> updating{false};
  std::atomic<bool> docked{false};          // alimentata dalla USB (scoperto provando a spegnersi)
  std::atomic<bool> restart_requested{false};
  std::atomic<bool> power_off_requested{false};
  std::atomic<uint32_t> last_activity_ms{0};
  std::atomic<int> battery_mv{-1};

  bool has_last_recording = false;
  RecordingStats last_recording;
};

Context& ctx();

// Avvia tutto e non ritorna (app.cpp).
[[noreturn]] void run(WakeCause cause);

// Da chiamare all'avvio, prima di guardare il tasto. Vero se la Capsule si era messa a riposo con
// il tasto incastrato e ora è libero; se è ancora premuto torna a riposo e non ritorna.
bool resume_after_stuck_button();

// microSD montata e coda delle note pronta; falso se la scheda manca o non si legge.
bool ensure_storage();
void release_storage();

int battery_percent_now();
void touch_activity();

// --- invio (sync.cpp)
struct SyncReport {
  bool attempted = false;
  bool connected = false;
  bool contacted = false;  // il server ha risposto
  int sent = 0;
  int kept = 0;            // note rimaste in coda
  std::string error;
};
void load_sync_state();
void save_sync_state();
PlanInput make_plan_input();
SyncReport run_sync(bool force_contact);
// Regola l'orologio sull'ora del server e sposta di conseguenza note e attese.
void apply_server_time(int64_t unix_s, uint32_t received_ms);

// --- collegamento con l'app (link.cpp)
void link_start(link::Dispatcher& dispatcher);
void link_submit_ble(std::vector<uint8_t> message);
void link_ble_disconnected();
// Avviso spontaneo verso chi è collegato (avanzamento dell'aggiornamento, nota registrata...).
void link_broadcast(const std::string& json_event);

// --- Bluetooth (ble.cpp)
namespace ble {
bool start();
void stop();
bool active();
bool connected();
bool send(const std::vector<uint8_t>& message);
void disconnect();
}  // namespace ble

// --- aggiornamento del firmware (ota.cpp)
bool ota_start(const std::string& url, const std::string& sha256_hex, std::string& error_code);

// --- quello che i comandi chiedono al firmware (services.cpp)
link::Services& services();

}  // namespace qk::app
