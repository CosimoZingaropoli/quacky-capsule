// Sessione cifrata tra l'app e la Capsule sul Bluetooth ("Quacky Link v1").
//
// 1. Saluto in chiaro: ognuno manda una chiave pubblica P-256 usa e getta e 16 byte casuali.
//      app     -> {"t":"ciao","v":1,"pk":"<base64>","n":"<base64>","chiave":"<id>"}   ("chiave" facoltativa)
//      Capsule -> {"t":"ciao","v":1,"pk":"...","n":"...","dispositivo":"...","fw":"...","modello":"...",
//                  "configurata":true,"chiave":true}
// 2. Chiavi: segreto = ECDH(pk app, pk Capsule); okm = HKDF-SHA256(sale = n app || n Capsule,
//    ikm = segreto || chiave di legame (32 byte, zeri se non c'è), info = "quacky-link-v1" || pk app
//    || pk Capsule), 64 byte: i primi 32 cifrano app -> Capsule, gli altri 32 Capsule -> app.
// 3. Da lì ogni messaggio è 0x01 || AES-256-GCM(json), con nonce = 4 byte a zero + contatore a 64
//    bit (big endian) che parte da 0 per ogni verso, e dato associato = il byte 0x01.
//
// Chi può dare ordini: una sessione nasce "non autorizzata". Lo diventa in due modi:
//   - la persona preme la papera quando l'app lo chiede (comando "autorizza"): la Capsule consegna
//     all'app una chiave di legame da conservare;
//   - l'app si presenta con una chiave di legame già ricevuta: entra nel calcolo delle chiavi,
//     quindi la sessione funziona solo se la conoscono entrambe.
// Lo scambio non autenticato protegge da chi ascolta; da chi si mette in mezzo durante il primo
// collegamento protegge solo il gesto fisico (come il "Just Works" del Bluetooth).
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "qk/config.h"
#include "qk/link/crypto.h"

namespace qk::link {

constexpr int kProtocolVersion = 1;
constexpr size_t kHelloNonceSize = 16;
constexpr uint8_t kSealedMarker = 0x01;
constexpr size_t kMaxLinkKeys = 4;

struct LinkKey {
  std::string id;                       // 8 cifre esadecimali
  std::array<uint8_t, kKeySize> key{};
  std::string label;                    // nome dato dall'app ("Telefono di ...")
};

// Le chiavi di legame consegnate alle app, nella memoria persistente.
class LinkKeys {
 public:
  explicit LinkKeys(KeyValueStore& store) : store_(store) {}
  void load();
  const LinkKey* find(std::string_view id) const;
  // Crea una chiave nuova; oltre kMaxLinkKeys elimina la più vecchia.
  bool create(Crypto& crypto, std::string_view label, LinkKey& out);
  void clear();
  size_t size() const { return keys_.size(); }

 private:
  void save();
  KeyValueStore& store_;
  std::vector<LinkKey> keys_;
};

struct DeviceInfo {
  std::string id;
  std::string firmware;
  std::string model;
  bool configured = false;
};

class Session {
 public:
  enum class Result : uint8_t {
    Reply,    // out = messaggio da rimandare così com'è (saluto, errore in chiaro)
    Command,  // out = comando JSON decifrato, da eseguire
    Close,    // out = errore in chiaro da mandare, poi chiudere il collegamento
  };

  Session(Crypto& crypto, LinkKeys& keys) : crypto_(crypto), keys_(keys) {}

  void reset();

  Result receive(const uint8_t* msg, size_t len, const DeviceInfo& info, std::vector<uint8_t>& out);

  // Cifra un messaggio verso l'app. Falso se la sessione non è stabilita.
  bool seal(std::string_view json, std::vector<uint8_t>& out);

  bool established() const { return established_; }
  bool authorized() const { return authorized_; }

  // Dopo la conferma fisica: autorizza la sessione e crea la chiave di legame da dare all'app.
  bool grant(std::string_view label, LinkKey& issued);

 private:
  Result fail(const char* code, std::vector<uint8_t>& out);
  Result hello(std::string_view text, const DeviceInfo& info, std::vector<uint8_t>& out);
  void nonce_for(uint64_t counter, uint8_t nonce[kNonceSize]) const;

  Crypto& crypto_;
  LinkKeys& keys_;
  bool established_ = false;
  bool authorized_ = false;
  bool linked_ = false;  // la sessione è nata con una chiave di legame: si conferma al primo messaggio
  std::array<uint8_t, kKeySize> key_rx_{};
  std::array<uint8_t, kKeySize> key_tx_{};
  uint64_t counter_rx_ = 0;
  uint64_t counter_tx_ = 0;
};

}  // namespace qk::link
