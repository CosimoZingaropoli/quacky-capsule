#include <cstring>

#include "fakes.h"
#include "qk/link/commands.h"
#include "qk/link/frame.h"
#include "qk/link/session.h"
#include "qk/util.h"
#include "qk_test.h"

using namespace qk;
using namespace qk::link;
using qk_test::FakeCrypto;
using qk_test::FakeServices;
using qk_test::MemoryStore;

namespace {

const char* kToken = "qk_0123456789abcdef0123456789abcdef0123456789abcdef";
const char* kApi = "https://esempio.supabase.co/functions/v1/dispositivo";

// Il lato dell'app, scritto come lo scriverà il client: serve a provare la Capsule da fuori.
class AppSide {
 public:
  explicit AppSide(uint8_t seed) : crypto_(seed) {}

  std::vector<uint8_t> hello(const std::string& key_id = "") {
    crypto_.ecdh_begin(pk_);
    crypto_.random(nonce_, sizeof(nonce_));
    json::Ptr obj = json::make_object();
    json::set(obj.get(), "t", "ciao");
    json::set(obj.get(), "v", 1);
    json::set(obj.get(), "pk", base64_encode(pk_, sizeof(pk_)));
    json::set(obj.get(), "n", base64_encode(nonce_, sizeof(nonce_)));
    if (!key_id.empty()) json::set(obj.get(), "chiave", key_id);
    const std::string text = json::dump(obj.get());
    return std::vector<uint8_t>(text.begin(), text.end());
  }

  // Completa lo scambio con la risposta della Capsule. link_key: 32 byte oppure null.
  bool finish(const std::vector<uint8_t>& reply, const uint8_t* link_key) {
    json::Ptr obj = json::parse_object(std::string(reply.begin(), reply.end()));
    std::string pk_b64, n_b64;
    std::vector<uint8_t> peer_pk, peer_nonce;
    if (!obj || !json::get_string(obj.get(), "pk", pk_b64) || !json::get_string(obj.get(), "n", n_b64)) return false;
    if (!base64_decode(pk_b64, peer_pk) || !base64_decode(n_b64, peer_nonce)) return false;
    json::get_bool(obj.get(), "chiave", device_knows_key);
    uint8_t shared[32];
    crypto_.ecdh_finish(peer_pk.data(), shared);
    uint8_t salt[32], ikm[64] = {};
    std::memcpy(salt, nonce_, 16);
    std::memcpy(salt + 16, peer_nonce.data(), 16);
    std::memcpy(ikm, shared, 32);
    if (link_key && device_knows_key) std::memcpy(ikm + 32, link_key, 32);
    std::vector<uint8_t> info(14 + 130);
    std::memcpy(info.data(), "quacky-link-v1", 14);
    std::memcpy(info.data() + 14, pk_, 65);
    std::memcpy(info.data() + 14 + 65, peer_pk.data(), 65);
    uint8_t okm[64];
    crypto_.hkdf_sha256(salt, 32, ikm, 64, info.data(), info.size(), okm, 64);
    std::memcpy(key_tx_, okm, 32);
    std::memcpy(key_rx_, okm + 32, 32);
    tx_ = rx_ = 0;
    return true;
  }

  std::vector<uint8_t> seal(const std::string& json_text) {
    uint8_t nonce[12] = {};
    for (int i = 0; i < 8; ++i) nonce[4 + i] = uint8_t(tx_ >> (56 - 8 * i));
    ++tx_;
    const uint8_t aad[1] = {0x01};
    std::vector<uint8_t> out(1 + json_text.size() + 16);
    out[0] = 0x01;
    crypto_.aead_seal(key_tx_, nonce, aad, 1, reinterpret_cast<const uint8_t*>(json_text.data()),
                      json_text.size(), out.data() + 1);
    return out;
  }

  bool open(const std::vector<uint8_t>& msg, std::string& json_text) {
    if (msg.size() < 17 || msg[0] != 0x01) return false;
    uint8_t nonce[12] = {};
    for (int i = 0; i < 8; ++i) nonce[4 + i] = uint8_t(rx_ >> (56 - 8 * i));
    const uint8_t aad[1] = {0x01};
    std::vector<uint8_t> plain(msg.size() - 17);
    if (!crypto_.aead_open(key_rx_, nonce, aad, 1, msg.data() + 1, msg.size() - 1, plain.data())) return false;
    ++rx_;
    json_text.assign(plain.begin(), plain.end());
    return true;
  }

  bool device_knows_key = false;

 private:
  FakeCrypto crypto_;
  uint8_t pk_[65];
  uint8_t nonce_[16];
  uint8_t key_tx_[32], key_rx_[32];
  uint64_t tx_ = 0, rx_ = 0;
};

struct Device {
  MemoryStore store;
  FakeCrypto crypto{7};
  Config config{store};
  LinkKeys keys{store};
  FakeServices services;
  DeviceInfo info{"A1B2C3D4", "0.1.0", "capsule-v1.1", false};
  Dispatcher dispatcher{config, keys, services, info};
  Session session{crypto, keys};

  Device() {
    config.load();
    keys.load();
  }
};

std::string text_of(const std::vector<uint8_t>& bytes) { return std::string(bytes.begin(), bytes.end()); }

// Manda un comando cifrato e restituisce la risposta decifrata, come farebbe il trasporto Bluetooth.
json::Ptr exchange(Device& dev, AppSide& app, const std::string& request) {
  std::vector<uint8_t> out;
  const std::vector<uint8_t> msg = app.seal(request);
  if (dev.session.receive(msg.data(), msg.size(), dev.dispatcher.device_info(), out) != Session::Result::Command) return nullptr;
  Channel channel;
  channel.transport = Transport::Ble;
  channel.session = &dev.session;
  const std::string response = dev.dispatcher.handle(text_of(out), channel);
  std::vector<uint8_t> sealed;
  if (!dev.session.seal(response, sealed)) return nullptr;
  std::string plain;
  if (!app.open(sealed, plain)) return nullptr;
  return json::parse_object(plain);
}

bool is_ok(const json::Ptr& reply) {
  bool ok = false;
  return reply && json::get_bool(reply.get(), "ok", ok) && ok;
}

std::string code_of(const json::Ptr& reply) {
  std::string code;
  if (reply) json::get_string(reply.get(), "codice", code);
  return code;
}

}  // namespace

TEST(pacchetti_bluetooth) {
  std::vector<uint8_t> msg(1000);
  for (size_t i = 0; i < msg.size(); ++i) msg[i] = uint8_t(i * 7);
  uint8_t seq = 62;  // vicino al giro del contatore
  const auto packets = split_message(msg.data(), msg.size(), 244, seq);
  CHECK_EQ(packets.size(), size_t(5));
  CHECK(packets.front()[0] & kFrameStart);
  CHECK(!(packets.front()[0] & kFrameEnd));
  CHECK(packets.back()[0] & kFrameEnd);
  for (const auto& p : packets) CHECK(p.size() <= 244);

  Reassembler r;
  for (size_t i = 0; i < packets.size(); ++i) {
    const auto result = r.feed(packets[i].data(), packets[i].size());
    CHECK(result == (i + 1 == packets.size() ? Reassembler::Result::Complete : Reassembler::Result::Incomplete));
  }
  CHECK(r.message() == msg);

  // Messaggio corto: un solo pacchetto con inizio e fine.
  const uint8_t small[] = {'{', '}'};
  const auto one = split_message(small, 2, 244, seq);
  CHECK_EQ(one.size(), size_t(1));
  CHECK_EQ(int(one[0][0] & (kFrameStart | kFrameEnd)), int(kFrameStart | kFrameEnd));
  CHECK(r.feed(one[0].data(), one[0].size()) == Reassembler::Result::Complete);
  CHECK_EQ(r.message().size(), size_t(2));
}

TEST(pacchetto_perso) {
  std::vector<uint8_t> msg(600, 0xAB);
  uint8_t seq = 0;
  const auto packets = split_message(msg.data(), msg.size(), 200, seq);
  CHECK(packets.size() >= 3);
  Reassembler r;
  CHECK(r.feed(packets[0].data(), packets[0].size()) == Reassembler::Result::Incomplete);
  // Salta il secondo: il terzo arriva fuori sequenza e il messaggio viene scartato.
  CHECK(r.feed(packets[2].data(), packets[2].size()) == Reassembler::Result::Error);
  // Un nuovo messaggio riallinea tutto.
  const auto again = split_message(msg.data(), msg.size(), 200, seq);
  Reassembler::Result last = Reassembler::Result::Error;
  for (const auto& p : again) last = r.feed(p.data(), p.size());
  CHECK(last == Reassembler::Result::Complete);
  CHECK(r.message() == msg);

  // Un pezzo intermedio senza inizio non vale.
  Reassembler fresh;
  CHECK(fresh.feed(packets[1].data(), packets[1].size()) == Reassembler::Result::Error);
  // Messaggio oltre il limite.
  std::vector<uint8_t> big(kMaxMessage + 10, 1);
  uint8_t s2 = 0;
  Reassembler limit;
  Reassembler::Result res = Reassembler::Result::Incomplete;
  for (const auto& p : split_message(big.data(), big.size(), 500, s2)) {
    res = limit.feed(p.data(), p.size());
    if (res == Reassembler::Result::Error) break;
  }
  CHECK(res == Reassembler::Result::Error);
}

TEST(sessione_saluto_e_cifratura) {
  Device dev;
  AppSide app(99);
  std::vector<uint8_t> out;
  const auto hello = app.hello();
  CHECK(dev.session.receive(hello.data(), hello.size(), dev.dispatcher.device_info(), out) == Session::Result::Reply);
  CHECK(dev.session.established());
  CHECK(!dev.session.authorized());
  json::Ptr reply = json::parse_object(text_of(out));
  std::string id, fw;
  CHECK(reply && json::get_string(reply.get(), "dispositivo", id) && id == "A1B2C3D4");
  CHECK(json::get_string(reply.get(), "fw", fw) && fw == "0.1.0");
  CHECK(app.finish(out, nullptr));

  json::Ptr info = exchange(dev, app, "{\"id\":1,\"cmd\":\"info\"}");
  CHECK(is_ok(info));
  bool authorized = true;
  CHECK(json::get_bool(info.get(), "autorizzata", authorized) && !authorized);

  // Senza conferma i comandi veri sono rifiutati, anche "stato" sul Bluetooth.
  CHECK_EQ(code_of(exchange(dev, app, "{\"id\":2,\"cmd\":\"reti.elenco\"}")), std::string("non_autorizzata"));
  CHECK_EQ(code_of(exchange(dev, app, "{\"id\":3,\"cmd\":\"stato\"}")), std::string("non_autorizzata"));
}

TEST(sessione_messaggi_manomessi) {
  Device dev;
  AppSide app(5);
  std::vector<uint8_t> out;
  const auto hello = app.hello();
  dev.session.receive(hello.data(), hello.size(), dev.dispatcher.device_info(), out);
  app.finish(out, nullptr);

  std::vector<uint8_t> msg = app.seal("{\"id\":1,\"cmd\":\"info\"}");
  std::vector<uint8_t> tampered = msg;
  tampered[5] ^= 0x01;
  CHECK(dev.session.receive(tampered.data(), tampered.size(), dev.dispatcher.device_info(), out) == Session::Result::Close);
  CHECK(!dev.session.established());  // la sessione si chiude: serve un nuovo saluto
  CHECK(text_of(out).find("messaggio_non_valido") != std::string::npos);

  // Senza sessione un messaggio cifrato non dice nulla.
  CHECK(dev.session.receive(msg.data(), msg.size(), dev.dispatcher.device_info(), out) == Session::Result::Close);
  CHECK(text_of(out).find("sessione_assente") != std::string::npos);

  // Ripetere un messaggio già accettato non funziona: il contatore è andato avanti.
  const auto hello2 = app.hello();
  dev.session.receive(hello2.data(), hello2.size(), dev.dispatcher.device_info(), out);
  app.finish(out, nullptr);
  msg = app.seal("{\"id\":1,\"cmd\":\"info\"}");
  CHECK(dev.session.receive(msg.data(), msg.size(), dev.dispatcher.device_info(), out) == Session::Result::Command);
  CHECK(dev.session.receive(msg.data(), msg.size(), dev.dispatcher.device_info(), out) == Session::Result::Close);

  // Saluti sbagliati.
  const std::string bad = "{\"t\":\"ciao\",\"v\":9,\"pk\":\"AA==\",\"n\":\"AA==\"}";
  CHECK(dev.session.receive(reinterpret_cast<const uint8_t*>(bad.data()), bad.size(), dev.dispatcher.device_info(), out) == Session::Result::Close);
  CHECK(text_of(out).find("versione_non_supportata") != std::string::npos);
  const std::string junk = "{\"cmd\":\"stato\"}";  // un comando in chiaro non passa mai
  CHECK(dev.session.receive(reinterpret_cast<const uint8_t*>(junk.data()), junk.size(), dev.dispatcher.device_info(), out) == Session::Result::Close);
  const uint8_t odd[] = {0x42, 0x00};
  CHECK(dev.session.receive(odd, sizeof(odd), dev.dispatcher.device_info(), out) == Session::Result::Close);
}

TEST(conferma_con_il_tasto_e_chiave_di_legame) {
  Device dev;
  AppSide app(11);
  std::vector<uint8_t> out;
  auto hello = app.hello();
  dev.session.receive(hello.data(), hello.size(), dev.dispatcher.device_info(), out);
  app.finish(out, nullptr);

  // Nessuno preme la papera: niente autorizzazione.
  dev.services.button_pressed = false;
  CHECK_EQ(code_of(exchange(dev, app, "{\"id\":1,\"cmd\":\"autorizza\"}")), std::string("non_confermato"));
  CHECK(!dev.session.authorized());

  dev.services.button_pressed = true;
  json::Ptr granted = exchange(dev, app, "{\"id\":2,\"cmd\":\"autorizza\",\"nome\":\"Telefono\"}");
  CHECK(is_ok(granted));
  CHECK(dev.session.authorized());
  std::string key_id, key_b64;
  CHECK(json::get_string(granted.get(), "chiave_id", key_id) && key_id.size() == 8);
  CHECK(json::get_string(granted.get(), "chiave", key_b64));
  std::vector<uint8_t> link_key;
  CHECK(base64_decode(key_b64, link_key) && link_key.size() == 32);
  CHECK_EQ(dev.keys.size(), size_t(1));
  CHECK(is_ok(exchange(dev, app, "{\"id\":3,\"cmd\":\"reti.elenco\"}")));

  // Nuovo collegamento con la chiave: autorizzata senza toccare il tasto.
  dev.session.reset();
  dev.services.confirmations_asked = 0;
  AppSide later(23);
  hello = later.hello(key_id);
  dev.session.receive(hello.data(), hello.size(), dev.dispatcher.device_info(), out);
  CHECK(later.finish(out, link_key.data()));
  CHECK(later.device_knows_key);
  CHECK(!dev.session.authorized());  // non ancora: prima deve dimostrare di conoscerla
  CHECK(is_ok(exchange(dev, later, "{\"id\":4,\"cmd\":\"reti.elenco\"}")));
  CHECK(dev.session.authorized());
  CHECK_EQ(dev.services.confirmations_asked, 0);

  // Chi conosce solo l'identificativo ma non la chiave non entra.
  dev.session.reset();
  AppSide thief(31);
  hello = thief.hello(key_id);
  dev.session.receive(hello.data(), hello.size(), dev.dispatcher.device_info(), out);
  uint8_t wrong[32] = {};
  CHECK(thief.finish(out, wrong));
  const auto forged = thief.seal("{\"id\":5,\"cmd\":\"reti.elenco\"}");
  CHECK(dev.session.receive(forged.data(), forged.size(), dev.dispatcher.device_info(), out) == Session::Result::Close);
  CHECK(text_of(out).find("chiave_non_valida") != std::string::npos);
  CHECK(!dev.session.authorized());

  // Dopo "chiavi.dimentica" la vecchia chiave non vale più: si torna alla conferma col tasto.
  dev.keys.clear();
  AppSide old(41);
  hello = old.hello(key_id);
  dev.session.receive(hello.data(), hello.size(), dev.dispatcher.device_info(), out);
  CHECK(old.finish(out, link_key.data()));
  CHECK(!old.device_knows_key);
  CHECK_EQ(code_of(exchange(dev, old, "{\"id\":6,\"cmd\":\"reti.elenco\"}")), std::string("non_autorizzata"));
}

TEST(chiavi_di_legame_limite) {
  MemoryStore store;
  FakeCrypto crypto(3);
  LinkKeys keys(store);
  keys.load();
  std::string first;
  for (int i = 0; i < 6; ++i) {
    LinkKey key;
    CHECK(keys.create(crypto, "app", key));
    if (i == 0) first = key.id;
  }
  CHECK_EQ(keys.size(), kMaxLinkKeys);
  CHECK(keys.find(first) == nullptr);  // le più vecchie escono
  LinkKeys reloaded(store);
  reloaded.load();
  CHECK_EQ(reloaded.size(), kMaxLinkKeys);
}

TEST(comandi_su_usb) {
  Device dev;
  Channel usb;
  auto run = [&](const std::string& request) { return json::parse_object(dev.dispatcher.handle(request, usb)); };

  CHECK_EQ(code_of(run("non json")), std::string("richiesta_non_valida"));
  CHECK_EQ(code_of(run("{\"id\":1}")), std::string("richiesta_non_valida"));

  // Con il cavo, stato e diagnosi si leggono subito; il resto chiede la conferma.
  CHECK(is_ok(run("{\"id\":1,\"cmd\":\"stato\"}")));
  CHECK(is_ok(run("{\"id\":2,\"cmd\":\"diagnosi\"}")));
  CHECK_EQ(code_of(run("{\"id\":3,\"cmd\":\"collega\",\"token\":\"x\",\"api\":\"y\"}")), std::string("non_autorizzata"));
  CHECK(is_ok(run("{\"id\":4,\"cmd\":\"autorizza\"}")));
  CHECK_EQ(dev.services.confirmations_asked, 1);
  CHECK(is_ok(run("{\"id\":5,\"cmd\":\"autorizza\"}")));  // già autorizzata: non richiede di nuovo
  CHECK_EQ(dev.services.confirmations_asked, 1);
  CHECK_EQ(dev.keys.size(), size_t(0));  // su USB non si creano chiavi di legame

  // La risposta riporta l'id della richiesta.
  const std::string info_text = dev.dispatcher.handle("{\"id\":77,\"cmd\":\"info\"}", usb);
  json::Ptr reply = json::parse_object(info_text);
  int64_t id = 0;
  CHECK(json::get_int(reply.get(), "id", id) && id == 77);
  // Nessuna chiave ripetuta: l'app, che legge l'ultima, perderebbe il numero della richiesta.
  CHECK_EQ(info_text.find("\"id\""), info_text.rfind("\"id\""));
  std::string device;
  CHECK(json::get_string(reply.get(), "dispositivo", device) && device == "A1B2C3D4");

  CHECK_EQ(code_of(run("{\"id\":6,\"cmd\":\"ballo\"}")), std::string("comando_sconosciuto"));
}

TEST(comandi_reti_e_collegamento) {
  Device dev;
  Channel usb;
  usb.authorized = true;
  auto run = [&](const std::string& request) { return json::parse_object(dev.dispatcher.handle(request, usb)); };

  CHECK_EQ(code_of(run("{\"cmd\":\"reti.aggiungi\",\"ssid\":\"\",\"password\":\"12345678\"}")), std::string("ssid_non_valido"));
  CHECK_EQ(code_of(run("{\"cmd\":\"reti.aggiungi\",\"ssid\":\"Casa\",\"password\":\"123\"}")), std::string("password_non_valida"));
  // La password si prova prima di salvarla: quella sbagliata non entra.
  CHECK_EQ(code_of(run("{\"cmd\":\"reti.aggiungi\",\"ssid\":\"Casa\",\"password\":\"password-sbagliata\"}")), std::string("password_errata"));
  CHECK_EQ(dev.config.networks().size(), size_t(0));
  CHECK(is_ok(run("{\"cmd\":\"reti.aggiungi\",\"ssid\":\"Casa\",\"password\":\"password-giusta\"}")));
  CHECK_EQ(dev.config.networks().size(), size_t(1));
  // L'hotspot del telefono si può salvare anche quando è spento, senza prova.
  CHECK(is_ok(run("{\"cmd\":\"reti.aggiungi\",\"ssid\":\"Telefono\",\"password\":\"qualunque1\",\"prova\":false}")));
  CHECK_EQ(dev.services.wifi_tests, 2);

  json::Ptr list = run("{\"cmd\":\"reti.elenco\"}");
  const std::string dumped = json::dump(list.get());
  CHECK(dumped.find("Telefono") != std::string::npos);
  CHECK(dumped.find("password-giusta") == std::string::npos);  // le password non escono mai
  CHECK(dumped.find("qualunque1") == std::string::npos);

  json::Ptr scan = run("{\"cmd\":\"reti.cerca\"}");
  CHECK(json::dump(scan.get()).find("\"salvata\":true") != std::string::npos);
  dev.services.scan_ok = false;
  CHECK_EQ(code_of(run("{\"cmd\":\"reti.cerca\"}")), std::string("occupata"));

  CHECK(is_ok(run("{\"cmd\":\"reti.rimuovi\",\"ssid\":\"Telefono\"}")));
  CHECK_EQ(code_of(run("{\"cmd\":\"reti.rimuovi\",\"ssid\":\"Telefono\"}")), std::string("rete_non_trovata"));

  CHECK_EQ(code_of(run("{\"cmd\":\"collega\",\"token\":\"corto\",\"api\":\"https://x.it\"}")), std::string("token_non_valido"));
  CHECK_EQ(code_of(run(std::string("{\"cmd\":\"collega\",\"token\":\"") + kToken + "\",\"api\":\"http://x.it\"}")), std::string("indirizzo_non_valido"));
  CHECK(!dev.config.paired());
  json::Ptr paired = run(std::string("{\"cmd\":\"collega\",\"token\":\"") + kToken + "\",\"api\":\"" + kApi + "\",\"note\":\"elimina\"}");
  CHECK(is_ok(paired));
  CHECK(json::dump(paired.get()).find(kToken) == std::string::npos);  // nemmeno il token
  CHECK(dev.config.configured());
  CHECK_EQ(dev.services.wipes, 1);
  CHECK_EQ(dev.services.backend_changes, 1);
  CHECK(json::dump(run("{\"cmd\":\"info\"}").get()).find("\"configurata\":true") != std::string::npos);

  CHECK(is_ok(run("{\"cmd\":\"scollega\"}")));
  CHECK(!dev.config.paired());
}

TEST(comandi_orologio_impostazioni_manutenzione) {
  Device dev;
  Channel usb;
  usb.authorized = true;
  auto run = [&](const std::string& request) { return json::parse_object(dev.dispatcher.handle(request, usb)); };

  CHECK(is_ok(run("{\"cmd\":\"ora\",\"unix\":1794573296}")));
  CHECK_EQ(dev.services.clock, int64_t(1794573296));
  CHECK(is_ok(run("{\"cmd\":\"ora\",\"iso\":\"2026-11-13T13:34:56+01:00\"}")));
  CHECK_EQ(dev.services.clock, int64_t(1794573296));
  CHECK_EQ(code_of(run("{\"cmd\":\"ora\",\"unix\":12345}")), std::string("ora_non_valida"));
  CHECK_EQ(code_of(run("{\"cmd\":\"ora\"}")), std::string("richiesta_non_valida"));

  CHECK(json::dump(run("{\"cmd\":\"impostazioni\"}").get()).find("\"durata_max_s\":300") != std::string::npos);
  CHECK(is_ok(run("{\"cmd\":\"imposta\",\"valori\":{\"volume\":0,\"led\":1}}")));
  CHECK_EQ(dev.config.settings().volume, uint32_t(0));
  // Una richiesta con un valore sbagliato non cambia nulla, nemmeno i valori giusti.
  CHECK_EQ(code_of(run("{\"cmd\":\"imposta\",\"valori\":{\"led\":3,\"volume\":9}}")), std::string("valore_non_valido"));
  CHECK_EQ(dev.config.settings().led, uint32_t(1));
  CHECK_EQ(code_of(run("{\"cmd\":\"imposta\",\"valori\":{\"boh\":1}}")), std::string("impostazione_sconosciuta"));
  CHECK_EQ(code_of(run("{\"cmd\":\"imposta\",\"valori\":{\"volume\":1.5}}")), std::string("valore_non_valido"));

  CHECK(is_ok(run("{\"cmd\":\"sincronizza\"}")));
  CHECK_EQ(dev.services.sync_requests, 1);
  CHECK(is_ok(run("{\"cmd\":\"segnale\",\"nome\":\"trova\"}")));
  CHECK_EQ(code_of(run("{\"cmd\":\"segnale\",\"nome\":\"boh\"}")), std::string("segnale_sconosciuto"));

  CHECK_EQ(code_of(run("{\"cmd\":\"aggiorna\",\"url\":\"http://x.it/fw.bin\",\"sha256\":\"00\"}")), std::string("indirizzo_non_valido"));
  CHECK_EQ(code_of(run("{\"cmd\":\"aggiorna\",\"url\":\"https://x.it/fw.bin\",\"sha256\":\"00\"}")), std::string("impronta_non_valida"));
  const std::string sha(64, 'a');
  CHECK(is_ok(run("{\"cmd\":\"aggiorna\",\"url\":\"https://x.it/fw.bin\",\"sha256\":\"" + sha + "\"}")));
  CHECK_EQ(dev.services.update_url, std::string("https://x.it/fw.bin"));

  // Ripristino: via reti, collegamento, chiavi; le note solo se richiesto.
  dev.config.add_network({"Casa", "password1"});
  dev.config.set_backend(kToken, kApi, false);
  LinkKey key;
  dev.keys.create(dev.crypto, "app", key);
  CHECK(is_ok(run("{\"cmd\":\"ripristina\"}")));
  CHECK_EQ(dev.config.networks().size(), size_t(0));
  CHECK(!dev.config.paired());
  CHECK_EQ(dev.keys.size(), size_t(0));
  CHECK_EQ(dev.services.wipes, 0);
  CHECK_EQ(dev.services.restarts, 1);
  CHECK(is_ok(run("{\"cmd\":\"ripristina\",\"note\":true}")));
  CHECK_EQ(dev.services.wipes, 1);
  CHECK(is_ok(run("{\"cmd\":\"spegni\"}")));
  CHECK_EQ(dev.services.power_offs, 1);
}

TEST(usb_fidato_per_sviluppo) {
  MemoryStore store;
  Config config(store);
  config.load();
  LinkKeys keys(store);
  FakeServices services;
  DispatcherOptions options;
  options.usb_trusted = true;
  options.allow_http = true;
  Dispatcher dispatcher(config, keys, services, DeviceInfo{"X", "0", "m", false}, options);
  Channel usb;
  CHECK(is_ok(json::parse_object(dispatcher.handle("{\"cmd\":\"reti.elenco\"}", usb))));
  const std::string local = std::string("{\"cmd\":\"collega\",\"token\":\"") + kToken + "\",\"api\":\"http://192.168.1.5:54321/functions/v1/dispositivo\"}";
  CHECK(is_ok(json::parse_object(dispatcher.handle(local, usb))));
  // Sul Bluetooth la conferma resta obbligatoria anche così.
  Channel ble;
  ble.transport = Transport::Ble;
  CHECK_EQ(code_of(json::parse_object(dispatcher.handle("{\"cmd\":\"reti.elenco\"}", ble))), std::string("non_autorizzata"));
}
