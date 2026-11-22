#include "qk/link/session.h"

#include <cstring>

#include "qk/json.h"
#include "qk/link/frame.h"
#include "qk/util.h"

namespace qk::link {

namespace {
constexpr const char* kKeyLinkKeys = "chiavi";
constexpr char kInfoLabel[] = "quacky-link-v1";

std::vector<uint8_t> to_bytes(const std::string& text) {
  return std::vector<uint8_t>(text.begin(), text.end());
}
}  // namespace

// ---------------------------------------------------------------- LinkKeys

void LinkKeys::load() {
  keys_.clear();
  std::string text;
  if (!store_.get(kKeyLinkKeys, text)) return;
  json::Ptr arr = json::parse_array(text);
  if (!arr) return;
  const cJSON* item = nullptr;
  cJSON_ArrayForEach(item, arr.get()) {
    LinkKey key;
    std::string b64;
    std::vector<uint8_t> raw;
    if (!json::get_string(item, "id", key.id) || key.id.size() != 8) continue;
    if (!json::get_string(item, "k", b64) || !base64_decode(b64, raw) || raw.size() != kKeySize) continue;
    std::memcpy(key.key.data(), raw.data(), kKeySize);
    json::get_string(item, "n", key.label);
    if (keys_.size() < kMaxLinkKeys) keys_.push_back(std::move(key));
  }
}

void LinkKeys::save() {
  json::Ptr arr = json::make_array();
  for (const LinkKey& key : keys_) {
    json::Ptr item = json::make_object();
    json::set(item.get(), "id", key.id);
    json::set(item.get(), "k", base64_encode(key.key.data(), key.key.size()));
    json::set(item.get(), "n", key.label);
    json::append(arr.get(), std::move(item));
  }
  store_.set(kKeyLinkKeys, json::dump(arr.get()));
}

const LinkKey* LinkKeys::find(std::string_view id) const {
  for (const LinkKey& key : keys_) {
    if (key.id == id) return &key;
  }
  return nullptr;
}

bool LinkKeys::create(Crypto& crypto, std::string_view label, LinkKey& out) {
  uint8_t id[4];
  if (!crypto.random(id, sizeof(id)) || !crypto.random(out.key.data(), out.key.size())) return false;
  out.id = hex_encode(id, sizeof(id));
  out.label = std::string(label.substr(0, 40));
  if (keys_.size() >= kMaxLinkKeys) keys_.erase(keys_.begin());
  keys_.push_back(out);
  save();
  return true;
}

void LinkKeys::clear() {
  keys_.clear();
  store_.erase(kKeyLinkKeys);
}

// ---------------------------------------------------------------- Session

void Session::reset() {
  established_ = false;
  authorized_ = false;
  linked_ = false;
  key_rx_.fill(0);
  key_tx_.fill(0);
  counter_rx_ = 0;
  counter_tx_ = 0;
}

Session::Result Session::fail(const char* code, std::vector<uint8_t>& out) {
  json::Ptr obj = json::make_object();
  json::set(obj.get(), "t", "errore");
  json::set(obj.get(), "codice", code);
  out = to_bytes(json::dump(obj.get()));
  reset();
  return Result::Close;
}

void Session::nonce_for(uint64_t counter, uint8_t nonce[kNonceSize]) const {
  std::memset(nonce, 0, kNonceSize);
  for (int i = 0; i < 8; ++i) nonce[4 + i] = uint8_t(counter >> (56 - 8 * i));
}

Session::Result Session::hello(std::string_view text, const DeviceInfo& info, std::vector<uint8_t>& out) {
  json::Ptr obj = json::parse_object(text);
  std::string type, pk_b64, nonce_b64, key_id;
  int64_t version = 0;
  if (!obj || !json::get_string(obj.get(), "t", type) || type != "ciao") return fail("saluto_non_valido", out);
  if (!json::get_int(obj.get(), "v", version) || version != kProtocolVersion) return fail("versione_non_supportata", out);
  std::vector<uint8_t> peer_pk, peer_nonce;
  if (!json::get_string(obj.get(), "pk", pk_b64) || !base64_decode(pk_b64, peer_pk) ||
      peer_pk.size() != kPublicKeySize || peer_pk[0] != 0x04) {
    return fail("saluto_non_valido", out);
  }
  if (!json::get_string(obj.get(), "n", nonce_b64) || !base64_decode(nonce_b64, peer_nonce) ||
      peer_nonce.size() != kHelloNonceSize) {
    return fail("saluto_non_valido", out);
  }
  const LinkKey* link = nullptr;
  if (json::get_string(obj.get(), "chiave", key_id)) link = keys_.find(key_id);

  reset();

  uint8_t my_pk[kPublicKeySize];
  uint8_t my_nonce[kHelloNonceSize];
  uint8_t shared[kSharedSize];
  if (!crypto_.ecdh_begin(my_pk) || !crypto_.random(my_nonce, sizeof(my_nonce)) ||
      !crypto_.ecdh_finish(peer_pk.data(), shared)) {
    return fail("errore_interno", out);
  }

  uint8_t salt[kHelloNonceSize * 2];
  std::memcpy(salt, peer_nonce.data(), kHelloNonceSize);
  std::memcpy(salt + kHelloNonceSize, my_nonce, kHelloNonceSize);

  uint8_t ikm[kSharedSize + kKeySize];
  std::memcpy(ikm, shared, kSharedSize);
  if (link) {
    std::memcpy(ikm + kSharedSize, link->key.data(), kKeySize);
  } else {
    std::memset(ikm + kSharedSize, 0, kKeySize);
  }

  uint8_t info_bytes[sizeof(kInfoLabel) - 1 + kPublicKeySize * 2];
  std::memcpy(info_bytes, kInfoLabel, sizeof(kInfoLabel) - 1);
  std::memcpy(info_bytes + sizeof(kInfoLabel) - 1, peer_pk.data(), kPublicKeySize);
  std::memcpy(info_bytes + sizeof(kInfoLabel) - 1 + kPublicKeySize, my_pk, kPublicKeySize);

  uint8_t okm[kKeySize * 2];
  const bool derived = crypto_.hkdf_sha256(salt, sizeof(salt), ikm, sizeof(ikm), info_bytes,
                                           sizeof(info_bytes), okm, sizeof(okm));
  std::memset(shared, 0, sizeof(shared));
  std::memset(ikm, 0, sizeof(ikm));
  if (!derived) return fail("errore_interno", out);
  std::memcpy(key_rx_.data(), okm, kKeySize);             // app -> Capsule
  std::memcpy(key_tx_.data(), okm + kKeySize, kKeySize);  // Capsule -> app
  std::memset(okm, 0, sizeof(okm));

  established_ = true;
  linked_ = link != nullptr;

  json::Ptr reply = json::make_object();
  json::set(reply.get(), "t", "ciao");
  json::set(reply.get(), "v", kProtocolVersion);
  json::set(reply.get(), "pk", base64_encode(my_pk, sizeof(my_pk)));
  json::set(reply.get(), "n", base64_encode(my_nonce, sizeof(my_nonce)));
  json::set(reply.get(), "dispositivo", info.id);
  json::set(reply.get(), "fw", info.firmware);
  json::set(reply.get(), "modello", info.model);
  json::set(reply.get(), "configurata", info.configured);
  json::set(reply.get(), "chiave", linked_);
  out = to_bytes(json::dump(reply.get()));
  return Result::Reply;
}

Session::Result Session::receive(const uint8_t* msg, size_t len, const DeviceInfo& info,
                                 std::vector<uint8_t>& out) {
  out.clear();
  if (len == 0) return fail("messaggio_vuoto", out);

  if (msg[0] == '{') {
    // In chiaro è ammesso solo il saluto, che può anche ricominciare una sessione.
    return hello(std::string_view(reinterpret_cast<const char*>(msg), len), info, out);
  }
  if (msg[0] != kSealedMarker) return fail("messaggio_non_valido", out);
  if (!established_) return fail("sessione_assente", out);
  if (len < 1 + kTagSize || len > kMaxMessage) return fail("messaggio_non_valido", out);

  uint8_t nonce[kNonceSize];
  nonce_for(counter_rx_, nonce);
  const uint8_t aad[1] = {kSealedMarker};
  out.resize(len - 1 - kTagSize);
  if (!crypto_.aead_open(key_rx_.data(), nonce, aad, sizeof(aad), msg + 1, len - 1, out.data())) {
    // Con una chiave di legame sbagliata (o dimenticata dalla Capsule) il primo messaggio non si
    // apre: l'app deve scordarla e chiedere di nuovo la conferma col tasto.
    return fail(linked_ && counter_rx_ == 0 ? "chiave_non_valida" : "messaggio_non_valido", out);
  }
  ++counter_rx_;
  if (linked_) authorized_ = true;  // chi ha cifrato bene conosce la chiave di legame
  return Result::Command;
}

bool Session::seal(std::string_view json_text, std::vector<uint8_t>& out) {
  if (!established_ || json_text.size() + 1 + kTagSize > kMaxMessage) return false;
  uint8_t nonce[kNonceSize];
  nonce_for(counter_tx_, nonce);
  const uint8_t aad[1] = {kSealedMarker};
  out.resize(1 + json_text.size() + kTagSize);
  out[0] = kSealedMarker;
  if (!crypto_.aead_seal(key_tx_.data(), nonce, aad, sizeof(aad),
                         reinterpret_cast<const uint8_t*>(json_text.data()), json_text.size(),
                         out.data() + 1)) {
    return false;
  }
  ++counter_tx_;
  return true;
}

bool Session::grant(std::string_view label, LinkKey& issued) {
  if (!established_) return false;
  if (!keys_.create(crypto_, label, issued)) return false;
  authorized_ = true;
  return true;
}

}  // namespace qk::link
