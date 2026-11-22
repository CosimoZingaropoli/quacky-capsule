// Le primitive crittografiche che servono al collegamento con l'app. Sulla Capsule le fornisce
// mbedTLS (API PSA), nell'app WebCrypto: stessi algoritmi standard, niente di fatto in casa.
//   - scambio di chiavi ECDH sulla curva P-256
//   - derivazione HKDF-SHA256
//   - cifratura autenticata AES-256-GCM (nonce di 12 byte, etichetta di 16)
#pragma once

#include <cstddef>
#include <cstdint>

namespace qk::link {

constexpr size_t kPublicKeySize = 65;  // punto P-256 non compresso: 0x04 || X || Y
constexpr size_t kSharedSize = 32;
constexpr size_t kKeySize = 32;
constexpr size_t kNonceSize = 12;
constexpr size_t kTagSize = 16;

class Crypto {
 public:
  virtual ~Crypto() = default;

  virtual bool random(uint8_t* out, size_t len) = 0;

  // Genera una coppia di chiavi usa e getta e ne restituisce la parte pubblica.
  virtual bool ecdh_begin(uint8_t public_key[kPublicKeySize]) = 0;
  // Calcola il segreto condiviso con la chiave pubblica dell'altro e distrugge la chiave privata.
  virtual bool ecdh_finish(const uint8_t peer_public[kPublicKeySize], uint8_t shared[kSharedSize]) = 0;

  virtual bool hkdf_sha256(const uint8_t* salt, size_t salt_len, const uint8_t* ikm, size_t ikm_len,
                           const uint8_t* info, size_t info_len, uint8_t* out, size_t out_len) = 0;

  // out riceve testo cifrato ed etichetta: len + kTagSize byte.
  virtual bool aead_seal(const uint8_t key[kKeySize], const uint8_t nonce[kNonceSize], const uint8_t* aad,
                         size_t aad_len, const uint8_t* plain, size_t len, uint8_t* out) = 0;
  // sealed = testo cifrato + etichetta (len byte); out riceve len - kTagSize byte. Falso se manomesso.
  virtual bool aead_open(const uint8_t key[kKeySize], const uint8_t nonce[kNonceSize], const uint8_t* aad,
                         size_t aad_len, const uint8_t* sealed, size_t len, uint8_t* out) = 0;
};

}  // namespace qk::link
