// Identificativo della nota: UUID versione 4, generato dalla Capsule quando la registra.
// Il server lo usa come id della nota: ripetere un invio non crea mai un doppione.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace qk {

// random: 16 byte casuali.
std::string uuid_v4(const uint8_t random[16]);
bool uuid_is_valid(std::string_view text);

}  // namespace qk
