#include "qk/battery.h"

namespace qk {

namespace {
struct Point {
  int mv;
  int pct;
};
// Curva tipica di una cella LiPo a riposo.
const Point kCurve[] = {
    {4200, 100}, {4110, 90}, {4020, 80}, {3950, 70}, {3870, 60}, {3840, 50},
    {3800, 40},  {3770, 30}, {3730, 20}, {3690, 10}, {3610, 5},  {3300, 0},
};
}  // namespace

int battery_percent(int mv) {
  if (mv >= kCurve[0].mv) return 100;
  const int n = int(sizeof(kCurve) / sizeof(kCurve[0]));
  for (int i = 1; i < n; ++i) {
    if (mv >= kCurve[i].mv) {
      const Point& hi = kCurve[i - 1];
      const Point& lo = kCurve[i];
      return lo.pct + (mv - lo.mv) * (hi.pct - lo.pct) / (hi.mv - lo.mv);
    }
  }
  return 0;
}

BatteryLevel battery_level(int mv) {
  if (!battery_reading_plausible(mv)) return BatteryLevel::Ok;  // misura non attendibile: non blocca
  if (mv < kBatteryCriticalMv) return BatteryLevel::Critical;
  if (mv < kBatteryLowMv) return BatteryLevel::Low;
  return BatteryLevel::Ok;
}

}  // namespace qk
