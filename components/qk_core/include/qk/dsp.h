// Trattamento dell'audio del microfono: toglie la componente continua e i rimbombi, amplifica
// senza distorcere oltre il fondo scala e misura il livello.
#pragma once

#include <cstddef>
#include <cstdint>

namespace qk {

struct Level {
  uint16_t rms = 0;
  uint16_t peak = 0;
};

Level measure_level(const int16_t* samples, size_t count);

class AudioProcessor {
 public:
  // gain_q4: guadagno in sedicesimi (16 = 1x, 128 = 8x). cutoff_hz: filtro passa-alto del primo ordine.
  AudioProcessor(uint32_t sample_rate, uint16_t gain_q4, uint16_t cutoff_hz = 80);

  void set_gain_q4(uint16_t gain_q4) { gain_q4_ = gain_q4; }

  // Elabora sul posto. Aggiorna le statistiche della registrazione.
  void process(int16_t* samples, size_t count);

  uint32_t clipped() const { return clipped_; }
  uint16_t peak() const { return peak_; }
  // Livello efficace medio di tutto ciò che è passato finora.
  uint16_t rms() const;
  uint64_t total_samples() const { return total_; }
  void reset_stats();

 private:
  int32_t r_q15_;       // coefficiente del filtro
  uint16_t gain_q4_;
  int32_t prev_in_ = 0;
  int32_t prev_out_ = 0;
  uint32_t clipped_ = 0;
  uint16_t peak_ = 0;
  uint64_t sum_squares_ = 0;
  uint64_t total_ = 0;
};

}  // namespace qk
