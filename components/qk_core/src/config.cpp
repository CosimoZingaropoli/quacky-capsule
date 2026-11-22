#include "qk/config.h"

#include <algorithm>
#include <cstdlib>

#include "qk/util.h"

namespace qk {

namespace {
constexpr const char* kKeyNetworks = "reti";
constexpr const char* kKeyToken = "token";
constexpr const char* kKeyApi = "api";
constexpr const char* kKeySettings = "imp";
constexpr const char* kKeyEpoch = "epoca";
constexpr const char* kKeySeq = "seq";

uint32_t parse_u32(const std::string& text, uint32_t fallback) {
  if (text.empty()) return fallback;
  char* end = nullptr;
  const unsigned long long v = std::strtoull(text.c_str(), &end, 10);
  if (!end || *end != '\0' || v > 0xFFFFFFFFull) return fallback;
  return uint32_t(v);
}
}  // namespace

ButtonMode Settings::button() const {
  return button_mode == 1 ? ButtonMode::Toggle : button_mode == 2 ? ButtonMode::Hold : ButtonMode::Auto;
}

RecordingRules Settings::recording_rules() const {
  RecordingRules rules;
  rules.mode = button();
  rules.hold_mode_ms = hold_mode_ms;
  rules.min_ms = min_rec_ms;
  rules.max_ms = max_rec_s * 1000;
  return rules;
}

const std::vector<SettingInfo>& setting_table() {
  static const std::vector<SettingInfo> table = {
      {"durata_max_s", &Settings::max_rec_s, 10, 300},
      {"durata_min_ms", &Settings::min_rec_ms, 300, 5000},
      {"pressione_avvio_ms", &Settings::start_hold_ms, 300, 3000},
      {"pressione_continua_ms", &Settings::hold_mode_ms, 500, 10000},
      {"modo_tasto", &Settings::button_mode, 0, 2},
      {"guadagno", &Settings::gain_q4, 8, 1024},
      {"volume", &Settings::volume, 0, 3},
      {"led", &Settings::led, 0, 3},
      {"invio_max_min", &Settings::sync_max_min, 5, 720},
      {"contatto_h", &Settings::heartbeat_h, 0, 168},
      {"bluetooth", &Settings::ble, 0, 1},
      {"microfono_sinistro", &Settings::mic_left, 0, 1},
  };
  return table;
}

bool valid_ssid(std::string_view ssid) { return !ssid.empty() && ssid.size() <= 32; }

bool valid_wifi_password(std::string_view password) {
  if (password.empty()) return true;  // rete aperta
  if (password.size() == 64) {        // chiave già derivata, in esadecimale
    std::vector<uint8_t> raw;
    return hex_decode(password, raw);
  }
  if (password.size() < 8 || password.size() > 63) return false;
  for (char c : password) {
    if (c < 32 || c > 126) return false;  // WPA accetta solo ASCII stampabile
  }
  return true;
}

bool valid_token(std::string_view token) {
  if (token.size() != 51 || token.substr(0, 3) != "qk_") return false;
  for (char c : token.substr(3)) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

bool valid_api_url(std::string_view url, bool allow_http) {
  if (url.size() > 200) return false;
  size_t host_start;
  if (url.substr(0, 8) == "https://") {
    host_start = 8;
  } else if (allow_http && url.substr(0, 7) == "http://") {
    host_start = 7;
  } else {
    return false;
  }
  if (url.size() <= host_start) return false;
  for (char c : url) {
    if (c <= 32 || c > 126 || c == '"' || c == '\\' || c == '<' || c == '>') return false;
  }
  const char first = url[host_start];
  return first != '/' && first != ':' && first != '@';
}

void Config::load() {
  std::string text;

  networks_.clear();
  if (store_.get(kKeyNetworks, text)) {
    if (json::Ptr arr = json::parse_array(text)) {
      const cJSON* item = nullptr;
      cJSON_ArrayForEach(item, arr.get()) {
        WifiNetwork n;
        if (json::get_string(item, "s", n.ssid) && valid_ssid(n.ssid)) {
          json::get_string(item, "p", n.password);
          if (networks_.size() < kMaxNetworks) networks_.push_back(std::move(n));
        }
      }
    }
  }

  token_.clear();
  api_url_.clear();
  if (store_.get(kKeyToken, text) && valid_token(text)) token_ = text;
  if (store_.get(kKeyApi, text) && valid_api_url(text, true)) api_url_ = text;
  if (token_.empty() || api_url_.empty()) {
    token_.clear();
    api_url_.clear();
  }

  settings_ = Settings{};
  if (store_.get(kKeySettings, text)) {
    if (json::Ptr obj = json::parse_object(text)) {
      for (const SettingInfo& info : setting_table()) {
        int64_t v = 0;
        if (json::get_int(obj.get(), info.name, v) && v >= info.min && v <= info.max) {
          settings_.*(info.field) = uint32_t(v);
        }
      }
    }
  }

  clock_epoch_ = store_.get(kKeyEpoch, text) ? std::max<uint32_t>(1, parse_u32(text, 1)) : 1;
  next_seq_ = store_.get(kKeySeq, text) ? std::max<uint32_t>(1, parse_u32(text, 1)) : 1;
}

void Config::save_networks() {
  json::Ptr arr = json::make_array();
  for (const WifiNetwork& n : networks_) {
    json::Ptr item = json::make_object();
    json::set(item.get(), "s", n.ssid);
    json::set(item.get(), "p", n.password);
    json::append(arr.get(), std::move(item));
  }
  store_.set(kKeyNetworks, json::dump(arr.get()));
}

bool Config::add_network(const WifiNetwork& network) {
  if (!valid_ssid(network.ssid) || !valid_wifi_password(network.password)) return false;
  auto it = std::find_if(networks_.begin(), networks_.end(),
                         [&](const WifiNetwork& n) { return n.ssid == network.ssid; });
  if (it != networks_.end()) networks_.erase(it);
  // In testa: è la rete appena inserita, quella che si vuole provare per prima.
  networks_.insert(networks_.begin(), network);
  if (networks_.size() > kMaxNetworks) networks_.pop_back();
  save_networks();
  return true;
}

bool Config::remove_network(std::string_view ssid) {
  auto it = std::find_if(networks_.begin(), networks_.end(),
                         [&](const WifiNetwork& n) { return n.ssid == ssid; });
  if (it == networks_.end()) return false;
  networks_.erase(it);
  save_networks();
  return true;
}

void Config::promote_network(std::string_view ssid) {
  auto it = std::find_if(networks_.begin(), networks_.end(),
                         [&](const WifiNetwork& n) { return n.ssid == ssid; });
  if (it == networks_.end() || it == networks_.begin()) return;
  std::rotate(networks_.begin(), it, it + 1);
  save_networks();
}

bool Config::set_backend(std::string_view token, std::string_view api_url, bool allow_http) {
  if (!valid_token(token) || !valid_api_url(api_url, allow_http)) return false;
  token_ = std::string(token);
  api_url_ = std::string(api_url);
  return store_.set(kKeyToken, token_) && store_.set(kKeyApi, api_url_);
}

void Config::clear_backend() {
  token_.clear();
  api_url_.clear();
  store_.erase(kKeyToken);
  store_.erase(kKeyApi);
}

bool Config::set_setting(std::string_view name, int64_t value, std::string* error) {
  for (const SettingInfo& info : setting_table()) {
    if (name != info.name) continue;
    if (value < info.min || value > info.max) {
      if (error) {
        *error = std::string(name) + ": valore tra " + std::to_string(info.min) + " e " + std::to_string(info.max);
      }
      return false;
    }
    settings_.*(info.field) = uint32_t(value);
    save_settings();
    return true;
  }
  if (error) *error = "impostazione sconosciuta: " + std::string(name);
  return false;
}

json::Ptr Config::settings_json() const {
  json::Ptr obj = json::make_object();
  for (const SettingInfo& info : setting_table()) json::set(obj.get(), info.name, settings_.*(info.field));
  return obj;
}

void Config::save_settings() { store_.set(kKeySettings, json::dump(settings_json().get())); }

void Config::bump_clock_epoch() {
  ++clock_epoch_;
  store_.set(kKeyEpoch, std::to_string(clock_epoch_));
}

void Config::set_next_seq(uint32_t seq) {
  if (seq == next_seq_) return;
  next_seq_ = seq;
  store_.set(kKeySeq, std::to_string(seq));
}

void Config::reset() {
  store_.erase_all();
  load();
}

}  // namespace qk
