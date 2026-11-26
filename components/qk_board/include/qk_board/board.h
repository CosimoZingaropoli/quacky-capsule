// L'hardware della M5Stack Capsule v1.1 (StampS3A, ESP32-S3FN8) visto dal firmware.
//
// Collegamenti verificati sui sorgenti di M5Unified 0.3.0 e sulla documentazione M5Stack
// (https://docs.m5stack.com/en/core/Capsule_v1.1). Per portare Quacky su un'altra scheda basta
// riscrivere questo componente.
//
// Alimentazione, in breve:
//   - a batteria la scheda si accende quando si preme il tasto o quando scatta l'orologio (BM8563);
//     resta accesa solo finché il firmware tiene alto HOLD; con HOLD basso si spegne del tutto
//     (circa 35 µA) e l'orologio continua a contare;
//   - con la USB collegata resta sempre accesa, qualunque cosa faccia HOLD;
//   - un riavvio a batteria equivale a spegnersi: durante il reset HOLD cade.
#pragma once

#include <cstddef>
#include <cstdint>

#include "driver/gpio.h"

namespace qk::board {

namespace pin {
constexpr gpio_num_t kHold = GPIO_NUM_46;      // tiene accesa la scheda
constexpr gpio_num_t kButton = GPIO_NUM_42;    // tasto WAKE (la papera), attivo basso
constexpr gpio_num_t kI2cScl = GPIO_NUM_10;    // orologio BM8563 (0x51) e IMU BMI270 (0x69)
constexpr gpio_num_t kI2cSda = GPIO_NUM_8;
constexpr gpio_num_t kSdClk = GPIO_NUM_14;     // microSD in SPI
constexpr gpio_num_t kSdMosi = GPIO_NUM_12;
constexpr gpio_num_t kSdMiso = GPIO_NUM_39;
constexpr gpio_num_t kSdCs = GPIO_NUM_11;
constexpr gpio_num_t kMicClock = GPIO_NUM_40;  // microfono PDM SPM1423
constexpr gpio_num_t kMicData = GPIO_NUM_41;
constexpr gpio_num_t kBuzzer = GPIO_NUM_2;     // cicalino passivo
constexpr gpio_num_t kInfrared = GPIO_NUM_4;   // LED infrarosso, non usato: tenuto spento
constexpr gpio_num_t kLedData = GPIO_NUM_21;   // LED RGB WS2812 dello StampS3A
constexpr gpio_num_t kLedPower = GPIO_NUM_38;  // interruttore dell'alimentazione del LED (solo StampS3A)
constexpr gpio_num_t kBattery = GPIO_NUM_6;    // tensione della batteria divisa per due (ADC1 canale 5)
}  // namespace pin

// ------------------------------------------------------------------ alimentazione
namespace power {
// Da chiamare per prima cosa: tiene accesa la scheda e mette a riposo i pin non usati.
void early_init();
void hold(bool on);
bool is_held();
// Un computer (o un telefono) è collegato alla USB. Un semplice caricatore non si vede.
bool usb_host_connected();
// Spegnimento definitivo. Ritorna solo se la scheda è alimentata dalla USB.
void cut();
}  // namespace power

// ------------------------------------------------------------------ tasto
namespace button {
void init();
// Vero se il tasto è premuto in questo istante, senza filtro: i rimbalzi del contatto li toglie
// chi legge (vedi ButtonMonitor nel firmware).
bool raw_pressed();
}  // namespace button

// ------------------------------------------------------------------ orologio BM8563
namespace rtc {
struct WakeFlags {
  bool timer = false;
  bool alarm = false;
};
bool init();
bool available();
// Legge i motivi di risveglio e libera la linea che accende la scheda (va fatto a ogni avvio:
// finché resta attiva la scheda non può spegnersi).
bool read_and_clear_wake(WakeFlags& flags);
// Solo lettura: serve in carica, dove la scheda resta accesa comunque.
bool peek_wake(WakeFlags& flags);
// lost = l'orologio ha perso il conto (batteria completamente scarica): l'ora non vale.
bool get(int64_t& unix_s, bool& lost);
bool set(int64_t unix_s);
// Programma il prossimo risveglio. Fino a 255 secondi è preciso al secondo, fino a 4 ore al
// minuto, oltre usa l'allarme (ora e minuto).
bool wake_in(uint32_t seconds);
bool cancel_wake();
}  // namespace rtc

// ------------------------------------------------------------------ LED e cicalino
namespace led {
void init();
// level: 0 spento .. 3 forte. Colore a piena scala; lo spegnimento toglie anche l'alimentazione.
void set(uint8_t r, uint8_t g, uint8_t b, uint8_t level);
void off();
}  // namespace led

namespace buzzer {
void init();
// volume: 0 muto .. 3 forte. hz = 0 ferma il suono.
void tone(uint16_t hz, uint8_t volume);
void stop();
}  // namespace buzzer

// ------------------------------------------------------------------ batteria
namespace battery {
void init();
// Tensione in millivolt (media di più letture), oppure -1 se la misura fallisce.
int read_mv();
}  // namespace battery

// ------------------------------------------------------------------ microfono
namespace mic {
constexpr uint32_t kSampleRate = 16000;
bool start(bool left_slot);
void stop();
bool running();
// Legge campioni a 16 bit; restituisce quanti ne ha letti (0 allo scadere del tempo).
size_t read(int16_t* samples, size_t max_samples, uint32_t timeout_ms);
}  // namespace mic

// ------------------------------------------------------------------ microSD
// Le note stanno sulla microSD. Se manca, nella memoria interna: la partizione "riserva", circa
// 2,8 MB, cioè un minuto e mezzo di audio. La scelta si fa al montaggio: una microSD inserita con
// la scheda accesa vale dal montaggio successivo, e le note rimaste nella memoria interna partono
// solo quando la microSD non c'è.
namespace storage {
constexpr const char* kMountPoint = "/sd";
bool mount();
void unmount();
bool mounted();
// Vero se le note stanno nella memoria interna.
bool internal();
// Spazio totale e libero in byte.
bool info(uint64_t& total, uint64_t& free_bytes);
}  // namespace storage

}  // namespace qk::board
