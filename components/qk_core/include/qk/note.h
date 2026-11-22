// La coda delle note sulla microSD.
//
// Ogni nota è una coppia di file con nome 8.3 nella cartella QUACKY:
//   N0000123.JSN   scheda della nota (JSON): identificativo, ora, durata, tentativi d'invio
//   N0000123.WAV   audio pronto da inviare
//   N0000123.TMP   audio in corso di registrazione
// La scheda si scrive prima dell'audio: se la corrente manca a metà, al riavvio la nota si recupera
// fino all'ultimo salvataggio. Le note che il server rifiuta in modo definitivo finiscono in
// QUACKY/SCARTI, invece di essere cancellate.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace qk {

enum class NoteState : uint8_t { Recording, Ready };

struct NoteMeta {
  uint32_t seq = 0;
  std::string id;            // UUID v4: lo stesso a ogni tentativo, così il server non crea doppioni
  int64_t recorded_at = 0;   // inizio della registrazione, secondo l'orologio della Capsule
  bool clock_valid = false;  // l'orologio era regolato: recorded_at è un'ora vera (UTC)
  uint32_t clock_epoch = 0;  // cambia ogni volta che l'orologio perde il conto
  uint32_t duration_ms = 0;
  uint32_t bytes = 0;        // dimensione del file audio
  NoteState state = NoteState::Recording;
  uint16_t attempts = 0;
  int64_t next_attempt = 0;  // non riprovare prima di questo istante (orologio della Capsule)
  std::string last_error;
  std::string firmware;
  bool recovered = false;    // registrazione interrotta e recuperata al riavvio
};

std::string note_meta_to_json(const NoteMeta& meta);
bool note_meta_from_json(std::string_view text, NoteMeta& meta);

class NoteStore {
 public:
  struct Recovery {
    int recovered = 0;    // registrazioni interrotte salvate
    int dropped = 0;      // resti inutilizzabili eliminati
    int quarantined = 0;  // file senza scheda messi tra gli scarti
  };

  explicit NoteStore(std::string dir);

  // Crea le cartelle e rimette in ordine ciò che un'interruzione ha lasciato a metà.
  // min_recover_bytes: sotto questa quantità di audio una registrazione interrotta non si recupera.
  bool init(uint32_t next_seq_hint = 1, uint32_t min_recover_bytes = 16000);
  bool ready() const { return ready_; }

  uint32_t allocate_seq();
  uint32_t next_seq() const { return next_seq_; }

  std::string audio_path(uint32_t seq) const;
  std::string temp_path(uint32_t seq) const;
  std::string meta_path(uint32_t seq) const;

  // Inizio registrazione: scrive la scheda. L'audio va poi scritto in temp_path(seq).
  bool begin(const NoteMeta& meta);
  // Fine registrazione: l'audio diventa definitivo e la nota entra in coda.
  bool commit(NoteMeta& meta);
  // Registrazione annullata: elimina scheda e audio.
  void discard(uint32_t seq);

  // Note pronte da inviare, dalla più vecchia.
  std::vector<NoteMeta> pending() const;
  size_t pending_count() const;

  bool save(const NoteMeta& meta);
  bool remove(uint32_t seq);
  bool quarantine(uint32_t seq, std::string_view reason);
  size_t quarantined_count() const;

  // L'orologio è stato corretto di delta secondi: le note registrate nella stessa epoca passano
  // all'ora vera. Restituisce quante note ha aggiornato.
  int rebase_clock(int64_t delta_s, uint32_t epoch);

  // Elimina tutte le note in coda e gli scarti (ripristino di fabbrica).
  void wipe();

  const Recovery& last_recovery() const { return recovery_; }
  const std::string& dir() const { return dir_; }

 private:
  std::string name(uint32_t seq, const char* ext) const;
  std::string reject_dir() const;
  void recover(uint32_t min_recover_bytes);
  bool load(uint32_t seq, NoteMeta& meta) const;
  void prune_rejects();

  std::string dir_;
  uint32_t next_seq_ = 1;
  bool ready_ = false;
  Recovery recovery_;
};

}  // namespace qk
