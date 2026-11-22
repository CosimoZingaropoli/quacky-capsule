#include "qk/uuid.h"

#include <cstring>

namespace qk {

std::string uuid_v4(const uint8_t random[16]) {
  uint8_t b[16];
  std::memcpy(b, random, 16);
  b[6] = uint8_t((b[6] & 0x0F) | 0x40);  // versione 4
  b[8] = uint8_t((b[8] & 0x3F) | 0x80);  // variante RFC 4122
  static const char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(36);
  for (int i = 0; i < 16; ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) out.push_back('-');
    out.push_back(kHex[b[i] >> 4]);
    out.push_back(kHex[b[i] & 15]);
  }
  return out;
}

bool uuid_is_valid(std::string_view text) {
  if (text.size() != 36) return false;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != '-') return false;
    } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
      return false;
    }
  }
  return true;
}

}  // namespace qk
