// WiFi come client: la radio si accende solo per il tempo dell'invio.
// L'ESP32-S3 vede solo le reti a 2,4 GHz (l'hotspot del telefono va impostato così).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "qk/config.h"
#include "qk/json.h"

namespace qk::wifi {

struct Result {
  bool ok = false;
  std::string error;  // rete_non_trovata, password_errata, nessun_indirizzo, tempo_scaduto, errore_radio
  std::string ssid;
  int rssi = 0;
};

// Reti visibili, dalla più forte: [{"ssid","rssi","sicura"}]. Null se la ricerca fallisce.
json::Ptr scan(std::string& error);

// Si collega a una rete precisa (prova dall'app) e ottiene un indirizzo.
Result connect(const WifiNetwork& network, uint32_t timeout_ms = 12000);

// Cerca le reti e si collega alla più forte tra quelle salvate.
Result connect_best(const std::vector<WifiNetwork>& networks, uint32_t timeout_ms = 12000);

// Spegne la radio.
void disconnect();

bool connected();

}  // namespace qk::wifi
