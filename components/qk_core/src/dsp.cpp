#include "qk/dsp.h"

#include <cmath>

namespace qk {

namespace {
uint16_t isqrt64(uint64_t v) {
  uint64_t r = uint64_t(std::sqrt(double(v)));
  return r > 0xFFFF ? 0xFFFF : uint16_t(r);
}
}  // namespace

Level measure_level(const int16_t* samples, size_t count) {
  Level level;
  if (count == 0) return level;
  uint64_t sum = 0;
  int32_t peak = 0;
  for (size_t i = 0; i < count; ++i) {
    int32_t v = samples[i];
    int32_t a = v < 0 ? -v : v;
    if (a > peak) peak = a;
    sum += uint64_t(int64_t(v) * v);
  }
  level.peak = uint16_t(peak > 0xFFFF ? 0xFFFF : peak);
  level.rms = isqrt64(sum / count);
  return level;
}

AudioProcessor::AudioProcessor(uint32_t sample_rate, uint16_t gain_q4, uint16_t cutoff_hz)
    : gain_q4_(gain_q4) {
  // y[n] = x[n] - x[n-1] + R * y[n-1], con R = 1 - 2*pi*fc/fs.
  double r = 1.0 - 2.0 * 3.14159265358979 * double(cutoff_hz) / double(sample_rate);
  if (r < 0.5) r = 0.5;
  if (r > 0.9999) r = 0.9999;
  r_q15_ = int32_t(r * 32768.0 + 0.5);
}

void AudioProcessor::process(int16_t* samples, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    const int32_t x = samples[i];
    int32_t y = x - prev_in_ + int32_t((int64_t(r_q15_) * prev_out_) >> 15);
    prev_in_ = x;
    prev_out_ = y;
    int32_t out = int32_t((int64_t(y) * gain_q4_) >> 4);
    if (out > 32767) {
      out = 32767;
      ++clipped_;
    } else if (out < -32768) {
      out = -32768;
      ++clipped_;
    }
    samples[i] = int16_t(out);
    const int32_t a = out < 0 ? -out : out;
    if (a > peak_) peak_ = uint16_t(a > 0xFFFF ? 0xFFFF : a);
    sum_squares_ += uint64_t(int64_t(out) * out);
  }
  total_ += count;
}

uint16_t AudioProcessor::rms() const { return total_ ? isqrt64(sum_squares_ / total_) : 0; }

void AudioProcessor::reset_stats() {
  clipped_ = 0;
  peak_ = 0;
  sum_squares_ = 0;
  total_ = 0;
}

}  // namespace qk
