#include "qk/link/commands.h"

#include "qk/timeutil.h"
#include "qk/util.h"

namespace qk::link {

namespace {

struct Request {
  const cJSON* body = nullptr;
  bool has_id = false;
  int64_t id = 0;
};

json::Ptr reply_ok(const Request& req) {
  json::Ptr obj = json::make_object();
  if (req.has_id) json::set(obj.get(), "id", req.id);
  json::set(obj.get(), "ok", true);
  return obj;
}

json::Ptr reply_error(const Request& req, const char* code, std::string_view message) {
  json::Ptr obj = json::make_object();
  if (req.has_id) json::set(obj.get(), "id", req.id);
  json::set(obj.get(), "ok", false);
  json::set(obj.get(), "codice", code);
  json::set(obj.get(), "errore", message);
  return obj;
}

const char* wifi_error_text(const std::string& code) {
  if (code == "rete_non_trovata") return "Rete non trovata: controlla il nome e che sia a 2,4 GHz";
  if (code == "password_errata") return "Password della rete errata";
  if (code == "nessun_indirizzo") return "La rete non ha assegnato un indirizzo";
  if (code == "tempo_scaduto") return "La rete non ha risposto in tempo";
  if (code == "occupata") return "La Capsule sta registrando o inviando: riprova tra poco";
  return "Collegamento alla rete non riuscito";
}

}  // namespace

Dispatcher::Dispatcher(Config& config, LinkKeys& keys, Services& services, DeviceInfo info,
                       DispatcherOptions options)
    : config_(config), keys_(keys), services_(services), info_(std::move(info)), options_(options) {}

DeviceInfo Dispatcher::device_info() const {
  DeviceInfo info = info_;
  info.configured = config_.configured();
  return info;
}

bool Dispatcher::is_authorized(const Channel& channel) const {
  if (channel.transport == Transport::Ble) return channel.session && channel.session->authorized();
  return channel.authorized || options_.usb_trusted;
}

std::string Dispatcher::handle(std::string_view text, Channel& channel) {
  // Lucchetto sulla configurazione per tutta la durata del comando, tranne che nelle attese.
  std::unique_lock<std::recursive_mutex> guard;
  if (options_.state_mutex) guard = std::unique_lock<std::recursive_mutex>(*options_.state_mutex);
  struct Unlocked {
    explicit Unlocked(std::unique_lock<std::recursive_mutex>& g) : guard(g), held(g.owns_lock()) {
      if (held) guard.unlock();
    }
    ~Unlocked() {
      if (held) guard.lock();
    }
    std::unique_lock<std::recursive_mutex>& guard;
    bool held;
  };

  Request req;
  json::Ptr parsed = json::parse_object(text);
  if (!parsed) return json::dump(reply_error(req, "richiesta_non_valida", "La richiesta non è un oggetto JSON").get());
  req.body = parsed.get();
  req.has_id = json::get_int(req.body, "id", req.id);
  std::string cmd;
  if (!json::get_string(req.body, "cmd", cmd)) {
    return json::dump(reply_error(req, "richiesta_non_valida", "Manca il campo cmd").get());
  }

  const bool authorized = is_authorized(channel);
  const bool usb = channel.transport == Transport::Usb;
  json::Ptr out;

  // ------------------------------------------------------------ sempre permessi
  if (cmd == "info") {
    out = reply_ok(req);
    json::set(out.get(), "modello", info_.model);
    json::set(out.get(), "fw", info_.firmware);
    json::set(out.get(), "proto", kProtocolVersion);
    json::set(out.get(), "dispositivo", info_.id);  // "id" è già il numero della richiesta
    json::set(out.get(), "configurata", config_.configured());
    json::set(out.get(), "collegata", config_.paired());
    json::set(out.get(), "autorizzata", authorized);
    return json::dump(out.get());
  }

  if (cmd == "autorizza") {
    if (!authorized) {
      bool confirmed;
      {
        Unlocked wait(guard);
        confirmed = services_.wait_confirmation(options_.confirm_timeout_s);
      }
      if (!confirmed) {
        return json::dump(reply_error(req, "non_confermato", "Nessuno ha premuto la papera in tempo").get());
      }
      channel.authorized = true;
    }
    out = reply_ok(req);
    if (channel.transport == Transport::Ble && channel.session && !channel.session->authorized()) {
      // La chiave di legame viaggia dentro la sessione cifrata; l'app la conserva per le prossime volte.
      std::string label;
      json::get_string(req.body, "nome", label);
      LinkKey key;
      if (!channel.session->grant(label, key)) {
        return json::dump(reply_error(req, "errore_interno", "Chiave di legame non creata").get());
      }
      json::set(out.get(), "chiave_id", key.id);
      json::set(out.get(), "chiave", base64_encode(key.key.data(), key.key.size()));
    }
    return json::dump(out.get());
  }

  // ------------------------------------------------------------ con il cavo, anche senza conferma
  if (cmd == "stato" || cmd == "diagnosi") {
    if (!authorized && !usb) {
      return json::dump(reply_error(req, "non_autorizzata", "Prima serve la conferma con la papera").get());
    }
    json::Ptr data;
    {
      Unlocked wait(guard);  // la diagnosi ascolta il microfono per un secondo
      data = cmd == "stato" ? services_.status() : services_.diagnose();
    }
    out = reply_ok(req);
    json::set(out.get(), cmd.c_str(), std::move(data));
    return json::dump(out.get());
  }

  if (!authorized) {
    return json::dump(reply_error(req, "non_autorizzata", "Prima serve la conferma con la papera").get());
  }

  // ------------------------------------------------------------ reti WiFi
  if (cmd == "reti.elenco") {
    out = reply_ok(req);
    json::Ptr arr = json::make_array();
    for (const WifiNetwork& n : config_.networks()) {
      json::Ptr item = json::make_object();
      json::set(item.get(), "ssid", n.ssid);
      json::set(item.get(), "aperta", n.password.empty());
      json::append(arr.get(), std::move(item));
    }
    json::set(out.get(), "reti", std::move(arr));
    return json::dump(out.get());
  }

  if (cmd == "reti.cerca") {
    std::string error;
    json::Ptr found;
    {
      Unlocked wait(guard);
      found = services_.wifi_scan(error);
    }
    if (!found) return json::dump(reply_error(req, error.empty() ? "ricerca_fallita" : error.c_str(), wifi_error_text(error)).get());
    cJSON* item = nullptr;
    cJSON_ArrayForEach(item, found.get()) {
      std::string ssid;
      bool saved = false;
      if (json::get_string(item, "ssid", ssid)) {
        for (const WifiNetwork& n : config_.networks()) saved = saved || n.ssid == ssid;
      }
      json::set(item, "salvata", saved);
    }
    out = reply_ok(req);
    json::set(out.get(), "reti", std::move(found));
    return json::dump(out.get());
  }

  if (cmd == "reti.aggiungi") {
    WifiNetwork network;
    if (!json::get_string(req.body, "ssid", network.ssid) || !valid_ssid(network.ssid)) {
      return json::dump(reply_error(req, "ssid_non_valido", "Il nome della rete deve avere da 1 a 32 caratteri").get());
    }
    json::get_string(req.body, "password", network.password);
    if (!valid_wifi_password(network.password)) {
      return json::dump(reply_error(req, "password_non_valida", "La password deve avere da 8 a 63 caratteri (vuota per una rete aperta)").get());
    }
    bool test = true;
    json::get_bool(req.body, "prova", test);
    if (test) {
      std::string error;
      bool reachable;
      {
        Unlocked wait(guard);
        reachable = services_.wifi_test(network, error);
      }
      if (!reachable) {
        return json::dump(reply_error(req, error.empty() ? "collegamento_fallito" : error.c_str(), wifi_error_text(error)).get());
      }
    }
    if (!config_.add_network(network)) {
      return json::dump(reply_error(req, "errore_interno", "Rete non salvata").get());
    }
    services_.config_changed(false);
    out = reply_ok(req);
    json::set(out.get(), "provata", test);
    json::set(out.get(), "reti", config_.networks().size());
    return json::dump(out.get());
  }

  if (cmd == "reti.rimuovi") {
    std::string ssid;
    if (!json::get_string(req.body, "ssid", ssid) || !config_.remove_network(ssid)) {
      return json::dump(reply_error(req, "rete_non_trovata", "Questa rete non è tra quelle salvate").get());
    }
    services_.config_changed(false);
    return json::dump(reply_ok(req).get());
  }

  // ------------------------------------------------------------ collegamento all'account
  if (cmd == "collega") {
    std::string token, api, notes;
    if (!json::get_string(req.body, "token", token) || !valid_token(token)) {
      return json::dump(reply_error(req, "token_non_valido", "Il token della Capsule non ha il formato atteso").get());
    }
    if (!json::get_string(req.body, "api", api) || !valid_api_url(api, options_.allow_http)) {
      return json::dump(reply_error(req, "indirizzo_non_valido", "L'indirizzo del server deve cominciare con https://").get());
    }
    json::get_string(req.body, "note", notes);
    if (!notes.empty() && notes != "tieni" && notes != "elimina") {
      return json::dump(reply_error(req, "richiesta_non_valida", "note: \"tieni\" oppure \"elimina\"").get());
    }
    // Le note già registrate andrebbero all'account nuovo: decide l'app se tenerle.
    if (notes == "elimina") services_.wipe_notes();
    if (!config_.set_backend(token, api, options_.allow_http)) {
      return json::dump(reply_error(req, "errore_interno", "Collegamento non salvato").get());
    }
    services_.config_changed(true);
    out = reply_ok(req);
    json::set(out.get(), "configurata", config_.configured());
    return json::dump(out.get());
  }

  if (cmd == "scollega") {
    config_.clear_backend();
    services_.config_changed(true);
    return json::dump(reply_ok(req).get());
  }

  if (cmd == "prova") {
    json::Ptr result;
    {
      Unlocked wait(guard);
      result = services_.backend_test();
    }
    out = reply_ok(req);
    json::set(out.get(), "prova", std::move(result));
    return json::dump(out.get());
  }

  // ------------------------------------------------------------ orologio e impostazioni
  if (cmd == "ora") {
    int64_t unix_s = 0;
    std::string iso;
    if (!json::get_int(req.body, "unix", unix_s)) {
      if (!json::get_string(req.body, "iso", iso) || !parse_iso8601(iso, unix_s)) {
        return json::dump(reply_error(req, "richiesta_non_valida", "Serve unix (secondi) oppure iso").get());
      }
    }
    if (unix_s < kMinPlausibleUnix || unix_s > kMinPlausibleUnix + 50LL * 365 * 86400) {
      return json::dump(reply_error(req, "ora_non_valida", "Ora fuori dai limiti").get());
    }
    if (!services_.set_clock(unix_s)) {
      return json::dump(reply_error(req, "errore_interno", "Orologio non regolato").get());
    }
    return json::dump(reply_ok(req).get());
  }

  if (cmd == "impostazioni") {
    out = reply_ok(req);
    json::set(out.get(), "impostazioni", config_.settings_json());
    return json::dump(out.get());
  }

  if (cmd == "imposta") {
    const cJSON* values = json::get_object(req.body, "valori");
    if (!values) return json::dump(reply_error(req, "richiesta_non_valida", "Manca l'oggetto valori").get());
    // Prima si controlla tutto, poi si applica: una richiesta sbagliata a metà non cambia nulla.
    const cJSON* item = nullptr;
    cJSON_ArrayForEach(item, values) {
      bool known = false;
      for (const SettingInfo& info : setting_table()) {
        if (std::string_view(info.name) != item->string) continue;
        known = true;
        if (!cJSON_IsNumber(item) || item->valuedouble < info.min || item->valuedouble > info.max ||
            item->valuedouble != double(int64_t(item->valuedouble))) {
          const std::string message = std::string(info.name) + ": numero intero tra " +
                                      std::to_string(info.min) + " e " + std::to_string(info.max);
          return json::dump(reply_error(req, "valore_non_valido", message).get());
        }
      }
      if (!known) {
        return json::dump(reply_error(req, "impostazione_sconosciuta", std::string("Impostazione sconosciuta: ") + item->string).get());
      }
    }
    cJSON_ArrayForEach(item, values) config_.set_setting(item->string, int64_t(item->valuedouble));
    services_.config_changed(false);
    out = reply_ok(req);
    json::set(out.get(), "impostazioni", config_.settings_json());
    return json::dump(out.get());
  }

  // ------------------------------------------------------------ note e invio
  if (cmd == "sincronizza") {
    services_.request_sync();
    return json::dump(reply_ok(req).get());
  }

  if (cmd == "note.elenco") {
    out = reply_ok(req);
    json::set(out.get(), "note", services_.notes());
    return json::dump(out.get());
  }

  // ------------------------------------------------------------ manutenzione
  if (cmd == "aggiorna") {
    std::string url, sha256, error;
    std::vector<uint8_t> digest;
    if (!json::get_string(req.body, "url", url) || !valid_api_url(url, options_.allow_http)) {
      return json::dump(reply_error(req, "indirizzo_non_valido", "L'indirizzo del firmware deve cominciare con https://").get());
    }
    if (!json::get_string(req.body, "sha256", sha256) || !hex_decode(sha256, digest) || digest.size() != 32) {
      return json::dump(reply_error(req, "impronta_non_valida", "sha256: 64 cifre esadecimali").get());
    }
    if (!services_.start_update(url, sha256, error)) {
      return json::dump(reply_error(req, error.empty() ? "aggiornamento_rifiutato" : error.c_str(), "Aggiornamento non avviato").get());
    }
    return json::dump(reply_ok(req).get());
  }

  if (cmd == "segnale") {
    std::string name;
    bool played = false;
    if (json::get_string(req.body, "nome", name)) {
      Unlocked wait(guard);
      played = services_.play_signal(name);
    }
    if (!played) {
      return json::dump(reply_error(req, "segnale_sconosciuto", "Segnale sconosciuto").get());
    }
    return json::dump(reply_ok(req).get());
  }

  if (cmd == "chiavi.dimentica") {
    keys_.clear();
    return json::dump(reply_ok(req).get());
  }

  if (cmd == "ripristina") {
    bool notes = false;
    json::get_bool(req.body, "note", notes);
    if (notes) services_.wipe_notes();
    keys_.clear();
    config_.reset();
    services_.config_changed(true);
    services_.restart(false);
    return json::dump(reply_ok(req).get());
  }

  if (cmd == "riavvia" || cmd == "spegni") {
    services_.restart(cmd == "spegni");
    return json::dump(reply_ok(req).get());
  }

  return json::dump(reply_error(req, "comando_sconosciuto", "Comando sconosciuto: " + cmd).get());
}

}  // namespace qk::link
