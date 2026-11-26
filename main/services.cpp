// Quello che i comandi dell'app (qk/link/commands.h) chiedono al firmware vero.
#include <cstdio>

#include "app.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "net.h"
#include "qk/battery.h"
#include "qk/fsutil.h"
#include "qk/timeutil.h"
#include "qk_board/board.h"
#include "wifi.h"

namespace qk::app {

namespace {

const char* reset_reason_text() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "accensione";
    case ESP_RST_SW: return "riavvio";
    case ESP_RST_PANIC: return "errore_del_firmware";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "blocco";
    case ESP_RST_BROWNOUT: return "calo_di_tensione";
    case ESP_RST_USB: return "usb";
    default: return "altro";
  }
}

class RealServices : public link::Services {
 public:
  json::Ptr status() override {
    Context& c = ctx();
    std::lock_guard<std::recursive_mutex> lock(c.state);
    json::Ptr s = json::make_object();
    json::set(s.get(), "dispositivo", device_id());
    json::set(s.get(), "fw", firmware_version());
    json::set(s.get(), "attiva_da_s", uptime_ms() / 1000);

    const int mv = c.battery_mv;
    if (battery_reading_plausible(mv)) {
      json::set(s.get(), "batteria_mv", mv);
      json::set(s.get(), "batteria_pct", battery_percent(mv));
    } else {
      json::set_null(s.get(), "batteria_pct");
    }
    json::set(s.get(), "alimentazione", c.docked ? "usb" : "batteria");

    const bool sd = !c.recording && ensure_storage();
    const bool mounted = sd || board::storage::mounted();
    json::set(s.get(), "microsd", mounted && !board::storage::internal());
    if (mounted) json::set(s.get(), "memoria", board::storage::internal() ? "interna" : "microsd");
    if (sd) {
      uint64_t total = 0, free_bytes = 0;
      if (board::storage::info(total, free_bytes)) {
        json::set(s.get(), "spazio_totale_mb", total / (1024 * 1024));
        json::set(s.get(), "spazio_libero_mb", free_bytes / (1024 * 1024));
      }
      json::set(s.get(), "note_in_attesa", c.notes.pending_count());
      json::set(s.get(), "note_scartate", c.notes.quarantined_count());
    }

    json::set(s.get(), "ora", iso8601_utc(c.clock.now()));
    json::set(s.get(), "ora_valida", c.clock.valid());
    json::set(s.get(), "configurata", c.config.configured());
    json::set(s.get(), "collegata", c.config.paired());
    json::set(s.get(), "reti", c.config.networks().size());
    json::set(s.get(), "registrazione", c.recording.load());
    json::set(s.get(), "invio_in_corso", c.syncing.load());

    json::Ptr sync = json::make_object();
    if (c.sync.last_contact) {
      json::set(sync.get(), "ultimo_contatto", iso8601_utc(c.sync.last_contact));
    } else {
      json::set_null(sync.get(), "ultimo_contatto");
    }
    json::set(sync.get(), "ricollega", c.sync.auth_lost);
    json::set(sync.get(), "tentativi_falliti", c.sync.failures);
    if (!c.sync.last_error.empty()) json::set(sync.get(), "errore", c.sync.last_error);
    if (c.sync.pause_until > c.clock.now()) json::set(sync.get(), "pausa_fino", iso8601_utc(c.sync.pause_until));
    json::set(s.get(), "invio", std::move(sync));

    if (c.has_last_recording) {
      json::Ptr rec = json::make_object();
      json::set(rec.get(), "durata_ms", c.last_recording.duration_ms);
      json::set(rec.get(), "picco", c.last_recording.peak);
      json::set(rec.get(), "livello", c.last_recording.rms);
      json::set(rec.get(), "saturati", c.last_recording.clipped);
      json::set(rec.get(), "persi", c.last_recording.dropped);
      json::set(s.get(), "ultima_registrazione", std::move(rec));
    }
    return s;
  }

  json::Ptr diagnose() override {
    Context& c = ctx();
    json::Ptr d = json::make_object();
    json::set(d.get(), "fw", firmware_version());
    json::set(d.get(), "dispositivo", device_id());
    json::set(d.get(), "ultimo_avvio", reset_reason_text());
    json::set(d.get(), "memoria_libera", heap_caps_get_free_size(MALLOC_CAP_DEFAULT));
    json::set(d.get(), "memoria_minima", heap_caps_get_minimum_free_size(MALLOC_CAP_DEFAULT));
    if (const esp_partition_t* running = esp_ota_get_running_partition()) {
      json::set(d.get(), "partizione", running->label);
    }

    // Tasto: stato in questo momento (premere la papera mentre si lancia la diagnosi lo conferma).
    json::set(d.get(), "tasto_premuto", c.button.pressed());

    // Batteria.
    const int mv = board::battery::read_mv();
    c.battery_mv = mv;
    json::set(d.get(), "batteria_mv", mv);
    json::set(d.get(), "batteria_ok", battery_reading_plausible(mv));

    // Orologio.
    json::Ptr clock = json::make_object();
    int64_t rtc_time = 0;
    bool lost = true;
    const bool rtc_ok = board::rtc::available() && board::rtc::get(rtc_time, lost);
    json::set(clock.get(), "risponde", rtc_ok);
    json::set(clock.get(), "regolato", c.clock.valid());
    json::set(clock.get(), "ora", iso8601_utc(c.clock.now()));
    json::set(d.get(), "orologio", std::move(clock));

    if (c.recording) {
      json::set(d.get(), "nota", "registrazione in corso: microSD e microfono non provati");
      return d;
    }

    // microSD: montaggio, spazio, prova di scrittura e rilettura.
    json::Ptr sd = json::make_object();
    bool sd_ok;
    {
      std::lock_guard<std::recursive_mutex> lock(c.state);
      sd_ok = ensure_storage();
    }
    json::set(sd.get(), "montata", sd_ok && !board::storage::internal());
    if (sd_ok) json::set(sd.get(), "memoria", board::storage::internal() ? "interna" : "microsd");
    if (sd_ok) {
      uint64_t total = 0, free_bytes = 0;
      if (board::storage::info(total, free_bytes)) {
        json::set(sd.get(), "totale_mb", total / (1024 * 1024));
        json::set(sd.get(), "libero_mb", free_bytes / (1024 * 1024));
      }
      const std::string probe = std::string(board::storage::kMountPoint) + "/QUACKY/PROVA.TMP";
      std::string back;
      const bool write_ok = fs::write_text(probe, "quack") && fs::read_text(probe, back) && back == "quack";
      fs::remove_file(probe);
      json::set(sd.get(), "scrittura", write_ok);
      std::lock_guard<std::recursive_mutex> lock(c.state);
      json::set(sd.get(), "note_in_attesa", c.notes.pending_count());
      json::set(sd.get(), "note_scartate", c.notes.quarantined_count());
    }
    json::set(d.get(), "microsd", std::move(sd));

    // Microfono: un secondo di ascolto. In silenzio il livello è basso ma non zero; parlando sale.
    json::Ptr mic = json::make_object();
    const bool was_warm = c.recorder.warm();
    const Settings settings = c.config.settings();
    bool mic_ok = was_warm || c.recorder.warm_up(settings.mic_left != 0, uint16_t(settings.gain_q4));
    Level level;
    if (mic_ok) {
      vTaskDelay(pdMS_TO_TICKS(300));  // assestamento del filtro
      mic_ok = c.recorder.measure(1000, level);
    }
    json::set(mic.get(), "risponde", mic_ok);
    if (mic_ok) {
      json::set(mic.get(), "livello", level.rms);
      json::set(mic.get(), "picco", level.peak);
      json::set(mic.get(), "sembra_muto", level.peak < 8);
    }
    if (!was_warm && !c.recording) c.recorder.cool_down();
    json::set(d.get(), "microfono", std::move(mic));

    json::set(d.get(), "crittografia", c.crypto.self_test());
    return d;
  }

  json::Ptr wifi_scan(std::string& error_code) override {
    Context& c = ctx();
    std::unique_lock<std::timed_mutex> radio(c.radio, std::chrono::seconds(8));
    if (!radio.owns_lock()) {
      error_code = "occupata";
      return nullptr;
    }
    json::Ptr found = wifi::scan(error_code);
    wifi::disconnect();
    return found;
  }

  bool wifi_test(const WifiNetwork& network, std::string& error_code) override {
    Context& c = ctx();
    std::unique_lock<std::timed_mutex> radio(c.radio, std::chrono::seconds(8));
    if (!radio.owns_lock()) {
      error_code = "occupata";
      return false;
    }
    const wifi::Result result = wifi::connect(network);
    wifi::disconnect();
    error_code = result.error;
    return result.ok;
  }

  json::Ptr backend_test() override {
    Context& c = ctx();
    json::Ptr out = json::make_object();
    std::string url, token;
    std::vector<WifiNetwork> networks;
    {
      std::lock_guard<std::recursive_mutex> lock(c.state);
      url = c.config.api_url();
      token = c.config.token();
      networks = c.config.networks();
    }
    std::unique_lock<std::timed_mutex> radio(c.radio, std::chrono::seconds(8));
    json::Ptr wifi_json = json::make_object();
    json::Ptr server_json = json::make_object();
    if (!radio.owns_lock()) {
      json::set(wifi_json.get(), "ok", false);
      json::set(wifi_json.get(), "codice", "occupata");
    } else {
      const wifi::Result link = wifi::connect_best(networks);
      json::set(wifi_json.get(), "ok", link.ok);
      if (link.ok) {
        json::set(wifi_json.get(), "ssid", link.ssid);
        json::set(wifi_json.get(), "rssi", link.rssi);
        if (token.empty()) {
          json::set(server_json.get(), "ok", false);
          json::set(server_json.get(), "codice", "non_collegata");
        } else {
          net::DeviceState state;
          state.battery_pct = battery_percent_now();
          state.firmware = firmware_version();
          {
            std::lock_guard<std::recursive_mutex> lock(c.state);
            if (ensure_storage()) state.pending = c.notes.pending_count();
          }
          const net::Response res = net::get_status(url, token, state);
          json::set(server_json.get(), "ok", res.status == 200);
          json::set(server_json.get(), "stato", res.status);
          if (!res.code.empty()) json::set(server_json.get(), "codice", res.code);
          if (res.status == 0) json::set(server_json.get(), "errore", res.error);
          if (res.status == 401) json::set(server_json.get(), "codice", "token_non_valido");
          if (res.server_time) {
            json::set(server_json.get(), "ora_server", iso8601_utc(res.server_time));
            apply_server_time(res.server_time, res.received_ms);
          }
          if (res.status == 200) {
            std::lock_guard<std::recursive_mutex> lock(c.state);
            c.sync.last_contact = c.clock.now();
            c.sync.auth_lost = false;
            c.sync.failures = 0;
            c.sync.not_before = 0;
            save_sync_state();
          }
        }
      } else {
        json::set(wifi_json.get(), "codice", link.error);
      }
      wifi::disconnect();
    }
    json::set(out.get(), "wifi", std::move(wifi_json));
    json::set(out.get(), "server", std::move(server_json));
    return out;
  }

  bool set_clock(int64_t unix_s) override {
    apply_server_time(unix_s, uptime_ms());
    return true;
  }

  void request_sync() override { ctx().sync_requested = true; }

  json::Ptr notes() override {
    Context& c = ctx();
    std::lock_guard<std::recursive_mutex> lock(c.state);
    json::Ptr arr = json::make_array();
    if (!c.recording && ensure_storage()) {
      for (const NoteMeta& n : c.notes.pending()) {
        json::Ptr item = json::make_object();
        json::set(item.get(), "id", n.id);
        json::set(item.get(), "numero", n.seq);
        if (n.clock_valid) {
          json::set(item.get(), "registrata_il", iso8601_utc(n.recorded_at));
        } else {
          json::set_null(item.get(), "registrata_il");
        }
        json::set(item.get(), "durata_ms", n.duration_ms);
        json::set(item.get(), "byte", n.bytes);
        json::set(item.get(), "tentativi", int(n.attempts));
        if (!n.last_error.empty()) json::set(item.get(), "errore", n.last_error);
        if (n.recovered) json::set(item.get(), "recuperata", true);
        json::append(arr.get(), std::move(item));
      }
    }
    return arr;
  }

  void wipe_notes() override {
    Context& c = ctx();
    std::lock_guard<std::recursive_mutex> lock(c.state);
    if (!c.recording && ensure_storage()) c.notes.wipe();
  }

  bool start_update(const std::string& url, const std::string& sha256, std::string& error_code) override {
    Context& c = ctx();
    // Un aggiornamento interrotto dalla batteria scarica lascia il firmware vecchio, ma è meglio
    // non provarci: alimentazione esterna oppure batteria almeno a un terzo.
    const int mv = c.battery_mv;
    if (!c.docked && battery_reading_plausible(mv) && battery_percent(mv) < 30) {
      error_code = "batteria_scarica";
      return false;
    }
    return ota_start(url, sha256, error_code);
  }

  bool wait_confirmation(uint32_t timeout_s) override {
    Context& c = ctx();
    if (c.recording) return false;
    c.confirming = true;
    const uint32_t presses = c.button.press_count();
    const uint32_t start = uptime_ms();
    c.signals.play(Signal::ConfirmRequest);
    bool confirmed = false;
    while (uptime_ms() - start < timeout_s * 1000) {
      if (c.button.press_count() != presses) {
        confirmed = true;
        break;
      }
      vTaskDelay(pdMS_TO_TICKS(20));
    }
    c.signals.play(confirmed ? Signal::ConfirmDone : Signal::None);
    if (confirmed) c.button.wait_release(3000);
    c.confirming = false;
    touch_activity();
    return confirmed;
  }

  bool play_signal(std::string_view name) override {
    const Signal signal = signal_from_name(name);
    if (signal == Signal::None) return false;
    Context& c = ctx();
    c.signals.play(signal);
    // I segnali che si ripetono (registrazione, invio...) qui sono solo una prova: si fermano da soli.
    if (signal_pattern(signal).loop_from >= 0) {
      vTaskDelay(pdMS_TO_TICKS(3000));
      c.signals.stop();
    }
    return true;
  }

  void restart(bool power_off) override {
    Context& c = ctx();
    (power_off ? c.power_off_requested : c.restart_requested) = true;
  }

  void config_changed(bool backend_changed) override {
    Context& c = ctx();
    std::lock_guard<std::recursive_mutex> lock(c.state);
    const Settings& settings = c.config.settings();
    c.signals.set_levels(uint8_t(settings.led), uint8_t(settings.volume));
    if (backend_changed) {
      // Collegamento nuovo: si dimenticano attese ed errori del precedente e si prova subito.
      c.sync = SyncState{};
      save_sync_state();
    }
    if (c.config.configured()) c.sync_requested = true;
  }
};

}  // namespace

link::Services& services() {
  static RealServices instance;
  return instance;
}

}  // namespace qk::app
