// Gli avvisi dell'agenda che la Capsule conosce. A ogni contatto il server manda gli istanti dei
// prossimi (al massimo otto, senza titoli: sulla Capsule non c'è nulla da leggere, e così nulla di
// privato resta sulla scheda). All'ora giusta la Capsule si sveglia da sola e suona.
//
// Conosce solo gli avvisi presenti all'ultimo contatto: un impegno spostato dopo si aggiorna al
// contatto successivo. Gli istanti sono in secondi unix (UTC), come l'orologio della Capsule
// regolato sul server: se l'orologio perde il conto la lista non vale finché non lo ritrova.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace qk {

constexpr size_t kMaxAlerts = 8;
// Oltre i quattro minuti l'orologio sveglia la Capsule con la precisione del minuto (arrotondando
// in su): per le attese lunghe ci si sveglia mezzo minuto prima, e un avviso suona se manca meno
// di un minuto e mezzo. Con più di cinque minuti di ritardo non serve più.
constexpr int64_t kAlertLeadS = 30;
constexpr int64_t kAlertEarlyS = 90;
constexpr int64_t kAlertLateS = 300;
// Due avvisi a meno di un minuto l'uno dall'altro suonano una volta sola.
constexpr int64_t kAlertMergeS = 60;

struct Alerts {
  std::vector<int64_t> at;  // in ordine, senza doppioni

  // Sostituisce la lista con quella del server: solo gli avvisi ancora utili, in ordine, senza
  // doppioni, al massimo kMaxAlerts.
  void replace(const std::vector<int64_t>& raw, int64_t now);
  // Toglie gli avvisi da suonare adesso (e quelli ormai scaduti). Vero se almeno uno va suonato.
  bool take_due(int64_t now);
  // Il prossimo avviso ancora da suonare, 0 se non ce ne sono.
  int64_t next(int64_t now) const;

  std::string to_json() const;
  static Alerts from_json(std::string_view text);
};

}  // namespace qk
