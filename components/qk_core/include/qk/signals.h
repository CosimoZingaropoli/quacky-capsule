// I segnali della Capsule: colori del LED e suoni del cicalino, descritti come sequenze di passi.
// Qui ci sono solo i dati; a riprodurli pensa il firmware.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace qk {

enum class Signal : uint8_t {
  None,
  RecordStart,     // inizio registrazione: un bip, poi rosso fisso finché si registra
  RecordSaved,     // nota salvata: due bip, verde
  RecordCancelled, // nota troppo corta, annullata: un bip basso, giallo
  Error,           // microSD assente o piena, errore di scrittura: tre bip, arancione
  LowBattery,      // batteria quasi scarica: tre bip brevi, arancione
  NotPaired,       // non ancora collegata all'account: viola
  SyncStart,       // invio in corso: blu
  SyncDone,        // invio riuscito: verde breve
  SyncFailed,      // invio non riuscito: nessuna luce (riproverà da sola)
  PairingOpen,     // in attesa dell'app: azzurro lento
  ConfirmRequest,  // "premi la papera per confermare": bianco veloce e un bip
  ConfirmDone,     // conferma ricevuta: verde e due bip acuti
  Updating,        // aggiornamento del firmware: viola e blu
  Find,            // "dove sei?": suona e lampeggia
  Hello,           // collegata alla corrente: un lampo bianco
  Reminder,        // un avviso dell'agenda: tre coppie di bip, giallo
};

struct SignalStep {
  uint8_t r, g, b;     // colore a piena luminosità (il firmware lo scala)
  uint16_t ms;         // durata del passo
  uint16_t tone_hz;    // 0 = silenzio
};

struct SignalPattern {
  const SignalStep* steps;
  size_t count;
  int8_t loop_from;    // -1 = una volta sola; altrimenti, finita la sequenza, riparte da questo passo
                       // e continua finché non viene sostituita (registrazione, invio, attesa)
};

const SignalPattern& signal_pattern(Signal signal);

// Nome usato dal comando "segnale" (prova dei segnali dall'app).
Signal signal_from_name(std::string_view name);

}  // namespace qk
