#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "qk/fsutil.h"
#include "qk/note.h"
#include "qk/wav.h"
#include "qk_test.h"

using namespace qk;

namespace {

// Cartella pulita per ogni prova, dentro la cartella di lavoro.
std::string fresh_dir(const char* name) {
  const std::filesystem::path dir = std::filesystem::path("_prove_tmp") / name;
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir.parent_path(), ec);
  return dir.generic_string();
}

NoteMeta make_meta(uint32_t seq, int64_t t = 1794573296) {
  NoteMeta m;
  m.seq = seq;
  char id[40];
  std::snprintf(id, sizeof(id), "00000000-0000-4000-8000-%012u", unsigned(seq));
  m.id = id;
  m.recorded_at = t;
  m.clock_valid = true;
  m.clock_epoch = 1;
  m.firmware = "0.1.0";
  return m;
}

// Scrive un file audio come fa il registratore: intestazione provvisoria e poi i campioni.
void write_audio(const std::string& path, uint32_t data_bytes, bool final_header) {
  std::FILE* f = std::fopen(path.c_str(), "wb");
  uint8_t header[kWavHeaderSize];
  wav_write_header(header, 16000, 1, 16, final_header ? data_bytes : 0);
  std::fwrite(header, 1, sizeof(header), f);
  std::vector<uint8_t> data(data_bytes, 0x11);
  std::fwrite(data.data(), 1, data.size(), f);
  std::fclose(f);
}

uint32_t header_data_bytes(const std::string& path) {
  std::FILE* f = std::fopen(path.c_str(), "rb");
  uint8_t header[kWavHeaderSize];
  WavInfo info;
  const bool ok = f && std::fread(header, 1, sizeof(header), f) == sizeof(header) &&
                  wav_parse_header(header, sizeof(header), info);
  if (f) std::fclose(f);
  return ok ? info.data_bytes : 0xFFFFFFFFu;
}

void record(NoteStore& store, NoteMeta& meta, uint32_t data_bytes = 32000) {
  CHECK(store.begin(meta));
  write_audio(store.temp_path(meta.seq), data_bytes, true);
  meta.duration_ms = wav_duration_ms(data_bytes, 16000, 1, 16);
  CHECK(store.commit(meta));
}

}  // namespace

TEST(scheda_nota_json) {
  NoteMeta m = make_meta(123);
  m.duration_ms = 31250;
  m.bytes = 1000044;
  m.state = NoteState::Ready;
  m.attempts = 3;
  m.next_attempt = 1794573999;
  m.last_error = "rete";
  NoteMeta back;
  CHECK(note_meta_from_json(note_meta_to_json(m), back));
  CHECK_EQ(back.seq, uint32_t(123));
  CHECK_EQ(back.id, m.id);
  CHECK_EQ(back.recorded_at, m.recorded_at);
  CHECK(back.clock_valid);
  CHECK_EQ(back.duration_ms, uint32_t(31250));
  CHECK_EQ(back.bytes, uint32_t(1000044));
  CHECK(back.state == NoteState::Ready);
  CHECK_EQ(int(back.attempts), 3);
  CHECK_EQ(back.next_attempt, int64_t(1794573999));
  CHECK_EQ(back.last_error, std::string("rete"));
  CHECK(!note_meta_from_json("{}", back));
  CHECK(!note_meta_from_json("non json", back));
  CHECK(!note_meta_from_json("{\"v\":2,\"seq\":1,\"id\":\"x\",\"t\":0,\"stato\":\"pronta\"}", back));
}

TEST(coda_in_ordine) {
  NoteStore store(fresh_dir("coda"));
  CHECK(store.init());
  CHECK_EQ(store.pending_count(), size_t(0));
  for (int i = 0; i < 3; ++i) {
    NoteMeta m = make_meta(store.allocate_seq(), 1794573296 + i * 60);
    record(store, m);
  }
  const std::vector<NoteMeta> notes = store.pending();
  CHECK_EQ(notes.size(), size_t(3));
  CHECK_EQ(notes[0].seq, uint32_t(1));
  CHECK_EQ(notes[2].seq, uint32_t(3));
  CHECK_EQ(notes[0].bytes, uint32_t(32044));
  CHECK(notes[0].state == NoteState::Ready);
  CHECK(fs::exists(store.audio_path(1)));
  CHECK(!fs::exists(store.temp_path(1)));

  CHECK(store.remove(2));  // inviata
  CHECK_EQ(store.pending().size(), size_t(2));
  CHECK_EQ(store.pending_count(), size_t(2));
  CHECK(!fs::exists(store.audio_path(2)));
  CHECK(!fs::exists(store.meta_path(2)));

  // Dopo un riavvio la numerazione non riparte da capo.
  NoteStore again(store.dir());
  CHECK(again.init());
  CHECK_EQ(again.next_seq(), uint32_t(4));
  CHECK_EQ(again.pending().size(), size_t(2));
}

TEST(nota_annullata) {
  NoteStore store(fresh_dir("annullata"));
  CHECK(store.init());
  NoteMeta m = make_meta(store.allocate_seq());
  CHECK(store.begin(m));
  write_audio(store.temp_path(m.seq), 1000, false);
  store.discard(m.seq);
  CHECK(fs::list_dir(store.dir()).size() == 1);  // resta solo la cartella degli scarti
  CHECK_EQ(store.pending().size(), size_t(0));
}

TEST(tentativi_salvati) {
  NoteStore store(fresh_dir("tentativi"));
  CHECK(store.init());
  NoteMeta m = make_meta(store.allocate_seq());
  record(store, m);
  m.attempts = 2;
  m.next_attempt = m.recorded_at + 300;
  m.last_error = "500";
  CHECK(store.save(m));
  const NoteMeta back = store.pending().at(0);
  CHECK_EQ(int(back.attempts), 2);
  CHECK_EQ(back.next_attempt, m.recorded_at + 300);
  CHECK_EQ(back.last_error, std::string("500"));
}

TEST(recupero_registrazione_interrotta) {
  const std::string dir = fresh_dir("interrotta");
  {
    NoteStore store(dir);
    CHECK(store.init());
    NoteMeta m = make_meta(store.allocate_seq());
    CHECK(store.begin(m));
    // La corrente manca a metà: intestazione ancora provvisoria, 3 secondi e un byte spaiato.
    write_audio(store.temp_path(m.seq), 96001, false);
  }
  NoteStore store(dir);
  CHECK(store.init());
  CHECK_EQ(store.last_recovery().recovered, 1);
  const std::vector<NoteMeta> notes = store.pending();
  CHECK_EQ(notes.size(), size_t(1));
  CHECK(notes[0].recovered);
  CHECK_EQ(notes[0].duration_ms, uint32_t(3000));
  CHECK_EQ(notes[0].recorded_at, int64_t(1794573296));  // l'ora resta quella dell'inizio
  CHECK_EQ(header_data_bytes(store.audio_path(1)), uint32_t(96000));
  CHECK(!fs::exists(store.temp_path(1)));
}

TEST(recupero_troppo_corta_o_senza_audio) {
  const std::string dir = fresh_dir("corta");
  {
    NoteStore store(dir);
    CHECK(store.init());
    NoteMeta a = make_meta(store.allocate_seq());
    CHECK(store.begin(a));
    write_audio(store.temp_path(a.seq), 4000, false);  // un ottavo di secondo: niente da salvare
    NoteMeta b = make_meta(store.allocate_seq());
    CHECK(store.begin(b));  // scheda scritta, audio mai iniziato
  }
  NoteStore store(dir);
  CHECK(store.init());
  CHECK_EQ(store.last_recovery().recovered, 0);
  CHECK_EQ(store.last_recovery().dropped, 2);
  CHECK_EQ(store.pending().size(), size_t(0));
  CHECK(fs::list_dir(dir).size() == 1);
  CHECK_EQ(store.next_seq(), uint32_t(3));
}

TEST(recupero_scheda_non_aggiornata) {
  const std::string dir = fresh_dir("scheda");
  {
    NoteStore store(dir);
    CHECK(store.init());
    NoteMeta m = make_meta(store.allocate_seq());
    CHECK(store.begin(m));
    // Audio già definitivo, ma la corrente manca prima di aggiornare la scheda.
    write_audio(store.audio_path(m.seq), 64000, true);
  }
  NoteStore store(dir);
  CHECK(store.init());
  CHECK_EQ(store.last_recovery().recovered, 1);
  const std::vector<NoteMeta> notes = store.pending();
  CHECK_EQ(notes.size(), size_t(1));
  CHECK_EQ(notes[0].duration_ms, uint32_t(2000));
  CHECK_EQ(notes[0].bytes, uint32_t(64044));
}

TEST(recupero_audio_senza_scheda) {
  const std::string dir = fresh_dir("orfano");
  {
    NoteStore store(dir);
    CHECK(store.init());
    write_audio(store.audio_path(7), 32000, true);
    fs::write_text(store.meta_path(8), "{ scheda rovinata");
    write_audio(store.audio_path(8), 32000, true);
  }
  NoteStore store(dir);
  CHECK(store.init());
  CHECK_EQ(store.last_recovery().quarantined, 2);
  CHECK_EQ(store.pending().size(), size_t(0));
  CHECK_EQ(store.quarantined_count(), size_t(2));  // non si butta: si può recuperare a mano
  CHECK_EQ(store.next_seq(), uint32_t(9));
}

TEST(recupero_riscrittura_scheda_interrotta) {
  const std::string dir = fresh_dir("bozza");
  {
    NoteStore store(dir);
    CHECK(store.init());
    NoteMeta m = make_meta(store.allocate_seq());
    record(store, m);
    // Riscrittura interrotta dopo aver tolto la scheda vecchia: resta solo la bozza.
    std::string text;
    CHECK(fs::read_text(store.meta_path(1), text));
    CHECK(fs::write_text(dir + "/N0000001.JSB", text));
    CHECK(fs::remove_file(store.meta_path(1)));
  }
  NoteStore store(dir);
  CHECK(store.init());
  CHECK_EQ(store.pending().size(), size_t(1));
  CHECK(!fs::exists(dir + "/N0000001.JSB"));
}

TEST(scarti_e_limite) {
  NoteStore store(fresh_dir("scarti"));
  CHECK(store.init());
  for (int i = 0; i < 23; ++i) {
    NoteMeta m = make_meta(store.allocate_seq());
    record(store, m, 3200);
    CHECK(store.quarantine(m.seq, "413"));
  }
  CHECK_EQ(store.pending().size(), size_t(0));
  CHECK_EQ(store.quarantined_count(), size_t(20));  // restano i 20 più recenti
  CHECK(!fs::exists(store.dir() + "/SCARTI/N0000001.WAV"));
  CHECK(fs::exists(store.dir() + "/SCARTI/N0000023.WAV"));
  std::string text;
  CHECK(fs::read_text(store.dir() + "/SCARTI/N0000023.JSN", text));
  CHECK(text.find("413") != std::string::npos);
}

TEST(orologio_corretto) {
  NoteStore store(fresh_dir("orologio"));
  CHECK(store.init());
  // Registrata con l'orologio mai regolato (parte da zero), epoca 2.
  NoteMeta a = make_meta(store.allocate_seq(), 500);
  a.clock_valid = false;
  a.clock_epoch = 2;
  record(store, a);
  a.next_attempt = 560;
  CHECK(store.save(a));
  // Un'altra di un'epoca precedente: l'orologio aveva perso il conto nel frattempo.
  NoteMeta b = make_meta(store.allocate_seq(), 900);
  b.clock_valid = false;
  b.clock_epoch = 1;
  record(store, b);

  // Il server dice l'ora: l'orologio avanza di delta secondi.
  const int64_t delta = 1794573296 - 1000;
  CHECK_EQ(store.rebase_clock(delta, 2), 1);
  const std::vector<NoteMeta> notes = store.pending();
  CHECK_EQ(notes[0].recorded_at, int64_t(500 + delta));
  CHECK(notes[0].clock_valid);
  CHECK_EQ(notes[0].next_attempt, int64_t(560 + delta));
  CHECK_EQ(notes[1].recorded_at, int64_t(900));  // epoca diversa: non si può sapere
  CHECK(!notes[1].clock_valid);
}

TEST(cancellazione_totale) {
  NoteStore store(fresh_dir("totale"));
  CHECK(store.init());
  for (int i = 0; i < 3; ++i) {
    NoteMeta m = make_meta(store.allocate_seq());
    record(store, m, 3200);
  }
  CHECK(store.quarantine(1, "prova"));
  store.wipe();
  CHECK_EQ(store.pending().size(), size_t(0));
  CHECK_EQ(store.quarantined_count(), size_t(0));
}
