#include "qk/timeutil.h"

#include <cstdio>

namespace qk {

namespace {

// Algoritmi di Howard Hinnant per il calendario gregoriano prolettico.
int64_t days_from_civil(int y, int m, int d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = unsigned(y - era * 400);
  const unsigned doy = (153u * unsigned(m + (m > 2 ? -3 : 9)) + 2) / 5 + unsigned(d) - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + int64_t(doe) - 719468;
}

void civil_from_days(int64_t z, int& y, int& m, int& d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = unsigned(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t yy = int64_t(yoe) + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  d = int(doy - (153 * mp + 2) / 5 + 1);
  m = int(mp < 10 ? mp + 3 : mp - 9);
  y = int(yy + (m <= 2));
}

bool is_leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

int days_in_month(int y, int m) {
  static const int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  return m == 2 && is_leap(y) ? 29 : kDays[m - 1];
}

bool read_digits(std::string_view s, size_t pos, size_t count, int& out) {
  if (pos + count > s.size()) return false;
  int v = 0;
  for (size_t i = 0; i < count; ++i) {
    char c = s[pos + i];
    if (c < '0' || c > '9') return false;
    v = v * 10 + (c - '0');
  }
  out = v;
  return true;
}

}  // namespace

bool civil_is_valid(const Civil& c) {
  if (c.year < 1970 || c.year > 2199) return false;
  if (c.month < 1 || c.month > 12) return false;
  if (c.day < 1 || c.day > days_in_month(c.year, c.month)) return false;
  if (c.hour < 0 || c.hour > 23) return false;
  if (c.minute < 0 || c.minute > 59) return false;
  if (c.second < 0 || c.second > 59) return false;
  return true;
}

int64_t civil_to_unix(const Civil& c) {
  return days_from_civil(c.year, c.month, c.day) * 86400 + c.hour * 3600 + c.minute * 60 + c.second;
}

Civil unix_to_civil(int64_t unix_s) {
  int64_t days = unix_s / 86400;
  int64_t rem = unix_s % 86400;
  if (rem < 0) {
    rem += 86400;
    days -= 1;
  }
  Civil c;
  civil_from_days(days, c.year, c.month, c.day);
  c.hour = int(rem / 3600);
  c.minute = int((rem % 3600) / 60);
  c.second = int(rem % 60);
  return c;
}

int weekday_of(int64_t unix_s) {
  int64_t days = unix_s / 86400;
  if (unix_s % 86400 < 0) days -= 1;
  int64_t wd = (days + 4) % 7;  // il 1970-01-01 era un giovedì
  return int(wd < 0 ? wd + 7 : wd);
}

std::string iso8601_utc(int64_t unix_s) {
  const Civil c = unix_to_civil(unix_s);
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ", c.year, c.month, c.day, c.hour,
                c.minute, c.second);
  return buf;
}

bool parse_iso8601(std::string_view s, int64_t& unix_s) {
  Civil c;
  if (s.size() < 20) return false;
  if (!read_digits(s, 0, 4, c.year) || s[4] != '-' || !read_digits(s, 5, 2, c.month) ||
      s[7] != '-' || !read_digits(s, 8, 2, c.day) || (s[10] != 'T' && s[10] != 't' && s[10] != ' ') ||
      !read_digits(s, 11, 2, c.hour) || s[13] != ':' || !read_digits(s, 14, 2, c.minute) ||
      s[16] != ':' || !read_digits(s, 17, 2, c.second)) {
    return false;
  }
  if (c.second == 60) c.second = 59;  // secondo intercalare
  if (!civil_is_valid(c)) return false;
  size_t pos = 19;
  if (pos < s.size() && (s[pos] == '.' || s[pos] == ',')) {
    ++pos;
    while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
  }
  if (pos >= s.size()) return false;
  int offset_s = 0;
  if (s[pos] == 'Z' || s[pos] == 'z') {
    if (pos + 1 != s.size()) return false;
  } else if (s[pos] == '+' || s[pos] == '-') {
    int hh = 0, mm = 0;
    if (!read_digits(s, pos + 1, 2, hh)) return false;
    size_t next = pos + 3;
    if (next < s.size() && s[next] == ':') ++next;
    if (next < s.size()) {
      if (!read_digits(s, next, 2, mm) || next + 2 != s.size()) return false;
    }
    if (hh > 14 || mm > 59) return false;
    offset_s = (hh * 3600 + mm * 60) * (s[pos] == '+' ? 1 : -1);
  } else {
    return false;
  }
  unix_s = civil_to_unix(c) - offset_s;
  return true;
}

uint8_t to_bcd(int value) { return uint8_t(((value / 10) << 4) | (value % 10)); }
int from_bcd(uint8_t bcd) { return (bcd >> 4) * 10 + (bcd & 0x0F); }
bool bcd_is_valid(uint8_t bcd) { return (bcd >> 4) <= 9 && (bcd & 0x0F) <= 9; }

}  // namespace qk
