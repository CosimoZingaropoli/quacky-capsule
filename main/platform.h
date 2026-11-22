// Ciò che la logica portabile chiede alla piattaforma: memoria persistente (NVS), crittografia
// (mbedTLS, API PSA), orologio, identità della Capsule.
#pragma once

#include <cstdint>
#include <string>

#include "nvs.h"
#include "qk/config.h"
#include "qk/json.h"
#include "qk/link/crypto.h"

namespace qk {

class NvsStore : public KeyValueStore {
 public:
  bool open();
  bool get(const char* key, std::string& value) override;
  bool set(const char* key, std::string_view value) override;
  bool erase(const char* key) override;
  bool erase_all() override;

 private:
  nvs_handle_t handle_ = 0;
  bool ready_ = false;
};

class PsaCrypto : public link::Crypto {
 public:
  bool init();
  bool random(uint8_t* out, size_t len) override;
  bool ecdh_begin(uint8_t public_key[link::kPublicKeySize]) override;
  bool ecdh_finish(const uint8_t peer_public[link::kPublicKeySize], uint8_t shared[link::kSharedSize]) override;
  bool hkdf_sha256(const uint8_t* salt, size_t salt_len, const uint8_t* ikm, size_t ikm_len,
                   const uint8_t* info, size_t info_len, uint8_t* out, size_t out_len) override;
  bool aead_seal(const uint8_t key[link::kKeySize], const uint8_t nonce[link::kNonceSize], const uint8_t* aad,
                 size_t aad_len, const uint8_t* plain, size_t len, uint8_t* out) override;
  bool aead_open(const uint8_t key[link::kKeySize], const uint8_t nonce[link::kNonceSize], const uint8_t* aad,
                 size_t aad_len, const uint8_t* sealed, size_t len, uint8_t* out) override;

  // Confronta gli algoritmi con risultati noti (gli stessi vettori provati dal client dell'app):
  // se passano qui e là, le due parti si capiscono.
  json::Ptr self_test();

 private:
  uint32_t private_key_ = 0;  // identificativo PSA della chiave ECDH in corso (0 = nessuna)
};

// L'orologio della Capsule: secondi UTC dal 1970 quando è regolato, altrimenti un conteggio che
// riparte dal 2000. "epoca" cambia ogni volta che il conteggio si interrompe.
class DeviceClock {
 public:
  void init(Config& config);
  int64_t now() const;
  bool valid() const { return valid_; }
  uint32_t epoch() const { return epoch_; }
  // Regola l'orologio e restituisce di quanti secondi è stato spostato.
  int64_t set(int64_t unix_s);

 private:
  bool valid_ = false;
  uint32_t epoch_ = 1;
};

// Otto cifre esadecimali ricavate dall'indirizzo MAC: distingue una Capsule dall'altra.
std::string device_id();
std::string firmware_version();
constexpr const char* kModel = "capsule-v1.1";

uint32_t uptime_ms();

}  // namespace qk
