// Dal microfono al file WAV sulla microSD.
//
// Due attività: una legge il microfono senza mai fermarsi e mette l'audio in un serbatoio di due
// secondi; l'altra (chi chiama pump) lo travasa nel file. Così una scrittura lenta della scheda non
// fa perdere audio, e il file viene messo al sicuro ogni due secondi.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "qk/dsp.h"

namespace qk {

struct RecordingStats {
  uint32_t duration_ms = 0;
  uint32_t data_bytes = 0;
  uint16_t peak = 0;        // picco, su 32768
  uint16_t rms = 0;         // livello medio
  uint32_t clipped = 0;     // campioni saturati: guadagno troppo alto
  uint32_t dropped = 0;     // campioni persi: microSD troppo lenta
};

class Recorder {
 public:
  // Accende il microfono e comincia a leggerlo (scartando), così all'inizio vero il filtro è già
  // assestato.
  bool warm_up(bool mic_left, uint16_t gain_q4);
  bool warm() const { return capture_task_ != nullptr; }

  // Apre il file e comincia a conservare l'audio.
  bool begin(const std::string& path);
  // Travasa l'audio arrivato nel file; aspetta al più wait_ms. Falso se la scrittura fallisce.
  bool pump(uint32_t wait_ms);
  uint32_t elapsed_ms() const;

  // Chiude il file con l'intestazione definitiva. trim_tail toglie gli ultimi 120 ms (il clic del
  // tasto che ferma la registrazione).
  bool end(bool trim_tail, RecordingStats& stats);
  // Chiude senza completare (nota annullata o errore): il file va poi eliminato da chi chiama.
  void abort();

  void cool_down();

  // Misura il livello per un momento, senza registrare (diagnosi).
  bool measure(uint32_t ms, Level& level);

 private:
  static void capture_entry(void* self);
  void capture_loop();
  bool write(const uint8_t* data, size_t len);

  TaskHandle_t capture_task_ = nullptr;
  SemaphoreHandle_t capture_done_ = nullptr;
  StreamBufferHandle_t stream_ = nullptr;
  std::atomic<bool> run_{false};
  std::atomic<bool> storing_{false};
  std::atomic<uint32_t> dropped_{0};
  AudioProcessor* processor_ = nullptr;

  std::FILE* file_ = nullptr;
  std::vector<uint8_t> held_;        // coda trattenuta: gli ultimi 120 ms non ancora scritti
  uint32_t data_bytes_ = 0;
  uint32_t unsynced_bytes_ = 0;

  // Per measure(): livello di ciò che passa mentre non si registra.
  std::atomic<uint32_t> probe_peak_{0};
  std::atomic<uint64_t> probe_sum_{0};
  std::atomic<uint32_t> probe_count_{0};
};

}  // namespace qk
