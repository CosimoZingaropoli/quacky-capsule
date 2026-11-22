#include "qk/signals.h"

namespace qk {

namespace {

// Il cicalino della Capsule rende meglio tra 2,5 e 4 kHz.
constexpr uint16_t kLow = 2000;
constexpr uint16_t kMid = 3000;
constexpr uint16_t kHigh = 4000;

const SignalStep kNone[] = {{0, 0, 0, 1, 0}};
const SignalStep kRecordStart[] = {{255, 0, 0, 90, kHigh}, {255, 0, 0, 1000, 0}};
const SignalStep kRecordSaved[] = {
    {0, 255, 0, 80, kMid}, {0, 255, 0, 70, 0}, {0, 255, 0, 80, kHigh}, {0, 255, 0, 700, 0}};
const SignalStep kRecordCancelled[] = {{255, 180, 0, 220, kLow}, {255, 180, 0, 300, 0}};
const SignalStep kError[] = {
    {255, 90, 0, 150, kLow}, {0, 0, 0, 120, 0}, {255, 90, 0, 150, kLow},
    {0, 0, 0, 120, 0},       {255, 90, 0, 150, kLow}, {0, 0, 0, 200, 0}};
const SignalStep kLowBattery[] = {
    {255, 90, 0, 60, kMid}, {0, 0, 0, 100, 0}, {255, 90, 0, 60, kMid},
    {0, 0, 0, 100, 0},      {255, 90, 0, 60, kMid}, {255, 90, 0, 500, 0}};
const SignalStep kNotPaired[] = {
    {160, 0, 255, 200, 0}, {0, 0, 0, 150, 0}, {160, 0, 255, 200, 0}, {0, 0, 0, 150, 0}};
const SignalStep kSyncStart[] = {{0, 0, 255, 150, 0}, {0, 0, 0, 350, 0}};
const SignalStep kSyncDone[] = {{0, 255, 0, 300, 0}};
const SignalStep kSyncFailed[] = {{0, 0, 0, 1, 0}};
const SignalStep kPairingOpen[] = {{0, 140, 255, 400, 0}, {0, 30, 60, 400, 0}, {0, 0, 0, 1200, 0}};
const SignalStep kConfirmRequest[] = {
    {255, 255, 255, 120, kHigh}, {0, 0, 0, 120, 0}, {255, 255, 255, 120, 0}, {0, 0, 0, 120, 0},
    {255, 255, 255, 120, 0},     {0, 0, 0, 120, 0}, {255, 255, 255, 120, 0}, {0, 0, 0, 120, 0}};
const SignalStep kConfirmDone[] = {
    {0, 255, 0, 70, kHigh}, {0, 255, 0, 60, 0}, {0, 255, 0, 70, kHigh}, {0, 255, 0, 500, 0}};
const SignalStep kUpdating[] = {{160, 0, 255, 300, 0}, {0, 0, 255, 300, 0}};
const SignalStep kFind[] = {
    {255, 255, 0, 150, kHigh}, {0, 0, 0, 100, 0}, {255, 255, 0, 150, kMid},  {0, 0, 0, 100, 0},
    {255, 255, 0, 150, kHigh}, {0, 0, 0, 100, 0}, {255, 255, 0, 150, kMid},  {0, 0, 0, 100, 0},
    {255, 255, 0, 150, kHigh}, {0, 0, 0, 100, 0}, {255, 255, 0, 150, kMid},  {0, 0, 0, 400, 0}};
const SignalStep kHello[] = {{255, 255, 255, 120, 0}};
// Un avviso dell'agenda: tre coppie di bip, diverse da ogni altro segnale, con la luce gialla.
const SignalStep kReminder[] = {
    {255, 200, 0, 110, kMid}, {0, 0, 0, 70, 0}, {255, 200, 0, 110, kHigh}, {0, 0, 0, 450, 0},
    {255, 200, 0, 110, kMid}, {0, 0, 0, 70, 0}, {255, 200, 0, 110, kHigh}, {0, 0, 0, 450, 0},
    {255, 200, 0, 110, kMid}, {0, 0, 0, 70, 0}, {255, 200, 0, 110, kHigh}, {255, 200, 0, 900, 0}};

#define QK_PATTERN(steps, loop_from) {steps, sizeof(steps) / sizeof(steps[0]), loop_from}

}  // namespace

const SignalPattern& signal_pattern(Signal signal) {
  static const SignalPattern none = QK_PATTERN(kNone, -1);
  static const SignalPattern record_start = QK_PATTERN(kRecordStart, 1);
  static const SignalPattern record_saved = QK_PATTERN(kRecordSaved, -1);
  static const SignalPattern record_cancelled = QK_PATTERN(kRecordCancelled, -1);
  static const SignalPattern error = QK_PATTERN(kError, -1);
  static const SignalPattern low_battery = QK_PATTERN(kLowBattery, -1);
  static const SignalPattern not_paired = QK_PATTERN(kNotPaired, -1);
  static const SignalPattern sync_start = QK_PATTERN(kSyncStart, 0);
  static const SignalPattern sync_done = QK_PATTERN(kSyncDone, -1);
  static const SignalPattern sync_failed = QK_PATTERN(kSyncFailed, -1);
  static const SignalPattern pairing_open = QK_PATTERN(kPairingOpen, 0);
  static const SignalPattern confirm_request = QK_PATTERN(kConfirmRequest, 2);
  static const SignalPattern confirm_done = QK_PATTERN(kConfirmDone, -1);
  static const SignalPattern updating = QK_PATTERN(kUpdating, 0);
  static const SignalPattern find = QK_PATTERN(kFind, -1);
  static const SignalPattern hello = QK_PATTERN(kHello, -1);
  static const SignalPattern reminder = QK_PATTERN(kReminder, -1);

  switch (signal) {
    case Signal::RecordStart: return record_start;
    case Signal::RecordSaved: return record_saved;
    case Signal::RecordCancelled: return record_cancelled;
    case Signal::Error: return error;
    case Signal::LowBattery: return low_battery;
    case Signal::NotPaired: return not_paired;
    case Signal::SyncStart: return sync_start;
    case Signal::SyncDone: return sync_done;
    case Signal::SyncFailed: return sync_failed;
    case Signal::PairingOpen: return pairing_open;
    case Signal::ConfirmRequest: return confirm_request;
    case Signal::ConfirmDone: return confirm_done;
    case Signal::Updating: return updating;
    case Signal::Find: return find;
    case Signal::Hello: return hello;
    case Signal::Reminder: return reminder;
    case Signal::None: break;
  }
  return none;
}

Signal signal_from_name(std::string_view name) {
  if (name == "trova") return Signal::Find;
  if (name == "inizio") return Signal::RecordStart;
  if (name == "salvata") return Signal::RecordSaved;
  if (name == "annullata") return Signal::RecordCancelled;
  if (name == "errore") return Signal::Error;
  if (name == "batteria") return Signal::LowBattery;
  if (name == "non_collegata") return Signal::NotPaired;
  if (name == "invio") return Signal::SyncStart;
  if (name == "conferma") return Signal::ConfirmRequest;
  if (name == "promemoria") return Signal::Reminder;
  return Signal::None;
}

}  // namespace qk
