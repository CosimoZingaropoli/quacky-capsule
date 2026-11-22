#include "qk/note.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "qk/fsutil.h"
#include "qk/json.h"
#include "qk/util.h"
#include "qk/wav.h"

namespace qk {

namespace {

constexpr const char* kExtMeta = "JSN";
constexpr const char* kExtDraft = "JSB";  // scheda in corso di riscrittura
constexpr const char* kExtAudio = "WAV";
constexpr const char* kExtTemp = "TMP";
constexpr size_t kMaxRejects = 20;

// "N0000123.WAV" -> seq 123, ext "WAV". Falso se il nome non è di una nota.
bool parse_name(const std::string& file, uint32_t& seq, std::string& ext) {
  if (file.size() != 12 || (file[0] != 'N' && file[0] != 'n') || file[8] != '.') return false;
  uint32_t v = 0;
  for (size_t i = 1; i < 8; ++i) {
    if (file[i] < '0' || file[i] > '9') return false;
    v = v * 10 + uint32_t(file[i] - '0');
  }
  seq = v;
  ext = file.substr(9);
  for (char& c : ext) {
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
  }
  return true;
}

}  // namespace

std::string note_meta_to_json(const NoteMeta& m) {
  json::Ptr obj = json::make_object();
  json::set(obj.get(), "v", 1);
  json::set(obj.get(), "seq", m.seq);
  json::set(obj.get(), "id", m.id);
  json::set(obj.get(), "t", m.recorded_at);
  json::set(obj.get(), "valida", m.clock_valid);
  json::set(obj.get(), "epoca", m.clock_epoch);
  json::set(obj.get(), "ms", m.duration_ms);
  json::set(obj.get(), "byte", m.bytes);
  json::set(obj.get(), "stato", m.state == NoteState::Ready ? "pronta" : "registrazione");
  json::set(obj.get(), "tentativi", int(m.attempts));
  json::set(obj.get(), "prossimo", m.next_attempt);
  if (!m.last_error.empty()) json::set(obj.get(), "errore", m.last_error);
  if (!m.firmware.empty()) json::set(obj.get(), "fw", m.firmware);
  if (m.recovered) json::set(obj.get(), "recuperata", true);
  return json::dump(obj.get());
}

bool note_meta_from_json(std::string_view text, NoteMeta& m) {
  json::Ptr obj = json::parse_object(text);
  if (!obj) return false;
  int64_t v = 0, seq = 0, t = 0, epoch = 0, ms = 0, bytes = 0, attempts = 0, next = 0;
  std::string state;
  if (!json::get_int(obj.get(), "v", v) || v != 1) return false;
  if (!json::get_int(obj.get(), "seq", seq) || seq < 0 || seq > 9999999) return false;
  if (!json::get_string(obj.get(), "id", m.id) || m.id.size() != 36) return false;
  if (!json::get_int(obj.get(), "t", t)) return false;
  if (!json::get_string(obj.get(), "stato", state)) return false;
  if (state == "pronta") {
    m.state = NoteState::Ready;
  } else if (state == "registrazione") {
    m.state = NoteState::Recording;
  } else {
    return false;
  }
  json::get_int(obj.get(), "epoca", epoch);
  json::get_int(obj.get(), "ms", ms);
  json::get_int(obj.get(), "byte", bytes);
  json::get_int(obj.get(), "tentativi", attempts);
  json::get_int(obj.get(), "prossimo", next);
  m.clock_valid = false;
  json::get_bool(obj.get(), "valida", m.clock_valid);
  m.recovered = false;
  json::get_bool(obj.get(), "recuperata", m.recovered);
  m.last_error.clear();
  json::get_string(obj.get(), "errore", m.last_error);
  m.firmware.clear();
  json::get_string(obj.get(), "fw", m.firmware);
  m.seq = uint32_t(seq);
  m.recorded_at = t;
  m.clock_epoch = uint32_t(clamp<int64_t>(epoch, 0, 0xFFFFFFFFLL));
  m.duration_ms = uint32_t(clamp<int64_t>(ms, 0, 0xFFFFFFFFLL));
  m.bytes = uint32_t(clamp<int64_t>(bytes, 0, 0xFFFFFFFFLL));
  m.attempts = uint16_t(clamp<int64_t>(attempts, 0, 0xFFFF));
  m.next_attempt = next;
  return true;
}

NoteStore::NoteStore(std::string dir) : dir_(std::move(dir)) {}

std::string NoteStore::name(uint32_t seq, const char* ext) const {
  char buf[16];
  std::snprintf(buf, sizeof(buf), "N%07u.%s", unsigned(seq % 10000000u), ext);
  return fs::join(dir_, buf);
}

std::string NoteStore::audio_path(uint32_t seq) const { return name(seq, kExtAudio); }
std::string NoteStore::temp_path(uint32_t seq) const { return name(seq, kExtTemp); }
std::string NoteStore::meta_path(uint32_t seq) const { return name(seq, kExtMeta); }
std::string NoteStore::reject_dir() const { return fs::join(dir_, "SCARTI"); }

bool NoteStore::init(uint32_t next_seq_hint, uint32_t min_recover_bytes) {
  ready_ = false;
  recovery_ = Recovery{};
  next_seq_ = next_seq_hint ? next_seq_hint : 1;
  if (!fs::make_dir(dir_) || !fs::make_dir(reject_dir())) return false;
  recover(min_recover_bytes);
  ready_ = true;
  return true;
}

uint32_t NoteStore::allocate_seq() {
  const uint32_t seq = next_seq_;
  next_seq_ = next_seq_ >= 9999999u ? 1 : next_seq_ + 1;
  return seq;
}

bool NoteStore::load(uint32_t seq, NoteMeta& meta) const {
  std::string text;
  return fs::read_text(meta_path(seq), text) && note_meta_from_json(text, meta) && meta.seq == seq;
}

bool NoteStore::save(const NoteMeta& meta) {
  // Prima la bozza, poi lo scambio: la scheda vecchia resta valida finché la nuova non è completa.
  const std::string draft = name(meta.seq, kExtDraft);
  if (!fs::write_text(draft, note_meta_to_json(meta))) return false;
  return fs::rename_file(draft, meta_path(meta.seq));
}

bool NoteStore::begin(const NoteMeta& meta) {
  NoteMeta m = meta;
  m.state = NoteState::Recording;
  return save(m);
}

bool NoteStore::commit(NoteMeta& meta) {
  const std::string temp = temp_path(meta.seq);
  const long size = fs::file_size(temp);
  if (size < long(kWavHeaderSize)) return false;
  meta.bytes = uint32_t(size);
  if (!fs::rename_file(temp, audio_path(meta.seq))) return false;
  meta.state = NoteState::Ready;
  return save(meta);
}

void NoteStore::discard(uint32_t seq) {
  fs::remove_file(temp_path(seq));
  fs::remove_file(audio_path(seq));
  fs::remove_file(name(seq, kExtDraft));
  fs::remove_file(meta_path(seq));
}

bool NoteStore::remove(uint32_t seq) {
  // Prima l'audio: se manca la corrente a metà, resta una scheda senza audio, che il recupero elimina.
  const bool audio_gone = !fs::exists(audio_path(seq)) || fs::remove_file(audio_path(seq));
  const bool meta_gone = !fs::exists(meta_path(seq)) || fs::remove_file(meta_path(seq));
  return audio_gone && meta_gone;
}

std::vector<NoteMeta> NoteStore::pending() const {
  std::vector<NoteMeta> notes;
  for (const std::string& file : fs::list_dir(dir_)) {
    uint32_t seq = 0;
    std::string ext;
    if (!parse_name(file, seq, ext) || ext != kExtMeta) continue;
    NoteMeta meta;
    if (load(seq, meta) && meta.state == NoteState::Ready) notes.push_back(std::move(meta));
  }
  std::sort(notes.begin(), notes.end(), [](const NoteMeta& a, const NoteMeta& b) { return a.seq < b.seq; });
  return notes;
}

size_t NoteStore::pending_count() const {
  size_t count = 0;
  for (const std::string& file : fs::list_dir(dir_)) {
    uint32_t seq = 0;
    std::string ext;
    if (parse_name(file, seq, ext) && ext == kExtAudio) ++count;
  }
  return count;
}

size_t NoteStore::quarantined_count() const {
  size_t count = 0;
  for (const std::string& file : fs::list_dir(reject_dir())) {
    uint32_t seq = 0;
    std::string ext;
    if (parse_name(file, seq, ext) && (ext == kExtAudio || ext == kExtTemp)) ++count;
  }
  return count;
}

bool NoteStore::quarantine(uint32_t seq, std::string_view reason) {
  NoteMeta meta;
  const bool has_meta = load(seq, meta);
  bool ok = true;
  char buf[16];
  for (const char* ext : {kExtAudio, kExtTemp}) {
    const std::string from = name(seq, ext);
    if (!fs::exists(from)) continue;
    std::snprintf(buf, sizeof(buf), "N%07u.%s", unsigned(seq % 10000000u), ext);
    ok = fs::rename_file(from, fs::join(reject_dir(), buf)) && ok;
  }
  if (has_meta) {
    meta.last_error = std::string(reason);
    std::snprintf(buf, sizeof(buf), "N%07u.%s", unsigned(seq % 10000000u), kExtMeta);
    ok = fs::write_text(fs::join(reject_dir(), buf), note_meta_to_json(meta)) && ok;
  }
  fs::remove_file(name(seq, kExtDraft));
  fs::remove_file(meta_path(seq));
  prune_rejects();
  return ok;
}

void NoteStore::prune_rejects() {
  std::vector<uint32_t> seqs;
  for (const std::string& file : fs::list_dir(reject_dir())) {
    uint32_t seq = 0;
    std::string ext;
    if (parse_name(file, seq, ext) && (ext == kExtAudio || ext == kExtTemp)) seqs.push_back(seq);
  }
  if (seqs.size() <= kMaxRejects) return;
  std::sort(seqs.begin(), seqs.end());
  const size_t excess = seqs.size() - kMaxRejects;
  char buf[16];
  for (size_t i = 0; i < excess; ++i) {
    for (const char* ext : {kExtAudio, kExtTemp, kExtMeta}) {
      std::snprintf(buf, sizeof(buf), "N%07u.%s", unsigned(seqs[i]), ext);
      fs::remove_file(fs::join(reject_dir(), buf));
    }
  }
}

int NoteStore::rebase_clock(int64_t delta_s, uint32_t epoch) {
  int updated = 0;
  for (NoteMeta& meta : pending()) {
    if (meta.clock_epoch != epoch) continue;
    meta.recorded_at += delta_s;
    if (meta.next_attempt) meta.next_attempt += delta_s;
    meta.clock_valid = true;
    if (save(meta)) ++updated;
  }
  return updated;
}

void NoteStore::wipe() {
  for (const std::string& file : fs::list_dir(reject_dir())) fs::remove_file(fs::join(reject_dir(), file));
  for (const std::string& file : fs::list_dir(dir_)) {
    uint32_t seq = 0;
    std::string ext;
    if (parse_name(file, seq, ext)) fs::remove_file(fs::join(dir_, file));
  }
}

void NoteStore::recover(uint32_t min_recover_bytes) {
  struct Files {
    bool meta = false, draft = false, audio = false, temp = false;
  };
  std::vector<std::pair<uint32_t, Files>> found;
  auto entry = [&found](uint32_t seq) -> Files& {
    for (auto& item : found) {
      if (item.first == seq) return item.second;
    }
    found.emplace_back(seq, Files{});
    return found.back().second;
  };

  uint32_t max_seq = 0;
  for (const std::string& file : fs::list_dir(dir_)) {
    uint32_t seq = 0;
    std::string ext;
    if (!parse_name(file, seq, ext)) continue;
    Files& f = entry(seq);
    if (ext == kExtMeta) f.meta = true;
    else if (ext == kExtDraft) f.draft = true;
    else if (ext == kExtAudio) f.audio = true;
    else if (ext == kExtTemp) f.temp = true;
    else continue;
    max_seq = std::max(max_seq, seq);
  }
  if (max_seq + 1 > next_seq_) next_seq_ = max_seq + 1;

  for (auto& [seq, f] : found) {
    // Una bozza senza scheda è una riscrittura interrotta dopo aver tolto la vecchia: vale la bozza.
    if (f.draft) {
      if (f.meta) {
        fs::remove_file(name(seq, kExtDraft));
      } else if (fs::rename_file(name(seq, kExtDraft), meta_path(seq))) {
        f.meta = true;
      }
    }

    NoteMeta meta;
    if (!f.meta || !load(seq, meta)) {
      // Audio senza una scheda leggibile: non si sa quando è stato registrato. Tra gli scarti.
      if (f.audio || f.temp) {
        quarantine(seq, "scheda mancante");
        ++recovery_.quarantined;
      } else {
        fs::remove_file(meta_path(seq));
        ++recovery_.dropped;
      }
      continue;
    }

    if (meta.state == NoteState::Ready && f.audio) {
      if (f.temp) fs::remove_file(temp_path(seq));
      continue;
    }
    if (!f.audio && !f.temp) {  // scheda senza audio: nota già inviata, eliminata a metà
      fs::remove_file(meta_path(seq));
      ++recovery_.dropped;
      continue;
    }

    // Registrazione interrotta. L'audio c'è fino all'ultimo salvataggio: può avere ancora il nome
    // provvisorio (manca l'intestazione definitiva) oppure quello finale (mancava solo la scheda).
    const bool from_temp = f.temp;
    if (from_temp && f.audio) fs::remove_file(audio_path(seq));
    const std::string source = from_temp ? temp_path(seq) : audio_path(seq);
    const long size = fs::file_size(source);
    if (size < long(kWavHeaderSize + min_recover_bytes)) {
      discard(seq);
      ++recovery_.dropped;
      continue;
    }
    std::FILE* file = std::fopen(source.c_str(), "r+b");
    uint8_t header[kWavHeaderSize];
    WavInfo info;
    bool ok = file && std::fread(header, 1, sizeof(header), file) == sizeof(header) &&
              wav_parse_header(header, sizeof(header), info);
    if (ok) {
      const uint32_t frame = uint32_t(info.channels) * (info.bits / 8);
      uint32_t data_bytes = uint32_t(size) - uint32_t(kWavHeaderSize);
      data_bytes -= data_bytes % frame;
      wav_write_header(header, info.sample_rate, info.channels, info.bits, data_bytes);
      ok = std::fseek(file, 0, SEEK_SET) == 0 &&
           std::fwrite(header, 1, sizeof(header), file) == sizeof(header) && fs::sync_file(file);
      meta.duration_ms = wav_duration_ms(data_bytes, info.sample_rate, info.channels, info.bits);
    }
    if (file) std::fclose(file);
    if (!ok) {
      quarantine(seq, "intestazione illeggibile");
      ++recovery_.quarantined;
      continue;
    }
    meta.recovered = true;
    bool saved;
    if (from_temp) {
      saved = commit(meta);
    } else {
      meta.bytes = uint32_t(size);
      meta.state = NoteState::Ready;
      saved = save(meta);
    }
    if (saved) {
      ++recovery_.recovered;
    } else {
      quarantine(seq, "recupero non riuscito");
      ++recovery_.quarantined;
    }
  }
}

}  // namespace qk
