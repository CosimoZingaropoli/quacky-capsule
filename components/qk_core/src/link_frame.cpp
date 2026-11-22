#include "qk/link/frame.h"

namespace qk::link {

std::vector<std::vector<uint8_t>> split_message(const uint8_t* msg, size_t len, size_t max_packet,
                                                uint8_t& seq) {
  std::vector<std::vector<uint8_t>> packets;
  if (max_packet < 2) max_packet = 2;
  const size_t chunk = max_packet - 1;
  size_t offset = 0;
  do {
    const size_t n = len - offset < chunk ? len - offset : chunk;
    uint8_t header = uint8_t(seq & kFrameSeqMask);
    if (offset == 0) header |= kFrameStart;
    if (offset + n == len) header |= kFrameEnd;
    std::vector<uint8_t> packet;
    packet.reserve(n + 1);
    packet.push_back(header);
    packet.insert(packet.end(), msg + offset, msg + offset + n);
    packets.push_back(std::move(packet));
    seq = uint8_t((seq + 1) & kFrameSeqMask);
    offset += n;
  } while (offset < len);
  return packets;
}

void Reassembler::reset() {
  buffer_.clear();
  active_ = false;
  have_seq_ = false;
}

Reassembler::Result Reassembler::feed(const uint8_t* packet, size_t len) {
  if (len < 1) return Result::Error;
  const uint8_t header = packet[0];
  const uint8_t seq = header & kFrameSeqMask;
  const bool start = header & kFrameStart;
  const bool end = header & kFrameEnd;

  // Un numero fuori sequenza vuol dire che un pacchetto è andato perso: il messaggio in corso è
  // da buttare, ma un nuovo inizio riallinea la conversazione.
  const bool in_order = !have_seq_ || seq == next_seq_;
  have_seq_ = true;
  next_seq_ = uint8_t((seq + 1) & kFrameSeqMask);

  if (start) {
    buffer_.clear();
    active_ = true;
  } else if (!active_ || !in_order) {
    buffer_.clear();
    active_ = false;
    return Result::Error;
  }
  if (buffer_.size() + (len - 1) > kMaxMessage) {
    buffer_.clear();
    active_ = false;
    return Result::Error;
  }
  buffer_.insert(buffer_.end(), packet + 1, packet + len);
  if (!end) return Result::Incomplete;
  active_ = false;
  return Result::Complete;
}

}  // namespace qk::link
