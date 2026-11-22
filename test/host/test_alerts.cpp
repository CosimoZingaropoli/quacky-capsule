// Gli avvisi dell'agenda sulla Capsule: lista dal server, suono all'ora giusta, risveglio.
#include "qk/alerts.h"
#include "qk/policy.h"
#include "qk_test.h"

using namespace qk;

namespace {
constexpr int64_t kAdesso = 1795000000;  // un istante qualsiasi del 2026
}  // namespace

TEST(avvisi_dal_server) {
  Alerts a;
  // In disordine, con un doppione a 20 secondi, uno già passato da poco, uno scaduto, uno assurdo.
  a.replace({kAdesso + 3600, kAdesso + 600, kAdesso + 620, kAdesso - 100, kAdesso - 4000, 12, kAdesso + 7200}, kAdesso);
  CHECK_EQ(a.at.size(), size_t(4));
  CHECK_EQ(a.at[0], kAdesso - 100);  // cinque minuti di ritardo sono ancora accettabili
  CHECK_EQ(a.at[1], kAdesso + 600);  // il doppione a 20 secondi suona una volta sola
  CHECK_EQ(a.at[2], kAdesso + 3600);
  CHECK_EQ(a.at[3], kAdesso + 7200);

  // Al massimo otto.
  std::vector<int64_t> tanti;
  for (int i = 1; i <= 20; ++i) tanti.push_back(kAdesso + i * 600);
  a.replace(tanti, kAdesso);
  CHECK_EQ(a.at.size(), kMaxAlerts);
  CHECK_EQ(a.at.back(), kAdesso + 8 * 600);

  // Una lista vuota (avvisi spenti nel Profilo) svuota quella vecchia.
  a.replace({}, kAdesso);
  CHECK(a.at.empty());
  CHECK_EQ(a.next(kAdesso), int64_t(0));
}

TEST(avvisi_da_suonare) {
  Alerts a;
  a.replace({kAdesso + 600, kAdesso + 3600}, kAdesso);
  CHECK(!a.take_due(kAdesso));  // troppo presto
  CHECK_EQ(a.at.size(), size_t(2));
  CHECK_EQ(a.next(kAdesso), kAdesso + 600);

  // Svegliata mezzo minuto prima, come chiede il piano: suona.
  CHECK(a.take_due(kAdesso + 600 - kAlertLeadS));
  CHECK_EQ(a.at.size(), size_t(1));
  CHECK(!a.take_due(kAdesso + 600));  // e non suona una seconda volta

  // Svegliata con un minuto di ritardo (l'orologio arrotonda al minuto): suona lo stesso.
  CHECK(a.take_due(kAdesso + 3600 + 60));
  CHECK(a.at.empty());

  // Un avviso perso da più di cinque minuti (Capsule spenta, batteria) si toglie senza suonare.
  a.replace({kAdesso + 100}, kAdesso);
  CHECK(!a.take_due(kAdesso + 100 + kAlertLateS + 1));
  CHECK(a.at.empty());
}

TEST(avvisi_in_memoria) {
  Alerts a;
  a.replace({kAdesso + 600, kAdesso + 1200}, kAdesso);
  const Alerts b = Alerts::from_json(a.to_json());
  CHECK_EQ(b.at.size(), size_t(2));
  CHECK_EQ(b.at[1], kAdesso + 1200);
  CHECK(Alerts::from_json("non json").at.empty());
  CHECK(Alerts::from_json("{}").at.empty());
}

TEST(risveglio_per_un_avviso) {
  PlanInput in;
  in.now = kAdesso;
  in.configured = true;
  CHECK(!plan_next_wake(in).wake);  // niente da fare

  // Un avviso tra un'ora: ci si sveglia mezzo minuto prima.
  in.next_alert = kAdesso + 3600;
  CHECK(plan_next_wake(in).wake);
  CHECK_EQ(plan_next_wake(in).in_s, uint32_t(3600 - kAlertLeadS));
  CHECK(!sync_due(in));  // un avviso non è un invio

  // Tra due minuti l'orologio va al secondo: nessun anticipo.
  in.next_alert = kAdesso + 120;
  CHECK_EQ(plan_next_wake(in).in_s, uint32_t(120));

  // Una nota da riprovare prima dell'avviso vince.
  in.next_alert = kAdesso + 3600;
  in.pending = 1;
  in.earliest_note_due = kAdesso + 900;
  CHECK_EQ(plan_next_wake(in).in_s, uint32_t(900));

  // Token revocato: niente invii, ma l'avviso suona lo stesso.
  in.sync.auth_lost = true;
  CHECK_EQ(plan_next_wake(in).in_s, uint32_t(3600 - kAlertLeadS));
}
