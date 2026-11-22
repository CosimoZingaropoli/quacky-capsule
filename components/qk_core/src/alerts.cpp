#include "qk/alerts.h"

#include <algorithm>

#include "qk/json.h"

namespace qk {

namespace {
// Gli istanti plausibili: dal 2020 a fine secolo. Il resto viene da un errore.
constexpr int64_t kMinAlert = 1577836800;
constexpr int64_t kMaxAlert = 4102444800;
}  // namespace

void Alerts::replace(const std::vector<int64_t>& raw, int64_t now) {
  std::vector<int64_t> sorted;
  for (int64_t t : raw) {
    if (t >= kMinAlert && t <= kMaxAlert && t >= now - kAlertLateS) sorted.push_back(t);
  }
  std::sort(sorted.begin(), sorted.end());
  at.clear();
  for (int64_t t : sorted) {
    if (!at.empty() && t - at.back() < kAlertMergeS) continue;
    at.push_back(t);
    if (at.size() == kMaxAlerts) break;
  }
}

bool Alerts::take_due(int64_t now) {
  bool due = false;
  auto it = at.begin();
  while (it != at.end() && *it <= now + kAlertEarlyS) {
    if (*it >= now - kAlertLateS) due = true;  // in tempo: si suona
    it = at.erase(it);                          // in tempo o scaduto, non serve più
  }
  return due;
}

int64_t Alerts::next(int64_t now) const {
  for (int64_t t : at) {
    if (t >= now - kAlertLateS) return t;
  }
  return 0;
}

std::string Alerts::to_json() const {
  json::Ptr obj = json::make_object();
  json::Ptr list = json::make_array();
  for (int64_t t : at) cJSON_AddItemToArray(list.get(), cJSON_CreateNumber(double(t)));
  json::set(obj.get(), "avvisi", std::move(list));
  return json::dump(obj.get());
}

Alerts Alerts::from_json(std::string_view text) {
  Alerts a;
  json::Ptr obj = json::parse_object(text);
  if (!obj) return a;
  const cJSON* list = json::get_array(obj.get(), "avvisi");
  if (!list) return a;
  const cJSON* item = nullptr;
  cJSON_ArrayForEach(item, list) {
    if (cJSON_IsNumber(item) && a.at.size() < kMaxAlerts) a.at.push_back(int64_t(item->valuedouble));
  }
  std::sort(a.at.begin(), a.at.end());
  return a;
}

}  // namespace qk
