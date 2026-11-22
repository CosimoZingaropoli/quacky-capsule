#include "qk/wav.h"

#include <cstring>

namespace qk {

namespace {
void put16(uint8_t* p, uint16_t v) {
  p[0] = uint8_t(v);
  p[1] = uint8_t(v >> 8);
}
void put32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v);
  p[1] = uint8_t(v >> 8);
  p[2] = uint8_t(v >> 16);
  p[3] = uint8_t(v >> 24);
}
uint16_t get16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t get32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
}  // namespace

void wav_write_header(uint8_t out[kWavHeaderSize], uint32_t sample_rate, uint16_t channels,
                      uint16_t bits, uint32_t data_bytes) {
  const uint16_t block_align = uint16_t(channels * (bits / 8));
  std::memcpy(out, "RIFF", 4);
  put32(out + 4, 36 + data_bytes);
  std::memcpy(out + 8, "WAVE", 4);
  std::memcpy(out + 12, "fmt ", 4);
  put32(out + 16, 16);  // dimensione del blocco fmt
  put16(out + 20, 1);   // PCM
  put16(out + 22, channels);
  put32(out + 24, sample_rate);
  put32(out + 28, sample_rate * block_align);
  put16(out + 32, block_align);
  put16(out + 34, bits);
  std::memcpy(out + 36, "data", 4);
  put32(out + 40, data_bytes);
}

bool wav_parse_header(const uint8_t* buf, size_t len, WavInfo& info) {
  if (len < kWavHeaderSize) return false;
  if (std::memcmp(buf, "RIFF", 4) != 0 || std::memcmp(buf + 8, "WAVE", 4) != 0) return false;
  if (std::memcmp(buf + 12, "fmt ", 4) != 0 || get32(buf + 16) != 16 || get16(buf + 20) != 1) return false;
  if (std::memcmp(buf + 36, "data", 4) != 0) return false;
  info.channels = get16(buf + 22);
  info.sample_rate = get32(buf + 24);
  info.bits = get16(buf + 34);
  info.data_offset = kWavHeaderSize;
  info.data_bytes = get32(buf + 40);
  return info.channels >= 1 && info.sample_rate > 0 && (info.bits == 8 || info.bits == 16);
}

uint32_t wav_duration_ms(uint32_t data_bytes, uint32_t sample_rate, uint16_t channels, uint16_t bits) {
  const uint32_t bytes_per_second = sample_rate * channels * (bits / 8);
  if (bytes_per_second == 0) return 0;
  return uint32_t(uint64_t(data_bytes) * 1000 / bytes_per_second);
}

}  // namespace qk
