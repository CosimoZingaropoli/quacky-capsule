// Date e ore: la Capsule ragiona sempre in UTC, in secondi dal 1970 ("unix").
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace qk {

struct Civil {
  int year = 1970;
  int month = 1;   // 1..12
  int day = 1;     // 1..31
  int hour = 0;
  int minute = 0;
  int second = 0;
};

int64_t civil_to_unix(const Civil& c);
Civil unix_to_civil(int64_t unix_s);
int weekday_of(int64_t unix_s);  // 0 = domenica

bool civil_is_valid(const Civil& c);

// "2026-11-13T12:34:56Z"
std::string iso8601_utc(int64_t unix_s);
// Accetta "Z" o uno scostamento "+01:00", e i decimali dei secondi (ignorati).
bool parse_iso8601(std::string_view text, int64_t& unix_s);

// Gli orologi come il BM8563 tengono i numeri in BCD.
uint8_t to_bcd(int value);
int from_bcd(uint8_t bcd);
bool bcd_is_valid(uint8_t bcd);

// Prima di questa data l'orologio non è mai stato regolato: il firmware nasce nel 2026.
constexpr int64_t kMinPlausibleUnix = 1767225600;  // 2026-01-01T00:00:00Z

}  // namespace qk
