// Batteria al litio da 250 mAh: dalla tensione a riposo alla percentuale.
#pragma once

#include <cstdint>

namespace qk {

// Percentuale stimata dalla tensione (mV). Sotto carico la tensione scende: va letta a radio spenta.
int battery_percent(int millivolts);

enum class BatteryLevel : uint8_t {
  Ok,
  Low,       // avvisa: è ora di ricaricare
  Critical,  // non si registra e non si usa il WiFi: si rischierebbe di rovinare un file
};

constexpr int kBatteryLowMv = 3600;       // circa 10%
constexpr int kBatteryCriticalMv = 3350;  // sotto, il regolatore non regge i picchi

BatteryLevel battery_level(int millivolts);

// Una lettura fuori da questi limiti vuol dire che la misura non è attendibile (o non c'è batteria).
constexpr int kBatteryMinPlausibleMv = 2500;
constexpr int kBatteryMaxPlausibleMv = 4500;
inline bool battery_reading_plausible(int mv) {
  return mv >= kBatteryMinPlausibleMv && mv <= kBatteryMaxPlausibleMv;
}

}  // namespace qk
