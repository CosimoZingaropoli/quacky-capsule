#include "qk/json.h"

#include <cmath>
#include <cstdlib>

namespace qk::json {

namespace {
Ptr parse(std::string_view text) {
  return Ptr(cJSON_ParseWithLength(text.data(), text.size()));
}
}  // namespace

Ptr parse_object(std::string_view text) {
  Ptr node = parse(text);
  if (node && !cJSON_IsObject(node.get())) node.reset();
  return node;
}

Ptr parse_array(std::string_view text) {
  Ptr node = parse(text);
  if (node && !cJSON_IsArray(node.get())) node.reset();
  return node;
}

Ptr make_object() { return Ptr(cJSON_CreateObject()); }
Ptr make_array() { return Ptr(cJSON_CreateArray()); }

std::string dump(const cJSON* node) {
  if (!node) return "null";
  char* text = cJSON_PrintUnformatted(node);
  if (!text) return "null";
  std::string out(text);
  cJSON_free(text);
  return out;
}

bool get_string(const cJSON* obj, const char* key, std::string& out) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
  if (!cJSON_IsString(item) || !item->valuestring) return false;
  out = item->valuestring;
  return true;
}

bool get_int(const cJSON* obj, const char* key, int64_t& out) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
  if (!cJSON_IsNumber(item)) return false;
  const double v = item->valuedouble;
  if (!std::isfinite(v) || v < -9.0e15 || v > 9.0e15 || v != std::floor(v)) return false;
  out = int64_t(v);
  return true;
}

bool get_bool(const cJSON* obj, const char* key, bool& out) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
  if (!cJSON_IsBool(item)) return false;
  out = cJSON_IsTrue(item);
  return true;
}

bool has(const cJSON* obj, const char* key) {
  return cJSON_GetObjectItemCaseSensitive(obj, key) != nullptr;
}

const cJSON* get_object(const cJSON* obj, const char* key) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
  return cJSON_IsObject(item) ? item : nullptr;
}

const cJSON* get_array(const cJSON* obj, const char* key) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
  return cJSON_IsArray(item) ? item : nullptr;
}

void set(cJSON* obj, const char* key, std::string_view value) {
  const std::string copy(value);
  cJSON_AddStringToObject(obj, key, copy.c_str());
}
void set(cJSON* obj, const char* key, const char* value) { cJSON_AddStringToObject(obj, key, value); }
void set_number(cJSON* obj, const char* key, double value) { cJSON_AddNumberToObject(obj, key, value); }
void set(cJSON* obj, const char* key, bool value) { cJSON_AddBoolToObject(obj, key, value); }
void set_null(cJSON* obj, const char* key) { cJSON_AddNullToObject(obj, key); }
void set(cJSON* obj, const char* key, Ptr child) {
  if (child) cJSON_AddItemToObject(obj, key, child.release());
}
void append(cJSON* array, Ptr child) {
  if (child) cJSON_AddItemToArray(array, child.release());
}

}  // namespace qk::json
