#include "fakes.h"
#include "qk/config.h"
#include "qk/policy.h"
#include "qk_test.h"

using namespace qk;
using qk_test::MemoryStore;

namespace {
const char* kToken = "qk_0123456789abcdef0123456789abcdef0123456789abcdef";
const char* kApi = "https://esempio.supabase.co/functions/v1/dispositivo";
}  // namespace

TEST(risposte_del_server) {
  CHECK(classify_upload(201, "", 0, 0).action == UploadAction::Sent);
  CHECK(classify_upload(200, "", 0, 0).action == UploadAction::Sent);  // già ricevuta: stesso esito

  const UploadOutcome net = classify_upload(0, "", 0, 0);
  CHECK(net.action == UploadAction::Retry);
  CHECK(net.stop_session);
  CHECK_EQ(net.delay_s, uint32_t(60));

  const UploadOutcome auth = classify_upload(401, "", 0, 0);
  CHECK(auth.action == UploadAction::AuthLost);
  CHECK(auth.stop_session);

  for (int status : {400, 409, 413, 415, 422}) {
    CHECK(classify_upload(status, "", 0, 0).action == UploadAction::Quarantine);
    CHECK(!classify_upload(status, "", 0, 0).stop_session);  // le altre note possono partire
  }

  const UploadOutcome consent = classify_upload(403, "consenso_mancante", 0, 0);
  CHECK(consent.action == UploadAction::Pause);
  CHECK_EQ(consent.delay_s, uint32_t(6 * 3600));

  CHECK_EQ(classify_upload(429, "tetto_mensile", 0, 0).delay_s, uint32_t(12 * 3600));
  CHECK_EQ(classify_upload(429, "gratuito_esaurito", 0, 0).delay_s, uint32_t(6 * 3600));
  CHECK_EQ(classify_upload(429, "troppo_veloce", 30, 0).delay_s, uint32_t(60));  // mai meno di un minuto
  CHECK_EQ(classify_upload(429, "", 999999, 0).delay_s, uint32_t(24 * 3600));
  CHECK(classify_upload(429, "", 0, 0).action == UploadAction::Pause);

  const UploadOutcome server = classify_upload(503, "", 0, 2);
  CHECK(server.action == UploadAction::Retry);
  CHECK(server.stop_session);
  CHECK_EQ(server.delay_s, uint32_t(900));
}

TEST(attese_crescenti) {
  CHECK_EQ(note_backoff_s(1), uint32_t(60));
  CHECK_EQ(note_backoff_s(3), uint32_t(900));
  CHECK_EQ(note_backoff_s(50), uint32_t(3600));
  CHECK_EQ(note_backoff_s(0), uint32_t(60));
  CHECK_EQ(session_backoff_s(1, 1800), uint32_t(120));
  CHECK_EQ(session_backoff_s(4, 1800), uint32_t(1200));
  CHECK_EQ(session_backoff_s(9, 1800), uint32_t(1800));  // "ogni mezz'ora circa"
  CHECK_EQ(session_backoff_s(9, 6 * 3600), uint32_t(14400));
  uint32_t last = 0;
  for (int i = 1; i < 12; ++i) {
    const uint32_t s = session_backoff_s(i, 1800);
    CHECK(s >= last);
    last = s;
  }
}

TEST(stato_invio_salvato) {
  SyncState s;
  s.failures = 3;
  s.not_before = 1000;
  s.pause_until = 2000;
  s.auth_lost = true;
  s.last_contact = 500;
  s.last_error = "rete";
  SyncState back = SyncState::from_json(s.to_json());
  CHECK_EQ(back.failures, 3);
  CHECK_EQ(back.not_before, int64_t(1000));
  CHECK_EQ(back.pause_until, int64_t(2000));
  CHECK(back.auth_lost);
  CHECK_EQ(back.last_contact, int64_t(500));
  CHECK_EQ(back.last_error, std::string("rete"));
  back.rebase(100);
  CHECK_EQ(back.not_before, int64_t(1100));
  CHECK_EQ(back.last_contact, int64_t(600));
  const SyncState empty = SyncState::from_json("rotto");
  CHECK_EQ(empty.failures, 0);
  CHECK(!empty.auth_lost);
  SyncState zero;
  zero.rebase(100);
  CHECK_EQ(zero.not_before, int64_t(0));  // zero vuol dire "nessuna attesa" e tale resta
}

TEST(quando_risvegliarsi) {
  PlanInput in;
  in.now = 100000;
  // Non configurata: non c'è motivo di svegliarsi.
  CHECK(!plan_next_wake(in).wake);
  CHECK(!sync_due(in));

  in.configured = true;
  CHECK(!plan_next_wake(in).wake);  // niente note e nessun contatto periodico

  in.pending = 2;
  CHECK(sync_due(in));
  CHECK_EQ(plan_next_wake(in).in_s, kMinWakeS);

  in.sync.not_before = in.now + 600;  // rete non trovata: riprova tra dieci minuti
  CHECK(!sync_due(in));
  CHECK(plan_next_wake(in).wake);
  CHECK_EQ(plan_next_wake(in).in_s, uint32_t(600));

  in.earliest_note_due = in.now + 900;  // e la nota più vicina ha la sua attesa
  CHECK_EQ(plan_next_wake(in).in_s, uint32_t(900));

  in.sync.pause_until = in.now + 7200;  // il server ha chiesto una pausa
  CHECK_EQ(plan_next_wake(in).in_s, uint32_t(7200));

  in.sync.auth_lost = true;  // token revocato: inutile insistere finché l'app non ricollega
  CHECK(!plan_next_wake(in).wake);
  CHECK(!sync_due(in));
}

TEST(contatto_periodico) {
  PlanInput in;
  in.now = 500000;
  in.configured = true;
  in.heartbeat_s = 24 * 3600;
  CHECK(sync_due(in));  // appena collegata: primo contatto subito

  in.sync.last_contact = in.now - 3600;
  CHECK(!sync_due(in));
  CHECK_EQ(plan_next_wake(in).in_s, uint32_t(23 * 3600));

  in.sync.last_contact = in.now - 25 * 3600;
  CHECK(sync_due(in));

  in.sync.last_contact = in.now - 10;
  in.heartbeat_s = 7 * 24 * 3600;
  CHECK_EQ(plan_next_wake(in).in_s, kMaxWakeS);  // mai oltre un giorno di sonno
}

TEST(controlli_di_validita) {
  CHECK(valid_ssid("Casa"));
  CHECK(!valid_ssid(""));
  CHECK(!valid_ssid(std::string(33, 'a')));
  CHECK(valid_wifi_password(""));
  CHECK(valid_wifi_password("12345678"));
  CHECK(!valid_wifi_password("1234567"));
  CHECK(!valid_wifi_password(std::string(64, 'x')));
  CHECK(valid_wifi_password(std::string(64, 'a')));
  CHECK(!valid_wifi_password("caff\xC3\xA8latte"));

  CHECK(valid_token(kToken));
  CHECK(!valid_token("qk_123"));
  CHECK(!valid_token("xx_0123456789abcdef0123456789abcdef0123456789abcdef"));
  CHECK(!valid_token("qk_0123456789ABCDEF0123456789abcdef0123456789abcdef"));

  CHECK(valid_api_url(kApi, false));
  CHECK(!valid_api_url("http://192.168.1.10:54321/functions/v1/dispositivo", false));
  CHECK(valid_api_url("http://192.168.1.10:54321/functions/v1/dispositivo", true));
  CHECK(!valid_api_url("https://", false));
  CHECK(!valid_api_url("ftp://esempio.it", true));
  CHECK(!valid_api_url("https://esempio.it/a b", false));
  CHECK(!valid_api_url("https://esempio.it/\"", false));
}

TEST(reti_wifi) {
  MemoryStore store;
  Config config(store);
  config.load();
  CHECK(!config.configured());
  CHECK(config.add_network({"Casa", "password1"}));
  CHECK(config.add_network({"Telefono", "password2"}));
  CHECK(!config.add_network({"", "password3"}));
  CHECK(!config.add_network({"Corta", "123"}));
  CHECK_EQ(config.networks().size(), size_t(2));
  CHECK_EQ(config.networks()[0].ssid, std::string("Telefono"));  // l'ultima inserita è la prima provata

  CHECK(config.add_network({"Casa", "password-nuova"}));  // aggiorna, non duplica
  CHECK_EQ(config.networks().size(), size_t(2));
  CHECK_EQ(config.networks()[0].password, std::string("password-nuova"));

  for (int i = 0; i < 6; ++i) CHECK(config.add_network({"Rete" + std::to_string(i), ""}));
  CHECK_EQ(config.networks().size(), kMaxNetworks);
  CHECK_EQ(config.networks()[0].ssid, std::string("Rete5"));

  config.promote_network("Rete2");
  CHECK_EQ(config.networks()[0].ssid, std::string("Rete2"));
  CHECK(config.remove_network("Rete2"));
  CHECK(!config.remove_network("Rete2"));

  Config reloaded(store);
  reloaded.load();
  CHECK_EQ(reloaded.networks().size(), kMaxNetworks - 1);
  CHECK_EQ(reloaded.networks()[0].ssid, std::string("Rete5"));
}

TEST(collegamento_e_impostazioni) {
  MemoryStore store;
  Config config(store);
  config.load();
  CHECK(!config.set_backend("qk_no", kApi, false));
  CHECK(!config.set_backend(kToken, "http://insicuro.it", false));
  CHECK(config.set_backend(kToken, kApi, false));
  CHECK(config.paired());
  CHECK(!config.configured());  // manca una rete
  CHECK(config.add_network({"Casa", "password1"}));
  CHECK(config.configured());

  CHECK_EQ(config.settings().max_rec_s, uint32_t(300));
  std::string error;
  CHECK(config.set_setting("durata_max_s", 120, &error));
  CHECK(!config.set_setting("durata_max_s", 301, &error));  // oltre, il server rifiuterebbe la nota
  CHECK(!error.empty());
  CHECK(!config.set_setting("inesistente", 1, &error));
  CHECK(config.set_setting("modo_tasto", 2));
  CHECK(config.settings().button() == ButtonMode::Hold);
  CHECK_EQ(config.settings().recording_rules().max_ms, uint32_t(120000));

  config.bump_clock_epoch();
  config.set_next_seq(42);

  Config reloaded(store);
  reloaded.load();
  CHECK_EQ(reloaded.token(), std::string(kToken));
  CHECK_EQ(reloaded.api_url(), std::string(kApi));
  CHECK_EQ(reloaded.settings().max_rec_s, uint32_t(120));
  CHECK_EQ(reloaded.settings().button_mode, uint32_t(2));
  CHECK_EQ(reloaded.clock_epoch(), uint32_t(2));
  CHECK_EQ(reloaded.next_seq(), uint32_t(42));

  reloaded.clear_backend();
  CHECK(!reloaded.paired());
  reloaded.reset();
  CHECK_EQ(reloaded.networks().size(), size_t(0));
  CHECK_EQ(reloaded.settings().max_rec_s, uint32_t(300));
  CHECK(store.data.empty());
}

TEST(configurazione_rovinata) {
  MemoryStore store;
  store.data["reti"] = "non json";
  store.data["imp"] = "{\"durata_max_s\":99999,\"volume\":1}";
  store.data["token"] = "sbagliato";
  store.data["api"] = "https://esempio.it";
  store.data["seq"] = "abc";
  Config config(store);
  config.load();
  CHECK_EQ(config.networks().size(), size_t(0));
  CHECK_EQ(config.settings().max_rec_s, uint32_t(300));  // valore assurdo ignorato
  CHECK_EQ(config.settings().volume, uint32_t(1));       // quello buono tenuto
  CHECK(!config.paired());                               // token non valido: niente collegamento a metà
  CHECK(config.api_url().empty());
  CHECK_EQ(config.next_seq(), uint32_t(1));
}
