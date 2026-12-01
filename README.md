# Quacky Capsule: il firmware

Il programma della Capsule di [Quacky](https://quacky.eu), il diario di pasti e sintomi che si tiene a voce. La Capsule è un piccolo tasto a forma di papera da tenere in tasca o nello zaino: si tiene premuta finché fa bip, si racconta, si lascia. La nota resta sulla microSD (o, se manca, nella memoria interna) e parte da sola verso il server appena la Capsule trova il WiFi di casa. L'app la configura via Bluetooth o con il cavo USB.

Gira su una [M5Stack Capsule](https://docs.m5stack.com/en/core/M5Capsule) v1.1 (ESP32-S3), con ESP-IDF 6.1 e PlatformIO.

> **In English.** Firmware for the Quacky Capsule, a one-button voice recorder built on the M5Stack Capsule (ESP32-S3, ESP-IDF 6.1). It records voice notes to microSD (or to internal flash when there is no card), uploads them over WiFi to the Quacky server and is configured by the app over Bluetooth LE or USB with an encrypted, button-confirmed session. Code identifiers are in English; comments and docs are in Italian.

## A che punto è

Il firmware compila senza avvisi e supera tutte le prove sul PC (logica, protocollo, cifratura). **La prima accensione su una Capsule vera è del 26 novembre 2026**: diagnosi, luce e cicalino, note registrate nella memoria interna e (dal 1° dicembre) sulla microSD, WiFi, collegamento all'account e invio delle note fino al diario funzionano, anche a batteria: accesa dalla papera, la nota arriva al server in una dozzina di secondi e poi la Capsule si spegne da sola. Restano da provare il Bluetooth con l'app, il risveglio a tempo, gli avvisi dell'agenda e l'autonomia: l'elenco è in [docs/firmware.md](docs/firmware.md#prima-accensione-cosa-controllare). Segnalazioni e correzioni sono benvenute: vedi [CONTRIBUTING.md](CONTRIBUTING.md).

## Cosa fa

| Gesto | Cosa succede |
|---|---|
| Tenere premuta la papera finché fa bip (poco più di mezzo secondo) | Inizia la nota: LED rosso |
| Lasciarla subito dopo il bip, poi premere di nuovo | Si ferma alla seconda pressione |
| Continuare a tenerla premuta mentre si parla | Si ferma al rilascio |
| Fermarla entro 1,2 secondi dal bip | Ripensamento: la nota si annulla |
| Un tocco breve | Niente: un urto in borsa non registra |
| Metterla in carica | Per 10 minuti l'app può configurarla (LED azzurro che pulsa) |

- **Quasi sempre spenta.** Si accende per la papera, per l'orologio (un invio da riprovare, il contatto giornaliero, un avviso dell'agenda) e quando è in carica; finito il lavoro si spegne da sola.
- **Le note non si perdono.** WAV 16 kHz mono su microSD (senza, nella memoria interna: circa un minuto e mezzo di audio), scheda della nota scritta prima dell'audio, audio messo al sicuro ogni due secondi e recuperato se la corrente manca a metà. Si cancella solo dopo la conferma del server, con lo stesso identificativo a ogni tentativo.
- **Invio da sola.** Fino a cinque reti WiFi a 2,4 GHz; se non ne trova, riprova dopo 2, 5, 10, 20 e poi ogni 30 minuti.
- **Configurazione protetta.** Bluetooth solo in carica, sessione cifrata (ECDH P-256, HKDF-SHA256, AES-256-GCM) e la papera da premere per ogni modifica, anche via USB. Password del WiFi e token entrano e non escono più.
- **Avvisi dell'agenda.** Se la persona lo chiede, la Capsule suona i promemoria all'ora giusta.
- **Aggiornamenti senza cavo**, con verifica dell'impronta SHA-256 e ritorno al firmware precedente se quello nuovo non parte.

Tutti i dettagli, le scelte e le ragioni sono in [docs/firmware.md](docs/firmware.md); i protocolli con il server e con l'app in [docs/protocollo.md](docs/protocollo.md); i pin in [docs/collegamenti.md](docs/collegamenti.md).

## Cosa serve

- Una **M5Stack Capsule v1.1** (quella con lo StampS3A). Niente saldature: è tutto già sulla scheda.
- Meglio con una **microSD** formattata in FAT32 (fino a 32 GB lo è già). Senza, le note vanno nella memoria interna, che tiene circa un minuto e mezzo di audio in tutto: ogni nota si ferma da sola quando lo spazio sta per finire, e lo spazio si libera appena le note partono.
- Un cavo **USB-C che trasporti dati**, non solo ricarica.
- **Python** 3.10 o più recente.
- **Node** 22 o più recente, solo per le prove del client dell'app.
- Facoltativa: la **scocca** stampata in 3D, in [scocca/](scocca/README.md).

La prima compilazione scarica ESP-IDF 6.1 e il compilatore (circa 2 GB in `~/.platformio`) e dura qualche minuto.

## Compilare e caricare

Una volta sola, un ambiente Python per il progetto:

```bash
python -m venv .venv
source .venv/bin/activate        # su Windows: .venv\Scripts\activate
pip install platformio
```

Compilare:

```bash
pio run
```

Il risultato è `.pio/build/capsule/firmware.bin`. Se `pio` non parte, `python -m platformio run` fa lo stesso. Le versioni di piattaforma e framework sono fissate in [platformio.ini](platformio.ini); le opzioni di ESP-IDF in [sdkconfig.defaults](sdkconfig.defaults) (dopo averle cambiate va eliminato `sdkconfig.capsule`, che PlatformIO rigenera). La struttura è quella standard di ESP-IDF, quindi anche `idf.py build` dovrebbe funzionare, ma finora è stato compilato solo con PlatformIO.

Caricare, la prima volta con la Capsule **fuori dalla scocca** (la microSD, se c'è, inserita):

```bash
pio run -t upload
```

Se non trova la Capsule: staccare il cavo, tenere premuto il tastino G0 sullo Stamp, ricollegare il cavo, rilasciare e ripetere il comando. Poi staccare e ricollegare il cavo per farla ripartire.

## Provare senza Capsule

La logica portabile (`components/qk_core`: coda delle note, recupero, regole d'invio, protocollo, gesti, avvisi) si prova sul PC. Serve un compilatore C++17: `g++` o `clang++`, oppure Zig (`pip install ziglang`), che su Windows è il modo più semplice.

```bash
python test/host/run.py
```

Il client con cui l'app parla alla Capsule, contro un modello della Capsule con la crittografia vera:

```bash
npm test --prefix client
```

La prova incrociata tra i due usa la conversazione registrata in [test/vettori/sessione.json](test/vettori/sessione.json) (chiavi generate apposta per le prove). Va rigenerata solo se cambia il protocollo: `npm run vettori --prefix client`.

## Messa in servizio

Con la Capsule collegata al computer, lo strumento [strumenti/capsule.py](strumenti/capsule.py) parla con lei attraverso il cavo (serve `pyserial`, che c'è già nell'ambiente di PlatformIO).

```bash
python strumenti/capsule.py diagnosi
```

La diagnosi prova microSD, orologio, batteria, microfono e crittografia: mentre gira, parlare vicino alla Capsule. Poi la rete WiFi di casa (la password viene chiesta senza mostrarla, e la Capsule chiede di premere la papera):

```bash
python strumenti/capsule.py rete-aggiungi "NomeDellaRete"
```

Per l'hotspot del telefono, che di solito è spento, aggiungere `--senza-prova`. Infine il collegamento all'account e la prova di tutto il percorso:

```bash
python strumenti/capsule.py collega-account --supabase https://<progetto>.supabase.co --chiave <chiave pubblica>
python strumenti/capsule.py prova
```

`wifi.ok` e `server.ok` devono essere `true`. Tutti i comandi: `python strumenti/capsule.py --help`.

## Collegarla all'app

Lo stesso si fa dall'app di Quacky, nella sezione **Profilo, La tua Capsule**: con la Capsule in carica (luce azzurra che pulsa) si sceglie "Quacky-XXXX" nell'elenco delle Capsule vicine, si preme la papera quando la luce lampeggia di bianco, si aggiunge il WiFi e la si collega al diario. Funziona dall'app installata su Android e iPhone, con il Bluetooth del telefono, e dall'app web con Chrome su Android o sul computer (Web Bluetooth o Web Serial). Con l'app installata e un telefono vero non è ancora stato provato.

Il client che l'app usa è in [client/quacky-link.js](client/quacky-link.js): un file senza dipendenze, con i tipi, riusabile in qualunque app web; in un'app nativa basta un trasporto Bluetooth con la stessa forma, come spiega il [protocollo](docs/protocollo.md#per-chi-scrive-lapp).

## Usare un proprio server

La Capsule parla con il server con due sole chiamate HTTPS (inviare una nota, contatto periodico), descritte in [docs/protocollo.md](docs/protocollo.md#capsule-e-server). Indirizzo e token arrivano dall'app al collegamento: nel firmware non c'è nessun indirizzo fisso.

## Se qualcosa non va

| Problema | Cosa guardare |
|---|---|
| `Nessuna Capsule trovata` | Il cavo è di sola ricarica, oppure la Capsule non è partita: `capsule.py porte` elenca ciò che il computer vede |
| La Capsule non risponde ai comandi | `capsule.py registro` mostra i messaggi del firmware: staccare e ricollegare il cavo per vedere l'avvio |
| Tre bip e LED arancione quando si preme | Memoria piena (microSD o memoria interna) o microSD non in FAT32: `capsule.py stato` dice quale memoria usa (`memoria`) e quanto spazio resta |
| Un comando chiede la papera e il LED non lampeggia più | Sono passati i 30 secondi: rilanciare il comando e dare un **tocco breve** (tenerla premuta fa partire una nota) |
| `prova` risponde `ESP_ERR_HTTP_CONNECT` e il registro dice "No matching trusted root certificate" | Il certificato del server non si chiude su un'autorità del pacchetto di ESP-IDF: serve `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_CROSS_SIGNED_VERIFY`, già in [sdkconfig.defaults](sdkconfig.defaults) |
| Il server risponde ma le note restano in coda con "invio interrotto" | Pacchetti troppo grandi per la rete: `CONFIG_LWIP_TCP_MSS`, 536 in [sdkconfig.defaults](sdkconfig.defaults) |
| LED viola dopo la nota | Non è collegata a un account, o il collegamento è stato revocato |
| La nota non arriva | `capsule.py stato`: `invio.errore` dice perché; `capsule.py prova` rifà il percorso |
| Il microfono risulta muto | `capsule.py imposta microfono_sinistro=1`, poi di nuovo `diagnosi` |
| Voce troppo bassa o distorta | `capsule.py imposta guadagno=64` (più basso) o `guadagno=256` (più alto); si parte da 128 |
| Windows blocca la compilazione con "Un criterio di controllo dell'applicazione ha bloccato il file" | Capita la prima volta che parte uno strumento appena scaricato: ripetere il comando |
| Errori per percorsi troppo lunghi su Windows | Compilare da una cartella con un percorso corto, oppure `subst Q: <cartella>` |

## Com'è fatto

```
main/          il programma: attività, WiFi, Bluetooth, USB, aggiornamento
components/
  qk_core/     logica portabile, senza ESP-IDF: è quella che si prova sul PC
  qk_board/    l'hardware della Capsule: pin, alimentazione, orologio, LED, microfono, microSD
  cjson/       cJSON 1.7.19, con la sua licenza MIT
client/        quacky-link.js, il client per l'app, con le sue prove
strumenti/     capsule.py, messa in servizio e diagnosi via USB
test/          prove sul PC e vettori della prova incrociata
docs/          come funziona, protocolli, collegamenti
scocca/        i tre pezzi da stampare in 3D (STL e STEP)
```

Per portare il firmware su un'altra scheda con ESP32-S3 basta riscrivere `components/qk_board`: il resto non conosce i pin.

## Licenza e marchio

Il firmware è distribuito con licenza MIT ([LICENSE](LICENSE)); cJSON ha la sua licenza MIT in `components/cjson/LICENSE`. I file della scocca hanno la loro licenza in `scocca/`. Il nome Quacky e la papera non sono compresi nelle licenze: puoi costruire e modificare la tua Capsule, ma non venderla con quel nome.

I pin e il comportamento dell'alimentazione vengono dalla documentazione di M5Stack e dai sorgenti di M5Unified (MIT); nessun codice è stato copiato.
