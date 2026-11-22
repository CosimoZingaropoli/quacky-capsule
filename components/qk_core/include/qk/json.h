// Involucro minimo attorno a cJSON: possesso automatico e letture con controllo del tipo.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>

#include "cJSON.h"

namespace qk::json {

struct Deleter {
  void operator()(cJSON* node) const { cJSON_Delete(node); }
};
using Ptr = std::unique_ptr<cJSON, Deleter>;

// Null se il testo non è JSON valido oppure non è un oggetto.
Ptr parse_object(std::string_view text);
Ptr parse_array(std::string_view text);
Ptr make_object();
Ptr make_array();

std::string dump(const cJSON* node);

bool get_string(const cJSON* obj, const char* key, std::string& out);
bool get_int(const cJSON* obj, const char* key, int64_t& out);
bool get_bool(const cJSON* obj, const char* key, bool& out);
bool has(const cJSON* obj, const char* key);
const cJSON* get_object(const cJSON* obj, const char* key);
const cJSON* get_array(const cJSON* obj, const char* key);

void set(cJSON* obj, const char* key, std::string_view value);
void set(cJSON* obj, const char* key, const char* value);
void set(cJSON* obj, const char* key, bool value);
void set_number(cJSON* obj, const char* key, double value);
// Qualsiasi numero intero o decimale (un solo modello evita ambiguità tra int, long e size_t).
template <typename T, typename = std::enable_if_t<std::is_arithmetic_v<T> && !std::is_same_v<T, bool>>>
void set(cJSON* obj, const char* key, T value) {
  set_number(obj, key, static_cast<double>(value));
}
void set_null(cJSON* obj, const char* key);
// Aggiunge un figlio già costruito (l'oggetto ne prende possesso).
void set(cJSON* obj, const char* key, Ptr child);
void append(cJSON* array, Ptr child);

}  // namespace qk::json
