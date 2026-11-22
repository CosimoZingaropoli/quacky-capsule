#include "net.h"

#include <cstdio>
#include <cstdlib>
#include <strings.h>
#include <vector>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "platform.h"
#include "qk/fsutil.h"
#include "qk/json.h"
#include "qk/timeutil.h"

namespace qk::net {

namespace {
const char* TAG = "rete";
constexpr int kTimeoutMs = 15000;
constexpr size_t kChunk = 4096;

struct Capture {
  uint32_t retry_after_s = 0;
};

esp_err_t on_http_event(esp_http_client_event_t* event) {
  if (event->event_id == HTTP_EVENT_ON_HEADER && event->user_data && event->header_key &&
      strcasecmp(event->header_key, "Retry-After") == 0) {
    static_cast<Capture*>(event->user_data)->retry_after_s = uint32_t(std::strtoul(event->header_value, nullptr, 10));
  }
  return ESP_OK;
}

esp_http_client_handle_t make_client(const std::string& url, esp_http_client_method_t method, Capture* capture) {
  esp_http_client_config_t cfg = {};
  cfg.url = url.c_str();
  cfg.method = method;
  cfg.timeout_ms = kTimeoutMs;
  cfg.event_handler = &on_http_event;
  cfg.user_data = capture;
  cfg.buffer_size = 1024;
  cfg.buffer_size_tx = 1024;
  // Certificati delle autorità riconosciute, compilati nel firmware: nessun certificato da gestire.
  if (url.rfind("https://", 0) == 0) cfg.crt_bundle_attach = esp_crt_bundle_attach;
  return esp_http_client_init(&cfg);
}

void set_common_headers(esp_http_client_handle_t client, const std::string& token, const DeviceState& state) {
  esp_http_client_set_header(client, "Authorization", ("Bearer " + token).c_str());
  if (state.battery_pct >= 0) {
    esp_http_client_set_header(client, "X-Batteria", std::to_string(state.battery_pct).c_str());
  }
  if (!state.firmware.empty()) esp_http_client_set_header(client, "X-Firmware", state.firmware.c_str());
  esp_http_client_set_header(client, "X-In-Attesa", std::to_string(state.pending).c_str());
}

// Legge intestazioni e corpo della risposta (un piccolo JSON) e chiude.
void finish(esp_http_client_handle_t client, const Capture& capture, Response& response) {
  if (esp_http_client_fetch_headers(client) < 0) {
    response.error = "risposta non ricevuta";
    return;
  }
  response.status = esp_http_client_get_status_code(client);
  response.received_ms = uptime_ms();
  response.retry_after_s = capture.retry_after_s;
  char body[1024];
  const int n = esp_http_client_read_response(client, body, sizeof(body) - 1);
  if (n > 0) {
    if (json::Ptr obj = json::parse_object(std::string_view(body, size_t(n)))) {
      std::string server_time;
      json::get_string(obj.get(), "codice", response.code);
      if (json::get_string(obj.get(), "ora_server", server_time)) {
        parse_iso8601(server_time, response.server_time);
      }
      if (const cJSON* alerts = json::get_array(obj.get(), "avvisi")) {
        response.has_alerts = true;
        const cJSON* item = nullptr;
        cJSON_ArrayForEach(item, alerts) {
          if (cJSON_IsNumber(item)) response.alerts.push_back(int64_t(item->valuedouble));
        }
      }
    }
  }
}

}  // namespace

Response post_note(const std::string& url, const std::string& token, const NoteMeta& note,
                   const std::string& audio_path, const NoteTiming& timing, const DeviceState& state,
                   const std::atomic<bool>* abort) {
  Response response;
  const long size = fs::file_size(audio_path);
  std::FILE* file = size > 0 ? std::fopen(audio_path.c_str(), "rb") : nullptr;
  if (!file) {
    // Il file non c'è più o è vuoto: non è un problema di rete, il chiamante lo mette tra gli scarti.
    response.status = 400;
    response.error = "audio non leggibile";
    return response;
  }

  Capture capture;
  esp_http_client_handle_t client = make_client(url, HTTP_METHOD_POST, &capture);
  if (!client) {
    std::fclose(file);
    response.error = "client non creato";
    return response;
  }
  set_common_headers(client, token, state);
  esp_http_client_set_header(client, "Content-Type", "audio/wav");
  esp_http_client_set_header(client, "X-Nota-Id", note.id.c_str());
  if (timing.send_recorded_at) {
    esp_http_client_set_header(client, "X-Registrata-Il", iso8601_utc(timing.recorded_at).c_str());
  }
  if (timing.send_age) esp_http_client_set_header(client, "X-Eta-S", std::to_string(timing.age_s).c_str());
  char duration[16];
  std::snprintf(duration, sizeof(duration), "%u.%02u", unsigned(note.duration_ms / 1000),
                unsigned(note.duration_ms % 1000 / 10));
  esp_http_client_set_header(client, "X-Durata-S", duration);

  esp_err_t err = esp_http_client_open(client, int(size));
  if (err != ESP_OK) {
    response.error = esp_err_to_name(err);
  } else {
    std::vector<char> buf(kChunk);
    long sent = 0;
    while (sent < size) {
      if (abort && abort->load()) {
        response.error = "interrotto";
        break;
      }
      const size_t n = std::fread(buf.data(), 1, buf.size(), file);
      if (n == 0) {
        response.error = "lettura dell'audio interrotta";
        break;
      }
      if (esp_http_client_write(client, buf.data(), int(n)) != int(n)) {
        response.error = "invio interrotto";
        break;
      }
      sent += long(n);
    }
    if (sent == size) finish(client, capture, response);
  }
  std::fclose(file);
  esp_http_client_close(client);
  esp_http_client_cleanup(client);
  if (response.status == 0) ESP_LOGW(TAG, "nota %u non inviata: %s", unsigned(note.seq), response.error.c_str());
  return response;
}

Response get_status(const std::string& url, const std::string& token, const DeviceState& state) {
  Response response;
  Capture capture;
  esp_http_client_handle_t client = make_client(url, HTTP_METHOD_GET, &capture);
  if (!client) {
    response.error = "client non creato";
    return response;
  }
  set_common_headers(client, token, state);
  const esp_err_t err = esp_http_client_open(client, 0);
  if (err != ESP_OK) {
    response.error = esp_err_to_name(err);
  } else {
    finish(client, capture, response);
  }
  esp_http_client_close(client);
  esp_http_client_cleanup(client);
  if (response.status == 0) ESP_LOGW(TAG, "server non raggiunto: %s", response.error.c_str());
  return response;
}

}  // namespace qk::net
