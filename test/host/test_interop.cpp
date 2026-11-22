// Firmware e app fanno gli stessi calcoli?
//
// test/vettori/sessione.json è una conversazione vera tra il client JavaScript (WebCrypto) e un
// modello della Capsule, con ogni operazione crittografica registrata. Qui la stessa conversazione
// passa dal codice del firmware (Session, LinkKeys) con una crittografia "a memoria": per ogni
// operazione restituisce il risultato registrato, ma solo se gli ingressi sono identici byte per
// byte. Se il firmware componesse diversamente sale, chiavi, contatori o dati associati, la prova
// fallirebbe. Che gli algoritmi siano gli stessi lo verificano a parte i vettori noti (diagnosi
// sulla Capsule, client.test.js nell'app).
#include <cstring>
#include <string>
#include <vector>

#include "fakes.h"
#include "qk/fsutil.h"
#include "qk/json.h"
#include "qk/link/session.h"
#include "qk/util.h"
#include "qk_test.h"

#ifndef QK_VETTORI_DIR
#define QK_VETTORI_DIR "../../vettori"
#endif

using namespace qk;
using namespace qk::link;

namespace {

std::vector<uint8_t> hex_field(const cJSON* obj, const char* key) {
  std::string text;
  std::vector<uint8_t> out;
  if (json::get_string(obj, key, text)) hex_decode(text, out);
  return out;
}

bool same(const std::vector<uint8_t>& recorded, const uint8_t* data, size_t len) {
  return recorded.size() == len && (len == 0 || std::memcmp(recorded.data(), data, len) == 0);
}

class ReplayCrypto : public Crypto {
 public:
  explicit ReplayCrypto(const cJSON* crypto)
      : random_(json::get_array(crypto, "casuali")),
        ecdh_(json::get_array(crypto, "ecdh")),
        hkdf_(json::get_array(crypto, "hkdf")),
        aead_(json::get_array(crypto, "aead")) {}

  bool random(uint8_t* out, size_t len) override {
    const cJSON* item = cJSON_GetArrayItem(random_, next_random_++);
    std::vector<uint8_t> bytes;
    if (!cJSON_IsString(item) || !hex_decode(item->valuestring, bytes) || bytes.size() != len) {
      ++mismatches;
      return false;
    }
    std::memcpy(out, bytes.data(), len);
    return true;
  }

  bool ecdh_begin(uint8_t public_key[kPublicKeySize]) override {
    current_ = cJSON_GetArrayItem(ecdh_, next_ecdh_++);
    const std::vector<uint8_t> pub = current_ ? hex_field(current_, "pub") : std::vector<uint8_t>();
    if (pub.size() != kPublicKeySize) {
      ++mismatches;
      return false;
    }
    std::memcpy(public_key, pub.data(), kPublicKeySize);
    return true;
  }

  bool ecdh_finish(const uint8_t peer_public[kPublicKeySize], uint8_t shared[kSharedSize]) override {
    const std::vector<uint8_t> secret = current_ ? hex_field(current_, "segreto") : std::vector<uint8_t>();
    if (!current_ || !same(hex_field(current_, "peer"), peer_public, kPublicKeySize) || secret.size() != kSharedSize) {
      ++mismatches;
      return false;
    }
    std::memcpy(shared, secret.data(), kSharedSize);
    return true;
  }

  bool hkdf_sha256(const uint8_t* salt, size_t salt_len, const uint8_t* ikm, size_t ikm_len, const uint8_t* info,
                   size_t info_len, uint8_t* out, size_t out_len) override {
    const cJSON* item = nullptr;
    cJSON_ArrayForEach(item, hkdf_) {
      const std::vector<uint8_t> okm = hex_field(item, "okm");
      if (same(hex_field(item, "salt"), salt, salt_len) && same(hex_field(item, "ikm"), ikm, ikm_len) &&
          same(hex_field(item, "info"), info, info_len) && okm.size() == out_len) {
        std::memcpy(out, okm.data(), out_len);
        return true;
      }
    }
    ++mismatches;
    return false;
  }

  bool aead_seal(const uint8_t key[kKeySize], const uint8_t nonce[kNonceSize], const uint8_t* aad, size_t aad_len,
                 const uint8_t* plain, size_t len, uint8_t* out) override {
    return lookup("sigilla", key, nonce, aad, aad_len, plain, len, out, len + kTagSize, true);
  }

  bool aead_open(const uint8_t key[kKeySize], const uint8_t nonce[kNonceSize], const uint8_t* aad, size_t aad_len,
                 const uint8_t* sealed, size_t len, uint8_t* out) override {
    // Un messaggio non registrato è un messaggio che WebCrypto ha rifiutato: non autentico.
    return lookup("apri", key, nonce, aad, aad_len, sealed, len, out, len - kTagSize, false);
  }

  int mismatches = 0;

 private:
  bool lookup(const char* op, const uint8_t* key, const uint8_t* nonce, const uint8_t* aad, size_t aad_len,
              const uint8_t* input, size_t len, uint8_t* out, size_t out_len, bool must_exist) {
    const cJSON* item = nullptr;
    cJSON_ArrayForEach(item, aead_) {
      std::string recorded_op;
      json::get_string(item, "op", recorded_op);
      const std::vector<uint8_t> output = hex_field(item, "uscita");
      if (recorded_op == op && same(hex_field(item, "chiave"), key, kKeySize) &&
          same(hex_field(item, "nonce"), nonce, kNonceSize) && same(hex_field(item, "aad"), aad, aad_len) &&
          same(hex_field(item, "ingresso"), input, len) && output.size() == out_len) {
        if (out_len) std::memcpy(out, output.data(), out_len);
        return true;
      }
    }
    if (must_exist) ++mismatches;
    return false;
  }

  const cJSON* random_;
  const cJSON* ecdh_;
  const cJSON* hkdf_;
  const cJSON* aead_;
  const cJSON* current_ = nullptr;
  int next_random_ = 0;
  int next_ecdh_ = 0;
};

}  // namespace

TEST(conversazione_registrata_con_il_client_vero) {
  std::string text;
  const std::string path = std::string(QK_VETTORI_DIR) + "/sessione.json";
  CHECK(fs::read_text(path, text, 1 << 20));
  json::Ptr root = json::parse_object(text);
  CHECK(root != nullptr);
  if (!root) return;

  const cJSON* device = json::get_object(root.get(), "dispositivo");
  DeviceInfo info;
  CHECK(device && json::get_string(device, "id", info.id) && json::get_string(device, "fw", info.firmware) &&
        json::get_string(device, "modello", info.model) && json::get_bool(device, "configurata", info.configured));

  ReplayCrypto crypto(json::get_object(root.get(), "crypto"));
  qk_test::MemoryStore store;
  LinkKeys keys(store);
  Session session(crypto, keys);

  int steps = 0, replies = 0, commands = 0, closes = 0, sealed = 0, grants = 0;
  const cJSON* step = nullptr;
  cJSON_ArrayForEach(step, json::get_array(root.get(), "passi")) {
    ++steps;
    std::string type;
    json::get_string(step, "tipo", type);
    const std::vector<uint8_t> expected = hex_field(step, "uscita");

    if (type == "ricevi") {
      const std::vector<uint8_t> message = hex_field(step, "messaggio");
      std::string outcome;
      bool authorized = false;
      json::get_string(step, "esito", outcome);
      json::get_bool(step, "autorizzata", authorized);
      std::vector<uint8_t> out;
      const Session::Result result = session.receive(message.data(), message.size(), info, out);
      if (outcome == "risposta") {
        ++replies;
        CHECK(result == Session::Result::Reply);
        CHECK(out == expected);  // stesso saluto, byte per byte
      } else if (outcome == "comando") {
        ++commands;
        CHECK(result == Session::Result::Command);
        CHECK(out == expected);  // stesso testo decifrato
      } else {
        ++closes;
        CHECK(result == Session::Result::Close);
        CHECK_EQ(std::string(out.begin(), out.end()), std::string(expected.begin(), expected.end()));
      }
      CHECK_EQ(session.authorized(), authorized);
    } else if (type == "sigilla") {
      ++sealed;
      std::string plain;
      json::get_string(step, "testo", plain);
      std::vector<uint8_t> out;
      CHECK(session.seal(plain, out));
      CHECK(out == expected);  // stesso messaggio cifrato: chiave, contatore e dati associati coincidono
    } else if (type == "concedi") {
      ++grants;
      std::string label, key_id;
      json::get_string(step, "etichetta", label);
      json::get_string(step, "chiave_id", key_id);
      LinkKey key;
      CHECK(session.grant(label, key));
      CHECK_EQ(key.id, key_id);
      CHECK(same(hex_field(step, "chiave"), key.key.data(), key.key.size()));
      CHECK(session.authorized());
    } else if (type == "reset") {
      session.reset();
    } else {
      CHECK(false);
    }
  }

  CHECK_EQ(crypto.mismatches, 0);
  // La conversazione deve davvero contenere tutti i casi, altrimenti la prova non dimostra nulla.
  CHECK(steps >= 12);
  CHECK(replies >= 4);
  CHECK(commands >= 3);
  CHECK(closes >= 2);
  CHECK(sealed >= 3);
  CHECK_EQ(grants, 1);
}
