# Collegamenti e pin della Capsule

Sulla M5Stack Capsule v1.1 non c'è niente da saldare: microfono, microSD, orologio, batteria, cicalino e tasto sono già collegati allo StampS3A (ESP32-S3FN8, 8 MB di flash). Questa pagina dice dove sta ogni cosa, come la usa il firmware e cosa cambiare per portarlo su un'altra scheda. I valori sono in [components/qk_board/include/qk_board/board.h](../components/qk_board/include/qk_board/board.h); vengono dalla documentazione M5Stack e dai sorgenti di M5Unified 0.3.0, e vanno ancora confermati sulla scheda alla prima accensione.

## Schema

```
                         ┌──────────────────────────────┐
  Tasto a papera ── G42 ─┤                              ├─ G40 ── Microfono PDM (clock)
  HOLD ──────────── G46 ─┤                              ├─ G41 ── Microfono PDM (dati)
  Batteria ÷2 ───── G6 ──┤          ESP32-S3            ├─ G14 ── microSD SPI CLK
  Cicalino ──────── G2 ──┤          StampS3A            ├─ G12 ── microSD SPI MOSI
  LED RGB (dati) ── G21 ─┤                              ├─ G39 ── microSD SPI MISO
  LED RGB (alim.) ─ G38 ─┤                              ├─ G11 ── microSD SPI CS
  LED infrarosso ── G4 ──┤                              ├─ G10 ── I2C SCL ┐ orologio BM8563 (0x51)
                         │                              ├─ G8 ─── I2C SDA ┘ e IMU BMI270 (0x69)
                         └──────────────────────────────┘
```

## Tabella

| Pin | Cosa | Note |
|---|---|---|
| G42 | Tasto WAKE (la papera) | Attivo basso. È anche il tasto che accende la scheda: premuto, la alimenta da solo. Non è un pin RTC, quindi non sveglia dal sonno profondo |
| G46 | HOLD | Alto: la scheda resta accesa a batteria. Basso: a batteria si spegne. È così che la Capsule si spegne da sola |
| G6 | Tensione della batteria | Divisa per due, ADC1 canale 5 |
| G2 | Cicalino | Passivo: il tono lo fa il firmware |
| G21 | LED RGB WS2812 dello Stamp | Il LED di stato, visibile dalla finestrella della scocca |
| G38 | Alimentazione del LED | Solo StampS3A: senza alzarlo il LED resta spento (M5Unified 0.3.0 non lo fa) |
| G4 | LED infrarosso | Non usato: tenuto spento |
| G40, G41 | Microfono PDM SPM1423 | Clock e dati. 16 kHz mono; se risulta muto, il canale si cambia con `microfono_sinistro=1` |
| G14, G12, G39, G11 | microSD in SPI | CLK, MOSI, MISO, CS. FAT32, nomi 8.3, cartella `QUACKY` |
| G10, G8 | I2C interno | SCL e SDA. Orologio BM8563 all'indirizzo 0x51 (tiene l'ora a scheda spenta e la risveglia), IMU BMI270 a 0x69 (non usata) |

## Alimentazione

- A batteria la scheda è accesa solo finché G46 è alto. Il firmware lo alza appena parte e lo abbassa quando ha finito: la scheda si spegne davvero (circa 35 µA secondo M5Stack).
- Si riaccende in tre modi: la papera premuta, l'orologio BM8563 (timer o allarme), la corrente sulla USB.
- Un reset a batteria spegne la scheda: per "riavviarsi" il firmware programma l'orologio a due secondi e poi si riavvia.
- Se dopo mezzo secondo con G46 basso la scheda è ancora accesa, è alimentata dalla USB: non c'è un pin che lo dica.

## Su un'altra scheda

Tutto ciò che conosce i pin sta in `components/qk_board`. Per un'altra scheda con ESP32-S3 servono: un tasto, una microSD, un microfono PDM o I2S, un modo per spegnersi davvero (o, in mancanza, il sonno profondo) e possibilmente un orologio esterno con allarme. Il resto del firmware non cambia.
