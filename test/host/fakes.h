// Sostituti da prova: memoria in RAM, crittografia finta ma coerente, servizi registrati.
#pragma once

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "qk/config.h"
#include "qk/link/commands.h"
#include "qk/link/crypto.h"

namespace qk_test {

class MemoryStore : public qk::KeyValueStore {
 public:
  bool get(const char* key, std::string& value) override {
    auto it = data.find(key);
    if (it == data.end()) return false;
    value = it->second;
    return true;
  }
  bool set(const char* key, std::string_view value) override {
    data[key] = std::string(value);
    ++writes;
    return true;
  }
  bool erase(const char* key) override {
    data.erase(key);
    return true;
  }
  bool erase_all() override {
    data.clear();
    return true;
  }
  std::map<std::string, std::string> data;
  int writes = 0;
};

// NON è crittografia: rispetta solo le proprietà che servono a provare la logica della sessione
// (stesso segreto ai due capi, chiavi diverse danno testi diversi, una manomissione si vede).
// Gli algoritmi veri si provano con i vettori noti (test/vettori) sulla Capsule e nell'app.
class FakeCrypto : public qk::link::Crypto {
 public:
  explicit FakeCrypto(uint8_t seed) : state_(seed) {}

  bool random(uint8_t* out, size_t len) override {
    for (size_t i = 0; i < len; ++i) {
      state_ = uint8_t(state_ * 73 + 41);
      out[i] = state_;
    }
    return true;
  }

  bool ecdh_begin(uint8_t public_key[qk::link::kPublicKeySize]) override {
    random(private_, sizeof(private_));
    public_key[0] = 0x04;
    std::memcpy(public_key + 1, private_, 32);
    std::memset(public_key + 33, 0, 32);
    has_private_ = true;
    return true;
  }

  bool ecdh_finish(const uint8_t peer_public[qk::link::kPublicKeySize],
                   uint8_t shared[qk::link::kSharedSize]) override {
    if (!has_private_) return false;
    for (int i = 0; i < 32; ++i) shared[i] = uint8_t(private_[i] ^ peer_public[1 + i]);
    has_private_ = false;
    return true;
  }

  bool hkdf_sha256(const uint8_t* salt, size_t salt_len, const uint8_t* ikm, size_t ikm_len,
                   const uint8_t* info, size_t info_len, uint8_t* out, size_t out_len) override {
    uint32_t h = 2166136261u;
    auto mix = [&h](const uint8_t* p, size_t n) {
      for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 16777619u;
      h = (h ^ 0xFFu) * 16777619u;
    };
    mix(salt, salt_len);
    mix(ikm, ikm_len);
    mix(info, info_len);
    for (size_t i = 0; i < out_len; ++i) {
      h = (h ^ uint32_t(i)) * 16777619u;
      out[i] = uint8_t(h >> 13);
    }
    return true;
  }

  bool aead_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aad_len,
                 const uint8_t* plain, size_t len, uint8_t* out) override {
    for (size_t i = 0; i < len; ++i) out[i] = uint8_t(plain[i] ^ stream(key, nonce, i));
    tag(key, nonce, aad, aad_len, out, len, out + len);
    return true;
  }

  bool aead_open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aad_len,
                 const uint8_t* sealed, size_t len, uint8_t* out) override {
    if (len < qk::link::kTagSize) return false;
    const size_t n = len - qk::link::kTagSize;
    uint8_t expected[qk::link::kTagSize];
    tag(key, nonce, aad, aad_len, sealed, n, expected);
    if (std::memcmp(expected, sealed + n, qk::link::kTagSize) != 0) return false;
    for (size_t i = 0; i < n; ++i) out[i] = uint8_t(sealed[i] ^ stream(key, nonce, i));
    return true;
  }

 private:
  static uint8_t stream(const uint8_t* key, const uint8_t* nonce, size_t i) {
    return uint8_t(key[i % 32] * 31 + nonce[i % 12] * 17 + uint8_t(i) * 7 + 3);
  }
  static void tag(const uint8_t* key, const uint8_t* nonce, const uint8_t* aad, size_t aad_len,
                  const uint8_t* data, size_t len, uint8_t* out) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < 32; ++i) h = (h ^ key[i]) * 16777619u;
    for (int i = 0; i < 12; ++i) h = (h ^ nonce[i]) * 16777619u;
    for (size_t i = 0; i < aad_len; ++i) h = (h ^ aad[i]) * 16777619u;
    for (size_t i = 0; i < len; ++i) h = (h ^ data[i]) * 16777619u;
    for (size_t i = 0; i < qk::link::kTagSize; ++i) {
      h = (h ^ uint32_t(i)) * 16777619u;
      out[i] = uint8_t(h >> 11);
    }
  }

  uint8_t state_;
  uint8_t private_[32] = {};
  bool has_private_ = false;
};

class FakeServices : public qk::link::Services {
 public:
  qk::json::Ptr status() override {
    auto obj = qk::json::make_object();
    qk::json::set(obj.get(), "batteria_pct", 80);
    return obj;
  }
  qk::json::Ptr diagnose() override {
    auto obj = qk::json::make_object();
    qk::json::set(obj.get(), "microsd", true);
    return obj;
  }
  qk::json::Ptr wifi_scan(std::string& error_code) override {
    if (!scan_ok) {
      error_code = "occupata";
      return nullptr;
    }
    auto arr = qk::json::make_array();
    for (const char* ssid : {"Casa", "Vicini"}) {
      auto item = qk::json::make_object();
      qk::json::set(item.get(), "ssid", ssid);
      qk::json::set(item.get(), "rssi", -60);
      qk::json::set(item.get(), "sicura", true);
      qk::json::append(arr.get(), std::move(item));
    }
    return arr;
  }
  bool wifi_test(const qk::WifiNetwork& network, std::string& error_code) override {
    ++wifi_tests;
    if (network.password == wifi_password) return true;
    error_code = "password_errata";
    return false;
  }
  qk::json::Ptr backend_test() override { return qk::json::make_object(); }
  bool set_clock(int64_t unix_s) override {
    clock = unix_s;
    return true;
  }
  void request_sync() override { ++sync_requests; }
  qk::json::Ptr notes() override { return qk::json::make_array(); }
  void wipe_notes() override { ++wipes; }
  bool start_update(const std::string& url, const std::string&, std::string&) override {
    update_url = url;
    return true;
  }
  bool wait_confirmation(uint32_t) override {
    ++confirmations_asked;
    return button_pressed;
  }
  bool play_signal(std::string_view name) override { return name == "trova"; }
  void restart(bool power_off) override { power_off ? ++power_offs : ++restarts; }
  void config_changed(bool backend_changed) override {
    ++config_changes;
    if (backend_changed) ++backend_changes;
  }

  bool button_pressed = true;
  bool scan_ok = true;
  std::string wifi_password = "password-giusta";
  int wifi_tests = 0;
  int confirmations_asked = 0;
  int sync_requests = 0;
  int wipes = 0;
  int restarts = 0;
  int power_offs = 0;
  int config_changes = 0;
  int backend_changes = 0;
  int64_t clock = 0;
  std::string update_url;
};

}  // namespace qk_test
