// Intestazione WAV canonica da 44 byte (PCM lineare): la più compatibile con chi trascrive.
#pragma once

#include <cstddef>
#include <cstdint>

namespace qk {

constexpr size_t kWavHeaderSize = 44;

struct WavInfo {
  uint32_t sample_rate = 0;
  uint16_t channels = 0;
  uint16_t bits = 0;
  uint32_t data_offset = 0;
  uint32_t data_bytes = 0;
};

void wav_write_header(uint8_t out[kWavHeaderSize], uint32_t sample_rate, uint16_t channels,
                      uint16_t bits, uint32_t data_bytes);

// Legge un'intestazione scritta da wav_write_header (non un WAV qualsiasi).
bool wav_parse_header(const uint8_t* buf, size_t len, WavInfo& info);

// Durata in millisecondi di data_bytes byte di audio.
uint32_t wav_duration_ms(uint32_t data_bytes, uint32_t sample_rate, uint16_t channels, uint16_t bits);

}  // namespace qk
