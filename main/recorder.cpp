#include "recorder.h"

#include <cmath>
#include <cstring>

#include "esp_log.h"
#include "qk/fsutil.h"
#include "qk/wav.h"
#include "qk_board/board.h"

namespace qk {

namespace {
const char* TAG = "registratore";
constexpr uint32_t kRate = board::mic::kSampleRate;
constexpr size_t kBytesPerSecond = kRate * 2;
constexpr size_t kStreamBytes = 2 * kBytesPerSecond;      // serbatoio: due secondi
constexpr size_t kTailBytes = kBytesPerSecond * 120 / 1000;  // 120 ms
constexpr size_t kSyncEveryBytes = 2 * kBytesPerSecond;   // salvataggio sicuro ogni due secondi
constexpr size_t kCaptureSamples = 512;                   // 32 ms per lettura
}  // namespace

bool Recorder::warm_up(bool mic_left, uint16_t gain_q4) {
  if (capture_task_) return true;
  if (!board::mic::start(mic_left)) return false;
  if (!stream_) stream_ = xStreamBufferCreate(kStreamBytes, 1);
  if (!capture_done_) capture_done_ = xSemaphoreCreateBinary();
  if (!stream_ || !capture_done_) {
    ESP_LOGE(TAG, "memoria insufficiente per il serbatoio audio");
    board::mic::stop();
    return false;
  }
  delete processor_;
  processor_ = new AudioProcessor(kRate, gain_q4);
  storing_ = false;
  dropped_ = 0;
  run_ = true;
  // Priorità alta: leggere il microfono non deve aspettare nessuno.
  if (xTaskCreate(&Recorder::capture_entry, "microfono", 4096, this, 15, &capture_task_) != pdPASS) {
    capture_task_ = nullptr;
    run_ = false;
    board::mic::stop();
    return false;
  }
  return true;
}

void Recorder::capture_entry(void* self) {
  static_cast<Recorder*>(self)->capture_loop();
  vTaskDelete(nullptr);
}

void Recorder::capture_loop() {
  static int16_t samples[kCaptureSamples];
  while (run_) {
    const size_t n = board::mic::read(samples, kCaptureSamples, 100);
    if (n == 0) continue;
    processor_->process(samples, n);
    if (storing_) {
      const size_t bytes = n * sizeof(int16_t);
      const size_t sent = xStreamBufferSend(stream_, samples, bytes, 0);
      if (sent < bytes) dropped_ += uint32_t((bytes - sent) / sizeof(int16_t));
    } else {
      const Level level = measure_level(samples, n);
      if (level.peak > probe_peak_) probe_peak_ = level.peak;
      probe_sum_ += uint64_t(level.rms) * level.rms * n;
      probe_count_ += uint32_t(n);
    }
  }
  xSemaphoreGive(capture_done_);
}

bool Recorder::begin(const std::string& path) {
  if (!capture_task_ || file_) return false;
  file_ = std::fopen(path.c_str(), "wb");
  if (!file_) {
    ESP_LOGE(TAG, "file non creato: %s", path.c_str());
    return false;
  }
  std::setvbuf(file_, nullptr, _IOFBF, 8192);
  uint8_t header[kWavHeaderSize];
  wav_write_header(header, kRate, 1, 16, 0);  // provvisoria: la dimensione si scrive alla fine
  if (std::fwrite(header, 1, sizeof(header), file_) != sizeof(header)) {
    abort();
    return false;
  }
  held_.clear();
  held_.reserve(kTailBytes + 4096);
  data_bytes_ = 0;
  unsynced_bytes_ = 0;
  dropped_ = 0;
  xStreamBufferReset(stream_);
  processor_->reset_stats();
  storing_ = true;
  return true;
}

bool Recorder::write(const uint8_t* data, size_t len) {
  if (len == 0) return true;
  if (std::fwrite(data, 1, len, file_) != len) return false;
  data_bytes_ += uint32_t(len);
  unsynced_bytes_ += uint32_t(len);
  if (unsynced_bytes_ >= kSyncEveryBytes) {
    unsynced_bytes_ = 0;
    if (!fs::sync_file(file_)) return false;
  }
  return true;
}

bool Recorder::pump(uint32_t wait_ms) {
  if (!file_) return false;
  static uint8_t chunk[4096];
  TickType_t wait = pdMS_TO_TICKS(wait_ms);
  for (;;) {
    const size_t n = xStreamBufferReceive(stream_, chunk, sizeof(chunk), wait);
    if (n == 0) return true;
    wait = 0;  // dopo il primo pezzo si prende solo ciò che è già pronto
    // Gli ultimi 120 ms restano in sospeso: se la nota finisce con una pressione, non si scrivono.
    held_.insert(held_.end(), chunk, chunk + n);
    if (held_.size() > kTailBytes) {
      const size_t ready = held_.size() - kTailBytes;
      if (!write(held_.data(), ready)) return false;
      held_.erase(held_.begin(), held_.begin() + long(ready));
    }
  }
}

uint32_t Recorder::elapsed_ms() const {
  return uint32_t(uint64_t(data_bytes_ + held_.size()) * 1000 / kBytesPerSecond);
}

bool Recorder::end(bool trim_tail, RecordingStats& stats) {
  if (!file_) return false;
  storing_ = false;
  bool ok = pump(40);  // l'ultima lettura del microfono ancora in viaggio
  if (!trim_tail && ok) ok = write(held_.data(), held_.size());
  held_.clear();

  uint8_t header[kWavHeaderSize];
  wav_write_header(header, kRate, 1, 16, data_bytes_);
  ok = ok && std::fflush(file_) == 0 && std::fseek(file_, 0, SEEK_SET) == 0 &&
       std::fwrite(header, 1, sizeof(header), file_) == sizeof(header) && fs::sync_file(file_);
  ok = std::fclose(file_) == 0 && ok;
  file_ = nullptr;

  stats.data_bytes = data_bytes_;
  stats.duration_ms = wav_duration_ms(data_bytes_, kRate, 1, 16);
  stats.peak = processor_->peak();
  stats.rms = processor_->rms();
  stats.clipped = processor_->clipped();
  stats.dropped = dropped_;
  if (stats.dropped) ESP_LOGW(TAG, "%u campioni persi: microSD lenta", unsigned(stats.dropped));
  return ok;
}

void Recorder::abort() {
  storing_ = false;
  if (file_) {
    std::fclose(file_);
    file_ = nullptr;
  }
  held_.clear();
}

void Recorder::cool_down() {
  abort();
  if (capture_task_) {
    run_ = false;
    xSemaphoreTake(capture_done_, pdMS_TO_TICKS(500));
    capture_task_ = nullptr;
  }
  board::mic::stop();
}

bool Recorder::measure(uint32_t ms, Level& level) {
  if (!capture_task_ || storing_) return false;
  probe_peak_ = 0;
  probe_sum_ = 0;
  probe_count_ = 0;
  vTaskDelay(pdMS_TO_TICKS(ms));
  const uint32_t count = probe_count_;
  if (count == 0) return false;
  level.peak = uint16_t(probe_peak_.load() > 0xFFFF ? 0xFFFF : probe_peak_.load());
  level.rms = uint16_t(std::sqrt(double(probe_sum_.load() / count)));
  return true;
}

}  // namespace qk
