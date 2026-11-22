#include "wifi.h"

#include <algorithm>
#include <atomic>
#include <cstring>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

namespace qk::wifi {

namespace {
const char* TAG = "wifi";

constexpr EventBits_t kGotIp = BIT0;
constexpr EventBits_t kDisconnected = BIT1;

bool g_initialized = false;
bool g_started = false;
EventGroupHandle_t g_events = nullptr;
std::atomic<int> g_last_reason{0};
std::atomic<bool> g_connected{false};

void on_event(void*, esp_event_base_t base, int32_t id, void* data) {
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    const auto* event = static_cast<wifi_event_sta_disconnected_t*>(data);
    g_last_reason = event->reason;
    g_connected = false;
    xEventGroupSetBits(g_events, kDisconnected);
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    g_connected = true;
    xEventGroupSetBits(g_events, kGotIp);
  }
}

bool ensure_started() {
  if (!g_initialized) {
    g_events = xEventGroupCreate();
    if (esp_netif_init() != ESP_OK) return false;
    const esp_err_t loop = esp_event_loop_create_default();
    if (loop != ESP_OK && loop != ESP_ERR_INVALID_STATE) return false;
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&cfg) != ESP_OK) return false;
    // Le reti le conserva la configurazione di Quacky: la libreria non deve scriverle per conto suo.
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &on_event, nullptr, nullptr);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &on_event, nullptr, nullptr);
    g_initialized = true;
  }
  if (!g_started) {
    if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK || esp_wifi_start() != ESP_OK) {
      ESP_LOGE(TAG, "radio non avviata");
      return false;
    }
    g_started = true;
  }
  return true;
}

const char* reason_to_error(int reason) {
  switch (reason) {
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
      return "rete_non_trovata";
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
      return "password_errata";
    default:
      return "tempo_scaduto";
  }
}

struct Seen {
  std::string ssid;
  int rssi = -127;
  uint8_t channel = 0;
  bool secure = false;
};

// Ricerca attiva su tutti i canali; una voce per nome di rete, con il segnale migliore.
bool scan_networks(std::vector<Seen>& out) {
  if (!ensure_started()) return false;
  esp_wifi_disconnect();
  wifi_scan_config_t cfg = {};
  cfg.show_hidden = false;
  cfg.scan_type = WIFI_SCAN_TYPE_ACTIVE;
  cfg.scan_time.active.min = 60;
  cfg.scan_time.active.max = 110;
  if (esp_wifi_scan_start(&cfg, true) != ESP_OK) return false;
  uint16_t count = 0;
  esp_wifi_scan_get_ap_num(&count);
  if (count > 30) count = 30;
  std::vector<wifi_ap_record_t> records(count);
  if (count && esp_wifi_scan_get_ap_records(&count, records.data()) != ESP_OK) {
    esp_wifi_clear_ap_list();
    return false;
  }
  out.clear();
  for (uint16_t i = 0; i < count; ++i) {
    const char* name = reinterpret_cast<const char*>(records[i].ssid);
    if (name[0] == '\0') continue;
    auto it = std::find_if(out.begin(), out.end(), [&](const Seen& s) { return s.ssid == name; });
    if (it == out.end()) {
      out.push_back({name, records[i].rssi, records[i].primary, records[i].authmode != WIFI_AUTH_OPEN});
    } else if (records[i].rssi > it->rssi) {
      it->rssi = records[i].rssi;
      it->channel = records[i].primary;
    }
  }
  std::sort(out.begin(), out.end(), [](const Seen& a, const Seen& b) { return a.rssi > b.rssi; });
  return true;
}

Result connect_on_channel(const WifiNetwork& network, uint8_t channel, uint32_t timeout_ms) {
  Result result;
  result.ssid = network.ssid;
  if (!ensure_started()) {
    result.error = "errore_radio";
    return result;
  }
  esp_wifi_disconnect();

  wifi_config_t cfg = {};
  std::strncpy(reinterpret_cast<char*>(cfg.sta.ssid), network.ssid.c_str(), sizeof(cfg.sta.ssid));
  std::strncpy(reinterpret_cast<char*>(cfg.sta.password), network.password.c_str(), sizeof(cfg.sta.password));
  cfg.sta.scan_method = channel ? WIFI_FAST_SCAN : WIFI_ALL_CHANNEL_SCAN;
  cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
  cfg.sta.channel = channel;
  cfg.sta.threshold.authmode = network.password.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA_PSK;
  cfg.sta.pmf_cfg.capable = true;
  cfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
  if (esp_wifi_set_config(WIFI_IF_STA, &cfg) != ESP_OK) {
    result.error = "errore_radio";
    return result;
  }

  // Due tentativi: il primo può cadere per un disturbo, ma una password sbagliata non migliora.
  const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
  for (int attempt = 0; attempt < 2; ++attempt) {
    xEventGroupClearBits(g_events, kGotIp | kDisconnected);
    g_last_reason = 0;
    if (esp_wifi_connect() != ESP_OK) {
      result.error = "errore_radio";
      return result;
    }
    const int32_t remaining = int32_t(deadline - xTaskGetTickCount());
    if (remaining <= 0) break;
    const EventBits_t bits =
        xEventGroupWaitBits(g_events, kGotIp | kDisconnected, pdTRUE, pdFALSE, TickType_t(remaining));
    if (bits & kGotIp) {
      wifi_ap_record_t ap = {};
      if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) result.rssi = ap.rssi;
      result.ok = true;
      return result;
    }
    if (!(bits & kDisconnected)) {
      // Collegata ma senza indirizzo, oppure nessuna risposta.
      result.error = g_last_reason == 0 ? "nessun_indirizzo" : "tempo_scaduto";
      break;
    }
    result.error = reason_to_error(g_last_reason);
    if (result.error != std::string("tempo_scaduto")) break;
  }
  if (result.error.empty()) result.error = "tempo_scaduto";
  esp_wifi_disconnect();
  ESP_LOGW(TAG, "collegamento non riuscito: %s (motivo %d)", result.error.c_str(), g_last_reason.load());
  return result;
}

}  // namespace

json::Ptr scan(std::string& error) {
  std::vector<Seen> seen;
  if (!scan_networks(seen)) {
    error = "ricerca_fallita";
    return nullptr;
  }
  json::Ptr arr = json::make_array();
  for (const Seen& s : seen) {
    json::Ptr item = json::make_object();
    json::set(item.get(), "ssid", s.ssid);
    json::set(item.get(), "rssi", s.rssi);
    json::set(item.get(), "sicura", s.secure);
    json::append(arr.get(), std::move(item));
  }
  return arr;
}

Result connect(const WifiNetwork& network, uint32_t timeout_ms) {
  return connect_on_channel(network, 0, timeout_ms);
}

Result connect_best(const std::vector<WifiNetwork>& networks, uint32_t timeout_ms) {
  Result result;
  if (networks.empty()) {
    result.error = "nessuna_rete";
    return result;
  }
  std::vector<Seen> seen;
  if (!scan_networks(seen)) {
    result.error = "errore_radio";
    return result;
  }
  result.error = "rete_non_trovata";
  // seen è in ordine di segnale: si prova prima la rete salvata che arriva più forte.
  for (const Seen& s : seen) {
    auto it = std::find_if(networks.begin(), networks.end(), [&](const WifiNetwork& n) { return n.ssid == s.ssid; });
    if (it == networks.end()) continue;
    result = connect_on_channel(*it, s.channel, timeout_ms);
    if (result.ok) return result;
  }
  return result;
}

void disconnect() {
  if (!g_started) return;
  esp_wifi_disconnect();
  esp_wifi_stop();
  g_started = false;
  g_connected = false;
}

bool connected() { return g_connected; }

}  // namespace qk::wifi
