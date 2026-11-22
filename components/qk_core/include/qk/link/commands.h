// I comandi che l'app (o lo strumento da riga di comando) manda alla Capsule, uguali su USB e
// Bluetooth. Ogni richiesta è un oggetto JSON {"id": n, "cmd": "...", ...}; la risposta riporta lo
// stesso id con "ok": true, oppure "ok": false con "codice" (per il programma) ed "errore" (da leggere).
//
// Senza autorizzazione rispondono solo "info" e "autorizza" (su USB anche "stato" e "diagnosi",
// perché chi ha il cavo in mano ha già la Capsule). L'autorizzazione è la pressione della papera.
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

#include "qk/config.h"
#include "qk/json.h"
#include "qk/link/session.h"

namespace qk::link {

enum class Transport : uint8_t { Usb, Ble };

// Quello che i comandi chiedono al resto del firmware. Nelle prove è finto.
class Services {
 public:
  virtual ~Services() = default;

  virtual json::Ptr status() = 0;
  virtual json::Ptr diagnose() = 0;
  // Elenco delle reti visibili: [{"ssid","rssi","sicura"}]. Null con error valorizzato se fallisce.
  virtual json::Ptr wifi_scan(std::string& error_code) = 0;
  // Prova a collegarsi alla rete. In caso di errore: rete_non_trovata, password_errata,
  // nessun_indirizzo, tempo_scaduto.
  virtual bool wifi_test(const WifiNetwork& network, std::string& error_code) = 0;
  // Si collega con le reti salvate e chiama il server: {"wifi":{...},"server":{...}}.
  virtual json::Ptr backend_test() = 0;
  virtual bool set_clock(int64_t unix_s) = 0;
  virtual void request_sync() = 0;
  virtual json::Ptr notes() = 0;
  virtual void wipe_notes() = 0;
  virtual bool start_update(const std::string& url, const std::string& sha256, std::string& error_code) = 0;
  // Fa lampeggiare il LED e aspetta che la persona prema il tasto.
  virtual bool wait_confirmation(uint32_t timeout_s) = 0;
  virtual bool play_signal(std::string_view name) = 0;
  virtual void restart(bool power_off) = 0;
  // La configurazione è cambiata (reti, collegamento, impostazioni).
  virtual void config_changed(bool backend_changed) = 0;
};

struct Channel {
  Transport transport = Transport::Usb;
  bool authorized = false;     // USB: dopo "autorizza". Bluetooth: segue la sessione.
  Session* session = nullptr;  // solo Bluetooth
};

struct DispatcherOptions {
  bool usb_trusted = false;  // sviluppo: su USB non chiedere la conferma col tasto
  bool allow_http = false;   // sviluppo: accetta un server in http (Supabase in locale)
  uint32_t confirm_timeout_s = 30;
  // Se la configurazione è condivisa con altre attività, il lucchetto che la protegge. I comandi lo
  // tengono mentre la leggono o la cambiano e lo lasciano durante le operazioni lunghe (prova del
  // WiFi, attesa della conferma), così non fermano mai il resto del firmware.
  std::recursive_mutex* state_mutex = nullptr;
};

class Dispatcher {
 public:
  Dispatcher(Config& config, LinkKeys& keys, Services& services, DeviceInfo info, DispatcherOptions options = {});

  // Esegue una richiesta e restituisce la risposta JSON (sempre una riga).
  std::string handle(std::string_view request, Channel& channel);

  DeviceInfo device_info() const;

 private:
  bool is_authorized(const Channel& channel) const;

  Config& config_;
  LinkKeys& keys_;
  Services& services_;
  DeviceInfo info_;
  DispatcherOptions options_;
};

}  // namespace qk::link
