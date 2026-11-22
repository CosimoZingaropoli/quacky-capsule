// Messaggi lunghi su pacchetti Bluetooth corti.
//
// Ogni pacchetto comincia con un byte: bit 7 = primo pezzo, bit 6 = ultimo pezzo, bit 0-5 = numero
// progressivo (modulo 64) per accorgersi di un pacchetto perso. Un messaggio che sta in un solo
// pacchetto ha entrambi i bit.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace qk::link {

constexpr uint8_t kFrameStart = 0x80;
constexpr uint8_t kFrameEnd = 0x40;
constexpr uint8_t kFrameSeqMask = 0x3F;
constexpr size_t kMaxMessage = 8192;

// Divide un messaggio in pacchetti di al più max_packet byte (intestazione compresa).
// seq è il contatore del verso di trasmissione e viene fatto avanzare.
std::vector<std::vector<uint8_t>> split_message(const uint8_t* msg, size_t len, size_t max_packet,
                                                uint8_t& seq);

class Reassembler {
 public:
  enum class Result : uint8_t { Incomplete, Complete, Error };

  Result feed(const uint8_t* packet, size_t len);
  const std::vector<uint8_t>& message() const { return buffer_; }
  void reset();

 private:
  std::vector<uint8_t> buffer_;
  bool active_ = false;
  bool have_seq_ = false;
  uint8_t next_seq_ = 0;
};

}  // namespace qk::link
