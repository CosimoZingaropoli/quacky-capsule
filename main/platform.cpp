#include "platform.h"

#include <sys/time.h>

#include <cstring>
#include <ctime>
#include <vector>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "psa/crypto.h"
#include "qk/timeutil.h"
#include "qk/util.h"
#include "qk_board/board.h"

namespace qk {

namespace {
const char* TAG = "piattaforma";
constexpr int64_t kClockBase = 946684800;  // 2000-01-01: da qui riparte un orologio che ha perso il conto

void set_system_time(int64_t unix_s) {
  struct timeval tv = {};
  tv.tv_sec = time_t(unix_s);
  settimeofday(&tv, nullptr);
}
}  // namespace

// ------------------------------------------------------------------ NVS

bool NvsStore::open() {
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_LOGW(TAG, "memoria delle impostazioni da reinizializzare");
    nvs_flash_erase();
    err = nvs_flash_init();
  }
  if (err != ESP_OK) return false;
  ready_ = nvs_open("quacky", NVS_READWRITE, &handle_) == ESP_OK;
  return ready_;
}

bool NvsStore::get(const char* key, std::string& value) {
  if (!ready_) return false;
  size_t len = 0;
  if (nvs_get_str(handle_, key, nullptr, &len) != ESP_OK || len == 0) return false;
  std::vector<char> buf(len);
  if (nvs_get_str(handle_, key, buf.data(), &len) != ESP_OK) return false;
  value.assign(buf.data());
  return true;
}

bool NvsStore::set(const char* key, std::string_view value) {
  if (!ready_) return false;
  const std::string copy(value);
  return nvs_set_str(handle_, key, copy.c_str()) == ESP_OK && nvs_commit(handle_) == ESP_OK;
}

bool NvsStore::erase(const char* key) {
  if (!ready_) return false;
  const esp_err_t err = nvs_erase_key(handle_, key);
  if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) return false;
  return nvs_commit(handle_) == ESP_OK;
}

bool NvsStore::erase_all() {
  return ready_ && nvs_erase_all(handle_) == ESP_OK && nvs_commit(handle_) == ESP_OK;
}

// ------------------------------------------------------------------ crittografia

bool PsaCrypto::init() { return psa_crypto_init() == PSA_SUCCESS; }

bool PsaCrypto::random(uint8_t* out, size_t len) { return psa_generate_random(out, len) == PSA_SUCCESS; }

bool PsaCrypto::ecdh_begin(uint8_t public_key[link::kPublicKeySize]) {
  if (private_key_) {
    psa_destroy_key(private_key_);
    private_key_ = 0;
  }
  psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
  psa_set_key_bits(&attr, 256);
  psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_DERIVE);
  psa_set_key_algorithm(&attr, PSA_ALG_ECDH);
  psa_key_id_t key = 0;
  if (psa_generate_key(&attr, &key) != PSA_SUCCESS) return false;
  size_t len = 0;
  if (psa_export_public_key(key, public_key, link::kPublicKeySize, &len) != PSA_SUCCESS ||
      len != link::kPublicKeySize) {
    psa_destroy_key(key);
    return false;
  }
  private_key_ = key;
  return true;
}

bool PsaCrypto::ecdh_finish(const uint8_t peer_public[link::kPublicKeySize], uint8_t shared[link::kSharedSize]) {
  if (!private_key_) return false;
  size_t len = 0;
  const psa_status_t status = psa_raw_key_agreement(PSA_ALG_ECDH, private_key_, peer_public,
                                                    link::kPublicKeySize, shared, link::kSharedSize, &len);
  psa_destroy_key(private_key_);
  private_key_ = 0;
  return status == PSA_SUCCESS && len == link::kSharedSize;
}

bool PsaCrypto::hkdf_sha256(const uint8_t* salt, size_t salt_len, const uint8_t* ikm, size_t ikm_len,
                            const uint8_t* info, size_t info_len, uint8_t* out, size_t out_len) {
  psa_key_derivation_operation_t op = PSA_KEY_DERIVATION_OPERATION_INIT;
  bool ok = psa_key_derivation_setup(&op, PSA_ALG_HKDF(PSA_ALG_SHA_256)) == PSA_SUCCESS &&
            psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SALT, salt, salt_len) == PSA_SUCCESS &&
            psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SECRET, ikm, ikm_len) == PSA_SUCCESS &&
            psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_INFO, info, info_len) == PSA_SUCCESS &&
            psa_key_derivation_output_bytes(&op, out, out_len) == PSA_SUCCESS;
  psa_key_derivation_abort(&op);
  return ok;
}

namespace {
bool import_aes(const uint8_t key[link::kKeySize], psa_key_usage_t usage, psa_key_id_t& id) {
  psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
  psa_set_key_bits(&attr, 256);
  psa_set_key_usage_flags(&attr, usage);
  psa_set_key_algorithm(&attr, PSA_ALG_GCM);
  return psa_import_key(&attr, key, link::kKeySize, &id) == PSA_SUCCESS;
}
}  // namespace

bool PsaCrypto::aead_seal(const uint8_t key[link::kKeySize], const uint8_t nonce[link::kNonceSize],
                          const uint8_t* aad, size_t aad_len, const uint8_t* plain, size_t len, uint8_t* out) {
  psa_key_id_t id = 0;
  if (!import_aes(key, PSA_KEY_USAGE_ENCRYPT, id)) return false;
  size_t out_len = 0;
  const psa_status_t status = psa_aead_encrypt(id, PSA_ALG_GCM, nonce, link::kNonceSize, aad, aad_len, plain,
                                               len, out, len + link::kTagSize, &out_len);
  psa_destroy_key(id);
  return status == PSA_SUCCESS && out_len == len + link::kTagSize;
}

bool PsaCrypto::aead_open(const uint8_t key[link::kKeySize], const uint8_t nonce[link::kNonceSize],
                          const uint8_t* aad, size_t aad_len, const uint8_t* sealed, size_t len, uint8_t* out) {
  if (len < link::kTagSize) return false;
  psa_key_id_t id = 0;
  if (!import_aes(key, PSA_KEY_USAGE_DECRYPT, id)) return false;
  size_t out_len = 0;
  // Con un testo vuoto out può essere nullo: PSA vuole comunque un puntatore valido.
  uint8_t dummy = 0;
  const psa_status_t status = psa_aead_decrypt(id, PSA_ALG_GCM, nonce, link::kNonceSize, aad, aad_len, sealed,
                                               len, out ? out : &dummy, len - link::kTagSize, &out_len);
  psa_destroy_key(id);
  return status == PSA_SUCCESS && out_len == len - link::kTagSize;
}

json::Ptr PsaCrypto::self_test() {
  json::Ptr report = json::make_object();

  // HKDF-SHA256, RFC 5869, caso di prova 1.
  {
    std::vector<uint8_t> ikm(22, 0x0b), salt, info, expected;
    hex_decode("000102030405060708090a0b0c", salt);
    hex_decode("f0f1f2f3f4f5f6f7f8f9", info);
    hex_decode("3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865", expected);
    uint8_t out[42];
    const bool ok = hkdf_sha256(salt.data(), salt.size(), ikm.data(), ikm.size(), info.data(), info.size(), out,
                                sizeof(out)) &&
                    std::memcmp(out, expected.data(), sizeof(out)) == 0;
    json::set(report.get(), "hkdf", ok);
  }

  // AES-256-GCM, vettore NIST (gcmEncryptExtIV256, chiave e nonce a zero, 16 byte a zero).
  {
    const uint8_t key[32] = {}, nonce[12] = {}, plain[16] = {};
    std::vector<uint8_t> expected;
    hex_decode("cea7403d4d606b6e074ec5d3baf39d18d0d1c8a799996bf0265b98b5d48ab919", expected);
    uint8_t sealed[32], opened[16];
    bool ok = aead_seal(key, nonce, nullptr, 0, plain, sizeof(plain), sealed) &&
              std::memcmp(sealed, expected.data(), sizeof(sealed)) == 0 &&
              aead_open(key, nonce, nullptr, 0, sealed, sizeof(sealed), opened) &&
              std::memcmp(opened, plain, sizeof(plain)) == 0;
    sealed[3] ^= 1;  // una manomissione deve essere scoperta
    ok = ok && !aead_open(key, nonce, nullptr, 0, sealed, sizeof(sealed), opened);
    json::set(report.get(), "aes_gcm", ok);
  }

  // ECDH P-256, RFC 5903 sezione 8.1: chiave privata nota contro chiave pubblica nota.
  {
    std::vector<uint8_t> priv, peer, expected;
    hex_decode("c88f01f510d9ac3f70a292daa2316de544e9aab8afe84049c62a9c57862d1433", priv);
    hex_decode("04d12dfb5289c8d4f81208b70270398c342296970a0bccb74c736fc7554494bf63"
               "56fbf3ca366cc23e8157854c13c58d6aac23f046ada30f8353e74f33039872ab",
               peer);
    hex_decode("d6840f6b42f6edafd13116e0e12565202fef8e9ece7dce03812464d04b9442de", expected);
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attr, 256);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_DERIVE);
    psa_set_key_algorithm(&attr, PSA_ALG_ECDH);
    psa_key_id_t key = 0;
    uint8_t shared[32];
    size_t len = 0;
    bool ok = psa_import_key(&attr, priv.data(), priv.size(), &key) == PSA_SUCCESS &&
              psa_raw_key_agreement(PSA_ALG_ECDH, key, peer.data(), peer.size(), shared, sizeof(shared), &len) ==
                  PSA_SUCCESS &&
              len == sizeof(shared) && std::memcmp(shared, expected.data(), sizeof(shared)) == 0;
    if (key) psa_destroy_key(key);
    // E una coppia generata sul momento deve dare lo stesso segreto ai due capi.
    uint8_t pub_a[link::kPublicKeySize], pub_b[link::kPublicKeySize], s1[32], s2[32];
    PsaCrypto other;
    ok = ok && ecdh_begin(pub_a) && other.ecdh_begin(pub_b) && ecdh_finish(pub_b, s1) &&
         other.ecdh_finish(pub_a, s2) && std::memcmp(s1, s2, 32) == 0;
    json::set(report.get(), "ecdh", ok);
  }
  return report;
}

// ------------------------------------------------------------------ orologio

void DeviceClock::init(Config& config) {
  int64_t t = 0;
  bool lost = true;
  const bool have_rtc = board::rtc::available() && board::rtc::get(t, lost);
  if (!have_rtc) {
    // Senza orologio il conteggio riparte a ogni accensione: ogni avvio è un'epoca nuova.
    config.bump_clock_epoch();
    t = kClockBase;
    valid_ = false;
    ESP_LOGW(TAG, "orologio non disponibile");
  } else if (lost || t < kClockBase) {
    config.bump_clock_epoch();
    t = kClockBase;
    board::rtc::set(t);
    valid_ = false;
    ESP_LOGW(TAG, "l'orologio aveva perso il conto");
  } else {
    valid_ = t >= kMinPlausibleUnix;
  }
  epoch_ = config.clock_epoch();
  set_system_time(t);
}

int64_t DeviceClock::now() const { return int64_t(time(nullptr)); }

int64_t DeviceClock::set(int64_t unix_s) {
  const int64_t delta = unix_s - now();
  board::rtc::set(unix_s);
  set_system_time(unix_s);
  valid_ = true;
  return delta;
}

// ------------------------------------------------------------------ identità

std::string device_id() {
  uint8_t mac[6] = {};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  std::string id = hex_encode(mac + 2, 4);
  for (char& c : id) {
    if (c >= 'a' && c <= 'f') c = char(c - 'a' + 'A');
  }
  return id;
}

std::string firmware_version() { return esp_app_get_description()->version; }

uint32_t uptime_ms() { return uint32_t(esp_timer_get_time() / 1000); }

}  // namespace qk
