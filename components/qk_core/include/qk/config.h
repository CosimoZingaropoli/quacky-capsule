// Configurazione della Capsule: reti WiFi, collegamento all'account, impostazioni.
// Sta nella memoria non volatile (NVS); qui c'è solo la logica, la memoria è un'interfaccia.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "qk/gesture.h"
#include "qk/json.h"

namespace qk {

// Memoria chiave-valore persistente. Sulla Capsule è l'NVS, nelle prove una mappa in memoria.
class KeyValueStore {
 public:
  virtual ~KeyValueStore() = default;
  virtual bool get(const char* key, std::string& value) = 0;
  virtual bool set(const char* key, std::string_view value) = 0;
  virtual bool erase(const char* key) = 0;
  virtual bool erase_all() = 0;
};

struct WifiNetwork {
  std::string ssid;
  std::string password;  // vuota = rete aperta
};

struct Settings {
  uint32_t max_rec_s = 300;       // durata massima di una nota (5 minuti = 9,6 MB, sotto il limite del server)
  uint32_t min_rec_ms = 1200;     // più corta: annullata
  uint32_t start_hold_ms = 600;   // pressione necessaria per iniziare
  uint32_t hold_mode_ms = 1500;   // oltre: registrazione "a pressione"
  uint32_t button_mode = 0;       // 0 automatico, 1 interruttore, 2 a pressione
  uint32_t gain_q4 = 128;         // guadagno del microfono in sedicesimi (128 = 8x)
  uint32_t volume = 2;            // cicalino: 0 muto .. 3 forte
  uint32_t led = 2;               // luminosità del LED: 0 spento .. 3 forte
  uint32_t sync_max_min = 30;     // attesa massima tra due tentativi d'invio con note in coda
  uint32_t heartbeat_h = 24;      // contatto periodico col server senza note (0 = mai)
  uint32_t ble = 1;               // collegamento Bluetooth all'app quando è in carica
  uint32_t mic_left = 0;          // canale PDM del microfono (0 destro, 1 sinistro)

  ButtonMode button() const;
  RecordingRules recording_rules() const;
};

struct SettingInfo {
  const char* name;
  uint32_t Settings::*field;
  uint32_t min;
  uint32_t max;
};
const std::vector<SettingInfo>& setting_table();

bool valid_ssid(std::string_view ssid);
bool valid_wifi_password(std::string_view password);
bool valid_token(std::string_view token);
// Solo https, salvo allow_http (sviluppo in locale).
bool valid_api_url(std::string_view url, bool allow_http);

constexpr size_t kMaxNetworks = 5;

class Config {
 public:
  explicit Config(KeyValueStore& store) : store_(store) {}

  void load();

  // --- reti WiFi ---
  const std::vector<WifiNetwork>& networks() const { return networks_; }
  // Aggiunge o aggiorna. Se le reti sono già kMaxNetworks toglie la più vecchia.
  bool add_network(const WifiNetwork& network);
  bool remove_network(std::string_view ssid);
  // Porta in testa la rete che ha funzionato: la prossima volta si prova per prima.
  void promote_network(std::string_view ssid);

  // --- collegamento all'account ---
  const std::string& token() const { return token_; }
  const std::string& api_url() const { return api_url_; }
  bool paired() const { return !token_.empty() && !api_url_.empty(); }
  bool set_backend(std::string_view token, std::string_view api_url, bool allow_http);
  void clear_backend();
  bool configured() const { return paired() && !networks_.empty(); }

  // --- impostazioni ---
  const Settings& settings() const { return settings_; }
  // Falso se il nome non esiste o il valore è fuori dai limiti.
  bool set_setting(std::string_view name, int64_t value, std::string* error = nullptr);
  json::Ptr settings_json() const;

  // --- contatori e stato vario ---
  uint32_t clock_epoch() const { return clock_epoch_; }
  void bump_clock_epoch();
  uint32_t next_seq() const { return next_seq_; }
  void set_next_seq(uint32_t seq);

  // Cancella tutto (ripristino di fabbrica).
  void reset();

 private:
  void save_networks();
  void save_settings();

  KeyValueStore& store_;
  std::vector<WifiNetwork> networks_;
  std::string token_;
  std::string api_url_;
  Settings settings_;
  uint32_t clock_epoch_ = 1;
  uint32_t next_seq_ = 1;
};

}  // namespace qk
