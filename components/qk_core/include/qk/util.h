// Piccoli strumenti comuni: base64, esadecimale, confronti.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace qk {

std::string base64_encode(const uint8_t* data, size_t len);
// Alfabeto standard; il riempimento "=" è facoltativo. Rifiuta qualsiasi altro carattere.
bool base64_decode(std::string_view in, std::vector<uint8_t>& out);

std::string hex_encode(const uint8_t* data, size_t len);
bool hex_decode(std::string_view in, std::vector<uint8_t>& out);

// Confronto in tempo costante, per chiavi e codici.
bool constant_time_equal(const uint8_t* a, const uint8_t* b, size_t len);

// Confronto senza distinguere maiuscole e minuscole (solo ASCII): i nomi su FAT tornano maiuscoli.
bool iequals(std::string_view a, std::string_view b);

template <typename T>
constexpr T clamp(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }

}  // namespace qk
