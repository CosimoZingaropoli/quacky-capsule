#include <cstring>

#include "qk/battery.h"
#include "qk/dsp.h"
#include "qk/gesture.h"
#include "qk/signals.h"
#include "qk/timeutil.h"
#include "qk/util.h"
#include "qk/uuid.h"
#include "qk/wav.h"
#include "qk_test.h"

using namespace qk;

TEST(base64_andata_e_ritorno) {
  const uint8_t data[] = {0x00, 0xFF, 0x10, 0x80, 0x7F};
  for (size_t len = 0; len <= sizeof(data); ++len) {
    std::vector<uint8_t> back;
    CHECK(base64_decode(base64_encode(data, len), back));
    CHECK_EQ(back.size(), len);
    CHECK(std::memcmp(back.data(), data, len) == 0);
  }
  CHECK_EQ(base64_encode(reinterpret_cast<const uint8_t*>("quack"), 5), std::string("cXVhY2s="));
  std::vector<uint8_t> out;
  CHECK(base64_decode("cXVhY2s", out));  // senza riempimento
  CHECK_EQ(out.size(), size_t(5));
  CHECK(!base64_decode("cXVh*2s=", out));
  CHECK(!base64_decode("c", out));
}

TEST(esadecimale) {
  const uint8_t data[] = {0xDE, 0xAD, 0xBE, 0xEF};
  CHECK_EQ(hex_encode(data, 4), std::string("deadbeef"));
  std::vector<uint8_t> out;
  CHECK(hex_decode("DEADbeef", out));
  CHECK(out.size() == 4 && out[0] == 0xDE && out[3] == 0xEF);
  CHECK(!hex_decode("abc", out));
  CHECK(!hex_decode("zz", out));
  CHECK(iequals("N0000001.WAV", "n0000001.wav"));
  CHECK(!iequals("a", "ab"));
}

TEST(date_e_ore) {
  Civil c{2026, 11, 13, 12, 34, 56};
  CHECK_EQ(civil_to_unix(c), int64_t(1794573296));
  const Civil back = unix_to_civil(1794573296);
  CHECK(back.year == 2026 && back.month == 11 && back.day == 13);
  CHECK(back.hour == 12 && back.minute == 34 && back.second == 56);
  CHECK_EQ(weekday_of(1794573296), 5);  // venerdì
  CHECK_EQ(iso8601_utc(1794573296), std::string("2026-11-13T12:34:56Z"));
  CHECK_EQ(iso8601_utc(0), std::string("1970-01-01T00:00:00Z"));
  CHECK_EQ(civil_to_unix(Civil{2026, 1, 1, 0, 0, 0}), kMinPlausibleUnix);
  // 29 febbraio di un anno bisestile, e ritorno.
  CHECK_EQ(iso8601_utc(civil_to_unix(Civil{2028, 2, 29, 23, 59, 59})), std::string("2028-02-29T23:59:59Z"));
  CHECK(!civil_is_valid(Civil{2027, 2, 29, 0, 0, 0}));
  CHECK(!civil_is_valid(Civil{2026, 13, 1, 0, 0, 0}));
}

TEST(lettura_iso8601) {
  int64_t t = 0;
  CHECK(parse_iso8601("2026-11-13T12:34:56Z", t));
  CHECK_EQ(t, int64_t(1794573296));
  CHECK(parse_iso8601("2026-11-13T13:34:56.123+01:00", t));  // l'ora del server Supabase ha i decimali
  CHECK_EQ(t, int64_t(1794573296));
  CHECK(parse_iso8601("2026-11-13T12:34:56.789Z", t));
  CHECK_EQ(t, int64_t(1794573296));
  CHECK(parse_iso8601("2026-11-13T07:34:56-0500", t));
  CHECK_EQ(t, int64_t(1794573296));
  CHECK(!parse_iso8601("2026-11-13T12:34:56", t));  // senza fuso non si sa che ora è
  CHECK(!parse_iso8601("2026-13-13T12:34:56Z", t));
  CHECK(!parse_iso8601("ieri", t));
  CHECK(!parse_iso8601("2026-11-13T12:34:56Zx", t));
}

TEST(numeri_bcd) {
  CHECK_EQ(int(to_bcd(59)), 0x59);
  CHECK_EQ(from_bcd(0x23), 23);
  CHECK(bcd_is_valid(0x59));
  CHECK(!bcd_is_valid(0x5A));
  for (int v = 0; v < 100; ++v) CHECK_EQ(from_bcd(to_bcd(v)), v);
}

TEST(intestazione_wav) {
  uint8_t h[kWavHeaderSize];
  wav_write_header(h, 16000, 1, 16, 32000);
  CHECK(std::memcmp(h, "RIFF", 4) == 0);
  CHECK(std::memcmp(h + 8, "WAVEfmt ", 8) == 0);
  CHECK(std::memcmp(h + 36, "data", 4) == 0);
  CHECK_EQ(int(h[4] | (h[5] << 8) | (h[6] << 16)), 36 + 32000);
  WavInfo info;
  CHECK(wav_parse_header(h, sizeof(h), info));
  CHECK_EQ(info.sample_rate, uint32_t(16000));
  CHECK_EQ(int(info.channels), 1);
  CHECK_EQ(int(info.bits), 16);
  CHECK_EQ(info.data_bytes, uint32_t(32000));
  CHECK_EQ(wav_duration_ms(32000, 16000, 1, 16), uint32_t(1000));
  h[0] = 'X';
  CHECK(!wav_parse_header(h, sizeof(h), info));
  // Cinque minuti restano sotto i 10 MB accettati dal server.
  CHECK(kWavHeaderSize + 300u * 16000u * 2u < 10u * 1024u * 1024u);
}

TEST(audio_senza_continua) {
  AudioProcessor p(16000, 16);  // guadagno 1
  std::vector<int16_t> buf(16000, 1000);  // un secondo di valore costante: solo componente continua
  p.process(buf.data(), buf.size());
  CHECK(buf.front() > 900);            // all'inizio passa
  CHECK(buf.back() > -5 && buf.back() < 5);  // poi sparisce
  CHECK_EQ(p.clipped(), uint32_t(0));
}

TEST(audio_guadagno_e_saturazione) {
  AudioProcessor p(16000, 128, 20);  // 8x
  std::vector<int16_t> buf(1600);
  // Onda quadra a 1 kHz, ampiezza 1000: dopo 8x resta sotto il fondo scala.
  for (size_t i = 0; i < buf.size(); ++i) buf[i] = (i / 8) % 2 ? 1000 : -1000;
  p.process(buf.data(), buf.size());
  CHECK(p.peak() > 7000 && p.peak() < 17000);
  CHECK_EQ(p.clipped(), uint32_t(0));
  CHECK(p.rms() > 5000);

  AudioProcessor loud(16000, 128, 20);
  for (size_t i = 0; i < buf.size(); ++i) buf[i] = (i / 8) % 2 ? 20000 : -20000;
  loud.process(buf.data(), buf.size());
  CHECK(loud.clipped() > 0);
  CHECK_EQ(int(loud.peak()), 32768);
  for (int16_t v : buf) CHECK(v == 32767 || v == -32768 || (v > -32768 && v < 32767));

  const int16_t quiet[4] = {3, -4, 3, -4};
  const Level level = measure_level(quiet, 4);
  CHECK_EQ(int(level.peak), 4);
  CHECK_EQ(int(level.rms), 3);
}

TEST(batteria) {
  CHECK_EQ(battery_percent(4250), 100);
  CHECK_EQ(battery_percent(4200), 100);
  CHECK_EQ(battery_percent(3300), 0);
  CHECK_EQ(battery_percent(3000), 0);
  int last = 101;
  for (int mv = 4300; mv >= 3200; mv -= 10) {
    const int pct = battery_percent(mv);
    CHECK(pct <= last && pct >= 0 && pct <= 100);
    last = pct;
  }
  CHECK(battery_level(3900) == BatteryLevel::Ok);
  CHECK(battery_level(3550) == BatteryLevel::Low);
  CHECK(battery_level(3300) == BatteryLevel::Critical);
  CHECK(battery_level(200) == BatteryLevel::Ok);  // lettura assurda: non blocca la registrazione
}

TEST(identificativo_uuid) {
  uint8_t rnd[16];
  for (int i = 0; i < 16; ++i) rnd[i] = uint8_t(i * 17);
  const std::string id = uuid_v4(rnd);
  CHECK_EQ(id.size(), size_t(36));
  CHECK(uuid_is_valid(id));
  CHECK_EQ(id[14], '4');
  CHECK(id[19] == '8' || id[19] == '9' || id[19] == 'a' || id[19] == 'b');
  CHECK(!uuid_is_valid("non-un-uuid"));
  CHECK(!uuid_is_valid("3F2A0000-0000-4000-8000-000000000000"));  // maiuscole: il server le rifiuta
}

TEST(pressione_di_avvio) {
  StartDetector d(600);
  d.begin(1000, 300);  // all'accensione il tasto è già premuto da 300 ms
  CHECK(d.update(true, 1100) == StartDetector::State::Pending);
  CHECK(d.update(true, 1300) == StartDetector::State::Started);

  StartDetector tap(600);
  tap.begin(0, 300);
  CHECK(tap.update(true, 100) == StartDetector::State::Pending);
  CHECK(tap.update(false, 150) == StartDetector::State::Aborted);  // urto in borsa: niente
  CHECK(tap.update(true, 2000) == StartDetector::State::Aborted);
}

TEST(registrazione_a_interruttore) {
  RecordingRules rules;
  RecordingControl c(rules);
  c.begin(0);
  CHECK(c.update(true, 200) == RecordingControl::Decision::Continue);
  CHECK(c.update(false, 400) == RecordingControl::Decision::Continue);  // rilascio subito dopo il bip
  CHECK(c.latched_toggle());
  CHECK(c.update(false, 20000) == RecordingControl::Decision::Continue);
  CHECK(c.update(true, 20100) == RecordingControl::Decision::Save);  // seconda pressione: ferma
  CHECK(c.reason() == StopReason::Button);
}

TEST(registrazione_a_pressione) {
  RecordingRules rules;
  RecordingControl c(rules);
  c.begin(0);
  CHECK(c.update(true, 1000) == RecordingControl::Decision::Continue);
  CHECK(c.update(true, 8000) == RecordingControl::Decision::Continue);
  CHECK(c.update(false, 8050) == RecordingControl::Decision::Save);  // tenuto premuto: ferma al rilascio
}

TEST(registrazione_annullata_e_durata_massima) {
  RecordingRules rules;
  RecordingControl quick(rules);
  quick.begin(0);
  CHECK(quick.update(false, 300) == RecordingControl::Decision::Continue);
  CHECK(quick.update(true, 900) == RecordingControl::Decision::Cancel);  // ripensamento entro 1,2 s

  RecordingControl longer(rules);
  longer.begin(0);
  longer.update(false, 300);
  CHECK(longer.update(false, 299999) == RecordingControl::Decision::Continue);
  CHECK(longer.update(false, 300000) == RecordingControl::Decision::Save);
  CHECK(longer.reason() == StopReason::MaxDuration);

  rules.mode = ButtonMode::Hold;
  RecordingControl hold(rules);
  hold.begin(0);
  CHECK(hold.update(false, 500) == RecordingControl::Decision::Cancel);  // a pressione, rilasciato subito

  rules.mode = ButtonMode::Toggle;
  RecordingControl toggle(rules);
  toggle.begin(0);
  CHECK(toggle.update(true, 5000) == RecordingControl::Decision::Continue);
  CHECK(toggle.update(false, 6000) == RecordingControl::Decision::Continue);  // anche tenendo a lungo
  CHECK(toggle.update(true, 9000) == RecordingControl::Decision::Save);
}

TEST(segnali) {
  for (int i = 0; i <= int(Signal::Reminder); ++i) {
    const SignalPattern& p = signal_pattern(Signal(i));
    CHECK(p.count >= 1);
    CHECK(p.loop_from < int(p.count));
    for (size_t s = 0; s < p.count; ++s) CHECK(p.steps[s].ms > 0);
  }
  // Durante la registrazione il bip non si ripete: resta solo il rosso.
  const SignalPattern& rec = signal_pattern(Signal::RecordStart);
  CHECK(rec.steps[0].tone_hz > 0);
  CHECK_EQ(int(rec.loop_from), 1);
  CHECK_EQ(int(rec.steps[1].tone_hz), 0);
  CHECK(signal_from_name("trova") == Signal::Find);
  CHECK(signal_from_name("boh") == Signal::None);
  // Il promemoria dell'agenda suona una volta sola e si prova dall'app con il suo nome.
  CHECK(signal_from_name("promemoria") == Signal::Reminder);
  CHECK_EQ(int(signal_pattern(Signal::Reminder).loop_from), -1);
  CHECK(signal_pattern(Signal::Reminder).steps[0].tone_hz > 0);
}
