// Aggiornamento del firmware senza cavo.
//
// L'app (autorizzata) indica dove scaricare il file e la sua impronta SHA-256. Il firmware nuovo
// va nella partizione libera; si attiva solo se l'impronta coincide e l'immagine è valida. Al primo
// avvio deve arrivare a dichiararsi sano (vedi app.cpp), altrimenti al riavvio dopo torna il vecchio.
#include <cstring>
#include <memory>
#include <vector>

#include "app.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "psa/crypto.h"
#include "qk/json.h"
#include "qk/util.h"
#include "qk_board/board.h"
#include "wifi.h"

namespace qk::app {

namespace {
const char* TAG = "aggiornamento";

struct Request {
  std::string url;
  std::vector<uint8_t> sha256;
};

void report(const char* outcome, const char* code, int percent) {
  json::Ptr event = json::make_object();
  json::set(event.get(), "ev", "aggiornamento");
  if (outcome) json::set(event.get(), "esito", outcome);
  if (code) json::set(event.get(), "codice", code);
  if (percent >= 0) json::set(event.get(), "percento", percent);
  link_broadcast(json::dump(event.get()));
}

// Scarica e scrive il firmware. Restituisce null se riesce, altrimenti il codice dell'errore.
const char* download(const Request& request) {
  const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);
  if (!target) return "partizione_assente";

  esp_http_client_config_t cfg = {};
  cfg.url = request.url.c_str();
  cfg.method = HTTP_METHOD_GET;
  cfg.timeout_ms = 20000;
  cfg.buffer_size = 2048;
  cfg.max_redirection_count = 5;  // i file delle release spesso stanno dietro un reindirizzamento
  if (request.url.rfind("https://", 0) == 0) cfg.crt_bundle_attach = esp_crt_bundle_attach;
  esp_http_client_handle_t client = esp_http_client_init(&cfg);
  if (!client) return "errore_interno";

  const char* error = nullptr;
  esp_ota_handle_t ota = 0;
  bool ota_open = false;
  psa_hash_operation_t hash = PSA_HASH_OPERATION_INIT;

  int64_t total = 0;
  for (int hop = 0;; ++hop) {
    if (esp_http_client_open(client, 0) != ESP_OK) {
      error = "server_non_raggiunto";
      break;
    }
    total = esp_http_client_fetch_headers(client);
    const int status = esp_http_client_get_status_code(client);
    if (status >= 300 && status < 400 && hop < 5 && esp_http_client_set_redirection(client) == ESP_OK) {
      esp_http_client_close(client);
      continue;
    }
    if (status != 200) error = "file_non_trovato";
    break;
  }

  if (!error && total > int64_t(target->size)) error = "file_troppo_grande";
  if (!error && esp_ota_begin(target, OTA_SIZE_UNKNOWN, &ota) != ESP_OK) error = "scrittura_fallita";
  if (!error) {
    ota_open = true;
    if (psa_hash_setup(&hash, PSA_ALG_SHA_256) != PSA_SUCCESS) error = "errore_interno";
  }

  if (!error) {
    std::vector<char> buf(4096);
    int64_t done = 0;
    int last_percent = -1;
    for (;;) {
      const int n = esp_http_client_read(client, buf.data(), int(buf.size()));
      if (n < 0) {
        error = "scaricamento_interrotto";
        break;
      }
      if (n == 0) {
        if (!esp_http_client_is_complete_data_received(client)) error = "scaricamento_interrotto";
        break;
      }
      done += n;
      if (done > int64_t(target->size)) {
        error = "file_troppo_grande";
        break;
      }
      if (psa_hash_update(&hash, reinterpret_cast<const uint8_t*>(buf.data()), size_t(n)) != PSA_SUCCESS ||
          esp_ota_write(ota, buf.data(), size_t(n)) != ESP_OK) {
        error = "scrittura_fallita";
        break;
      }
      touch_activity();
      if (total > 0) {
        const int percent = int(done * 100 / total);
        if (percent / 5 != last_percent / 5) {
          last_percent = percent;
          report(nullptr, nullptr, percent);
        }
      }
    }
  }

  if (!error) {
    uint8_t digest[32];
    size_t len = 0;
    if (psa_hash_finish(&hash, digest, sizeof(digest), &len) != PSA_SUCCESS || len != sizeof(digest) ||
        !constant_time_equal(digest, request.sha256.data(), sizeof(digest))) {
      error = "impronta_diversa";  // non è il file che l'app voleva installare
    }
  } else {
    psa_hash_abort(&hash);
  }

  if (ota_open) {
    if (error) {
      esp_ota_abort(ota);
    } else if (esp_ota_end(ota) != ESP_OK) {
      error = "firmware_non_valido";
    } else if (esp_ota_set_boot_partition(target) != ESP_OK) {
      error = "attivazione_fallita";
    }
  }
  esp_http_client_close(client);
  esp_http_client_cleanup(client);
  return error;
}

void task(void* arg) {
  std::unique_ptr<Request> request(static_cast<Request*>(arg));
  Context& c = ctx();
  board::power::hold(true);  // se si stacca la USB a metà, la batteria porta a termine il lavoro
  c.signals.play(Signal::Updating);
  const char* error = nullptr;
  {
    std::unique_lock<std::timed_mutex> radio(c.radio, std::chrono::seconds(30));
    if (!radio.owns_lock()) {
      error = "occupata";
    } else {
      std::vector<WifiNetwork> networks;
      {
        std::lock_guard<std::recursive_mutex> lock(c.state);
        networks = c.config.networks();
      }
      const wifi::Result link = wifi::connect_best(networks);
      error = link.ok ? download(*request) : "rete_non_trovata";
      wifi::disconnect();
    }
  }
  c.signals.stop();
  if (error) {
    ESP_LOGE(TAG, "non riuscito: %s", error);
    report("errore", error, -1);
    c.signals.play(Signal::Error);
  } else {
    ESP_LOGI(TAG, "firmware nuovo pronto: riavvio");
    report("ok", nullptr, 100);
    c.restart_requested = true;
  }
  c.updating = false;
  vTaskDelete(nullptr);
}

}  // namespace

bool ota_start(const std::string& url, const std::string& sha256_hex, std::string& error_code) {
  Context& c = ctx();
  if (c.recording) {
    error_code = "occupata";
    return false;
  }
  auto request = std::make_unique<Request>();
  request->url = url;
  if (!hex_decode(sha256_hex, request->sha256) || request->sha256.size() != 32) {
    error_code = "impronta_non_valida";
    return false;
  }
  if (c.updating.exchange(true)) {
    error_code = "gia_in_corso";
    return false;
  }
  if (xTaskCreate(task, "aggiornamento", 10240, request.get(), 4, nullptr) != pdPASS) {
    c.updating = false;
    error_code = "errore_interno";
    return false;
  }
  request.release();
  return true;
}

}  // namespace qk::app
