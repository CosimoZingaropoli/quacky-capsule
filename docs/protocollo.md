# Protocolli della Capsule

Due conversazioni: la Capsule con il server (per inviare le note) e l'app con la Capsule (per configurarla). Il firmware è descritto in [firmware.md](firmware.md).

- [Capsule e server](#capsule-e-server)
- [App e Capsule](#app-e-capsule): [trasporti](#trasporti), [sessione cifrata](#sessione-cifrata-sul-bluetooth), [chi può dare ordini](#chi-può-dare-ordini), [comandi](#comandi), [avvisi](#avvisi-spontanei), [impostazioni](#impostazioni)
- [Per chi scrive l'app](#per-chi-scrive-lapp)

## Capsule e server

Una sola funzione, `dispositivo` (sorgente). La Capsule si presenta con il suo token: `Authorization: Bearer qk_` seguito da 48 cifre esadecimali. Il token nasce da `rpc('crea_dispositivo')`, chiamata dall'app; il server ne conserva solo l'impronta SHA-256.

### Inviare una nota

```
POST /functions/v1/dispositivo
Authorization: Bearer qk_...
Content-Type: audio/wav
X-Nota-Id: 3f2a8c1e-5b7d-4e9a-8c3f-1a2b3c4d5e6f
X-Eta-S: 5400
X-Registrata-Il: 2026-11-13T12:34:56Z
X-Durata-S: 31.25
X-Batteria: 82
X-Firmware: 0.1.0
X-In-Attesa: 2

<corpo: il file WAV, 16 kHz mono 16 bit, al massimo 10 MB>
```

| Intestazione | Obbligatoria | Significato |
|---|---|---|
| `Content-Type` | Sì | `audio/wav` (il server accetta anche webm, ogg, mpeg, mp4) |
| `X-Nota-Id` | No | UUID versione 4, in minuscolo, generato dalla Capsule alla registrazione. Diventa l'id della nota. Se la nota esiste già, il server risponde 200 con `"gia_ricevuta": true` e non crea nulla: la Capsule può riprovare senza creare doppioni |
| `X-Eta-S` | No | Secondi passati dalla registrazione (intero). Il server calcola `registrata_il = adesso − età`. Vince su `X-Registrata-Il`, perché non dipende dall'ora della Capsule |
| `X-Registrata-Il` | No | Inizio della registrazione in ISO 8601. La Capsule lo manda solo se il suo orologio era regolato |
| `X-Durata-S` | No | Durata in secondi |
| `X-Batteria` | No | Percentuale da 0 a 100 |
| `X-Firmware` | No | Versione del firmware |
| `X-In-Attesa` | No | Note ancora in coda dopo questa |

Età e istante valgono solo tra 30 giorni fa e 5 minuti nel futuro; altrimenti la nota prende l'ora di arrivo. La Capsule manda l'età quando il suo orologio non ha mai perso il conto tra la registrazione e l'invio, cioè quasi sempre.

| Risposta | Corpo | Cosa fa la Capsule |
|---|---|---|
| 201 | `{ "id", "ora_server", "avvisi" }` | Elimina la nota dalla microSD, regola l'orologio e tiene gli avvisi |
| 200 | `{ "id", "ora_server", "gia_ricevuta": true, "avvisi" }` | Come 201 |
| 400 | `{ "errore", "codice"? }`: audio vuoto, `id_non_valido` | Nota tra gli scarti |
| 401 | Token sconosciuto o revocato | Smette di provare finché l'app non la ricollega |
| 403 | `{ "codice": "consenso_mancante" \| "account_sospeso" \| "account_professionista" }` | Tiene la nota, riprova tra 6 ore |
| 409 | `{ "codice": "id_in_uso" }`: l'id appartiene alla nota di un altro account | Nota tra gli scarti |
| 413, 415 | Audio troppo grande, formato non accettato | Nota tra gli scarti |
| 429 | `{ "codice": "tetto_mensile" \| "gratuito_esaurito" }`, eventuale `Retry-After` | Tiene la nota, riprova tra 12 o 6 ore |
| 5xx | | Riprova con attese crescenti |

`ora_server` è in ISO 8601 con i millisecondi (`2026-11-13T12:34:56.789Z`).

### Contatto periodico

```
GET /functions/v1/dispositivo
Authorization: Bearer qk_...
X-Batteria: 82
X-Firmware: 0.1.0
X-In-Attesa: 0
```

Risponde `200 { "ora_server", "avvisi" }` e aggiorna `dispositivi.ultimo_contatto`, `batteria_pct` e `firmware`: l'app legge da lì batteria e ultimo contatto. La Capsule lo fa una volta al giorno quando non ha note da inviare, e quando l'app le chiede di provare il collegamento.

### Avvisi dell'agenda

Tutte le risposte riuscite (contatto periodico e note) portano `"avvisi"`: gli istanti, in secondi unix, dei prossimi avvisi degli impegni e dei promemoria della persona, al massimo 8 nei prossimi 8 giorni, in ordine. Mai i titoli: sulla Capsule non resta nulla di privato. La lista è vuota se la persona non ha acceso "Sulla Capsule" nel Profilo (`preferenze.avvisi_capsule`) o non usa l'agenda; se il server non riesce a leggerla il campo manca, e la Capsule tiene quella che aveva.

La Capsule sostituisce la sua lista con quella ricevuta ([alerts.cpp](../components/qk_core/src/alerts.cpp)): tiene solo gli avvisi non scaduti, unisce quelli a meno di un minuto e ne tiene al massimo 8. Programma l'orologio anche per il prossimo avviso (mezzo minuto prima, quando l'attesa supera i quattro minuti e l'orologio lavora al minuto) e, svegliata, suona il segnale "promemoria" se l'avviso è tra un minuto e mezzo prima e cinque minuti dopo; uno perso da più di cinque minuti si toglie senza suonare. Conosce solo gli avvisi dell'ultimo contatto: un impegno spostato dopo si aggiorna al contatto successivo.

### Compatibilità

Tutte le intestazioni `X-` sono facoltative: una richiesta con il solo audio funziona come prima. Un firmware che non conosce `"avvisi"` lo ignora. `scripts/prova_capsule.ts` fa da Capsule finta e prova tutto questo contro il server vero.

## App e Capsule

### Trasporti

Gli stessi comandi viaggiano su due strade.

**USB.** La Capsule compare come porta seriale (USB nativa dell'ESP32-S3, VID `303A`, PID `1001`; la velocità non conta). Una richiesta è una riga di testo JSON chiusa da `\n`; la risposta è una riga JSON. Sulla stessa porta escono i messaggi di diagnostica del firmware: le righe del protocollo sono quelle che cominciano con `{`. Niente cifratura: chi ha il cavo ha già la Capsule.

**Bluetooth LE.** Attivo solo quando la Capsule è in carica, per 10 minuti dal collegamento del cavo (sempre, finché non è configurata; altri 2 minuti dopo ogni connessione). Si annuncia come `Quacky-XXXX`, dove `XXXX` sono le ultime quattro cifre del suo identificativo.

| | UUID |
|---|---|
| Servizio | `8c5f0001-3b2a-4c1d-9e7f-51a6c0de0001` |
| App → Capsule (scrittura, con o senza risposta) | `8c5f0002-3b2a-4c1d-9e7f-51a6c0de0001` |
| Capsule → app (notifiche) | `8c5f0003-3b2a-4c1d-9e7f-51a6c0de0001` |

Un messaggio può essere più lungo di un pacchetto. Ogni pacchetto comincia con un byte:

| Bit | Significato |
|---|---|
| 7 | Primo pezzo del messaggio |
| 6 | Ultimo pezzo |
| 0–5 | Numero progressivo (modulo 64), uno per verso, che continua da un messaggio all'altro |

Un messaggio che sta in un solo pacchetto ha entrambi i bit. Se un numero arriva fuori sequenza un pacchetto è andato perso: il messaggio in corso si scarta, e un nuovo "primo pezzo" riallinea tutto. Un messaggio non supera 8.192 byte. La Capsule notifica con pacchetti grandi quanto la MTU meno 3; l'app può scrivere pacchetti di 20 byte (funzionano sempre) o più grandi se conosce la MTU.

Non si usa l'abbinamento Bluetooth del sistema operativo: la protezione è nella sessione qui sotto.

### Sessione cifrata sul Bluetooth

Algoritmi standard: scambio di chiavi ECDH su P-256, derivazione HKDF-SHA256, cifratura AES-256-GCM. Sono quelli di WebCrypto e di mbedTLS (API PSA).

**1. Saluto, in chiaro.** Ognuno manda una chiave pubblica usa e getta (65 byte: `04 || X || Y`) e 16 byte casuali, in base64.

```
app     → {"t":"ciao","v":1,"pk":"...","n":"...","chiave":"a1b2c3d4"}
Capsule → {"t":"ciao","v":1,"pk":"...","n":"...","dispositivo":"A1B2C3D4","fw":"0.1.0",
           "modello":"capsule-v1.1","configurata":true,"chiave":true}
```

`chiave` nel saluto dell'app è facoltativa: è l'identificativo di una chiave di legame ricevuta in passato. La Capsule risponde `"chiave": true` solo se la conosce.

**2. Chiavi.**

```
segreto = ECDH(chiave privata propria, pk dell'altro)             32 byte
legame  = la chiave di legame se "chiave": true, altrimenti 32 byte a zero
okm     = HKDF-SHA256(sale  = n app || n Capsule,
                      ikm   = segreto || legame,
                      info  = "quacky-link-v1" || pk app || pk Capsule,
                      64 byte)
chiave app → Capsule = okm[0..32)        chiave Capsule → app = okm[32..64)
```

**3. Messaggi.** Da qui ogni messaggio è `01 || AES-256-GCM(testo JSON)`:

- nonce di 12 byte: 4 byte a zero, poi un contatore a 64 bit (big endian) che parte da 0 per ogni verso e cresce a ogni messaggio;
- dato associato: il solo byte `01`;
- in coda i 16 byte dell'etichetta di autenticazione.

Un messaggio che non si apre (manomesso, ripetuto, fuori ordine) chiude la sessione: la Capsule risponde in chiaro `{"t":"errore","codice":"..."}` e si scollega. Codici: `saluto_non_valido`, `versione_non_supportata`, `sessione_assente`, `messaggio_non_valido`, `chiave_non_valida` (l'app ha presentato una chiave di legame che non corrisponde: deve dimenticarla e ricollegarsi senza). Un nuovo saluto ricomincia la sessione in qualsiasi momento.

Il lato Capsule è in [link_session.cpp](../components/qk_core/src/link_session.cpp), il lato app in [quacky-link.js](../client/quacky-link.js). Per verificare che un'altra implementazione calcoli le stesse cose c'è [test/vettori/sessione.json](../test/vettori/sessione.json): una conversazione completa con tutti gli ingressi e i risultati di ogni operazione crittografica.

### Chi può dare ordini

Una connessione nasce **non autorizzata**: rispondono solo `info` e `autorizza` (via USB anche `stato` e `diagnosi`). Lo diventa in due modi:

- **Conferma fisica.** L'app manda `autorizza`; la Capsule lampeggia di bianco e aspetta fino a 30 secondi che qualcuno prema la papera. Sul Bluetooth la risposta contiene una **chiave di legame** (identificativo di 8 cifre esadecimali e 32 byte), che viaggia dentro la sessione cifrata e che l'app conserva.
- **Chiave di legame.** Le volte successive l'app la presenta nel saluto. Entra nel calcolo delle chiavi: la sessione funziona solo se la conoscono entrambe, e al primo messaggio cifrato correttamente la connessione è autorizzata, senza toccare la papera.

La Capsule ricorda fino a 4 chiavi di legame (4 app o telefoni); la quinta fa uscire la più vecchia. `chiavi.dimentica` e il ripristino le cancellano tutte. Via USB l'autorizzazione vale fino al riavvio della Capsule e non crea chiavi.

### Comandi

Richiesta: `{"id": 7, "cmd": "nome", ...parametri}`. Risposta: `{"id": 7, "ok": true, ...}` oppure `{"id": 7, "ok": false, "codice": "...", "errore": "testo da mostrare"}`. `id` è un numero scelto da chi chiede e torna uguale.

| Comando | Parametri | Risposta | Errori propri |
|---|---|---|---|
| `info` | | `modello`, `fw`, `proto`, `dispositivo`, `configurata`, `collegata`, `autorizzata` | |
| `autorizza` | `nome`? (nome dell'app, per la chiave) | Sul Bluetooth, la prima volta: `chiave_id`, `chiave` (base64) | `non_confermato` |
| `stato` | | `stato`: vedi sotto | |
| `diagnosi` | | `diagnosi`: microSD, microfono, orologio, batteria, crittografia. Dura circa 2 secondi | |
| `reti.elenco` | | `reti`: `[{ ssid, aperta }]` (mai le password) | |
| `reti.cerca` | | `reti`: `[{ ssid, rssi, sicura, salvata }]`, dalla più forte | `occupata`, `ricerca_fallita` |
| `reti.aggiungi` | `ssid`, `password` (vuota = rete aperta), `prova`? (predefinito `true`) | `provata`, `reti` (quante salvate) | `ssid_non_valido`, `password_non_valida`, `rete_non_trovata`, `password_errata`, `nessun_indirizzo`, `tempo_scaduto`, `occupata` |
| `reti.rimuovi` | `ssid` | | `rete_non_trovata` |
| `collega` | `token`, `api` (indirizzo https della funzione), `note`? (`"tieni"` o `"elimina"`) | `configurata` | `token_non_valido`, `indirizzo_non_valido` |
| `scollega` | | | |
| `prova` | | `prova`: `{ wifi: { ok, ssid, rssi, codice }, server: { ok, stato, codice, ora_server } }` | |
| `ora` | `unix` (secondi) oppure `iso` | | `ora_non_valida` |
| `impostazioni` | | `impostazioni`: tutte, con i valori attuali | |
| `imposta` | `valori`: `{ nome: numero, ... }` | `impostazioni` | `valore_non_valido`, `impostazione_sconosciuta` |
| `sincronizza` | | Avvia un invio | |
| `note.elenco` | | `note`: `[{ id, numero, registrata_il, durata_ms, byte, tentativi, errore?, recuperata? }]` | |
| `aggiorna` | `url` (https), `sha256` (64 cifre esadecimali) | Parte l'aggiornamento; l'esito arriva come avviso | `indirizzo_non_valido`, `impronta_non_valida`, `batteria_scarica`, `gia_in_corso`, `occupata` |
| `segnale` | `nome`: `trova`, `inizio`, `salvata`, `annullata`, `errore`, `batteria`, `non_collegata`, `invio`, `conferma` | | `segnale_sconosciuto` |
| `chiavi.dimentica` | | | |
| `ripristina` | `note`? (`true` elimina anche le note non inviate) | Poi la Capsule si riavvia | |
| `riavvia`, `spegni` | | | |

Errori comuni a tutti: `richiesta_non_valida`, `comando_sconosciuto`, `non_autorizzata`.

`reti.aggiungi` con `prova` fa collegare davvero la Capsule alla rete prima di salvarla (fino a 12 secondi): l'app può dire subito "password errata". Con `"prova": false` la rete si salva senza provare: serve per l'hotspot del telefono quando è spento. Le reti salvate sono al massimo 5; la sesta fa uscire la più vecchia.

`collega` con `"note": "elimina"` cancella le note registrate e non ancora inviate: serve quando la Capsule passa a un'altra persona, perché altrimenti quelle note finirebbero nel diario nuovo.

**`stato`:**

```json
{
  "dispositivo": "A1B2C3D4", "fw": "0.1.0", "attiva_da_s": 42,
  "batteria_mv": 3987, "batteria_pct": 78, "alimentazione": "usb",
  "microsd": true, "memoria": "microsd", "spazio_totale_mb": 29500, "spazio_libero_mb": 29480,
  "note_in_attesa": 2, "note_scartate": 0,
  "ora": "2026-11-13T12:34:56Z", "ora_valida": true,
  "configurata": true, "collegata": true, "reti": 2,
  "registrazione": false, "invio_in_corso": false,
  "invio": { "ultimo_contatto": "2026-11-13T08:02:11Z", "ricollega": false, "tentativi_falliti": 0 },
  "ultima_registrazione": { "durata_ms": 31250, "picco": 18400, "livello": 2300, "saturati": 0, "persi": 0 }
}
```

`memoria` dice dove stanno le note: `microsd`, oppure `interna` quando la microSD manca (allora `microsd` è falso e lo spazio è di circa 2 MB). `invio.ricollega` vero vuol dire che il server ha rifiutato il token: l'app deve rifare `collega`. `invio.errore` e `invio.pausa_fino` compaiono quando c'è qualcosa da dire.

### Avvisi spontanei

Messaggi senza `id`, con `ev`. Via USB arrivano sempre; sul Bluetooth solo a una connessione autorizzata.

| Avviso | Quando |
|---|---|
| `{"ev":"nota","id":"<uuid>","durata_ms":31250}` | Una nota è stata registrata |
| `{"ev":"aggiornamento","percento":35}` | Avanzamento dello scaricamento, ogni 5% |
| `{"ev":"aggiornamento","esito":"ok","percento":100}` | Firmware installato: la Capsule si riavvia |
| `{"ev":"aggiornamento","esito":"errore","codice":"..."}` | Non riuscito: `rete_non_trovata`, `file_non_trovato`, `impronta_diversa`, `firmware_non_valido`, `scaricamento_interrotto`... Resta il firmware di prima |

### Impostazioni

| Nome | Predefinito | Limiti | Significato |
|---|---|---|---|
| `durata_max_s` | 300 | 10–300 | Durata massima di una nota |
| `durata_min_ms` | 1200 | 300–5000 | Sotto questa durata la nota è annullata |
| `pressione_avvio_ms` | 600 | 300–3000 | Quanto tenere premuto per iniziare |
| `pressione_continua_ms` | 1500 | 500–10000 | Oltre questo tempo dal bip, la nota si ferma al rilascio |
| `modo_tasto` | 0 | 0–2 | 0 automatico, 1 sempre a interruttore, 2 sempre a pressione |
| `guadagno` | 128 | 8–1024 | Amplificazione del microfono in sedicesimi (128 = 8 volte) |
| `volume` | 2 | 0–3 | Cicalino: 0 muto |
| `led` | 2 | 0–3 | Luminosità: 0 spento |
| `invio_max_min` | 30 | 5–720 | Attesa massima tra due tentativi d'invio con note in coda |
| `contatto_h` | 24 | 0–168 | Ogni quante ore sentire il server senza note (0 = mai) |
| `bluetooth` | 1 | 0–1 | Bluetooth quando è in carica |
| `microfono_sinistro` | 0 | 0–1 | Canale del microfono: si cambia solo se la diagnosi dice "muto" |

## Per chi scrive l'app

[`client/quacky-link.js`](../client/quacky-link.js) è il client pronto: un file senza dipendenze, con i tipi in `quacky-link.d.ts`. Basta copiare i due file nell'app (o importarli da lì).

```ts
import { BluetoothTransport, Capsule, CapsuleError, LocalKeyStore } from './quacky-link.js'

// 1. Da un gesto dell'utente: il browser mostra le Capsule vicine (devono essere in carica).
const capsule = new Capsule(await BluetoothTransport.request(), { keyStore: new LocalKeyStore() })
await capsule.connect()                       // capsule.device = { id, fw, modello, configurata }

// 2. La prima volta: "Premi la papera" (30 secondi). Le volte dopo authorized è già vero.
if (!capsule.authorized) await capsule.authorize('Il mio telefono')

// 3. WiFi: la Capsule prova la rete prima di salvarla.
const reti = await capsule.scanNetworks()     // [{ ssid, rssi, sicura, salvata }]
try {
  await capsule.addNetwork(ssid, password)
} catch (e) {
  if (e instanceof CapsuleError && e.codice === 'password_errata') { /* richiedere la password */ }
}

// 4. Account: il token si crea sul server e passa alla Capsule senza essere mostrato.
const { data } = await supabase.rpc('crea_dispositivo', { p_nome: 'Quacky' })
await capsule.pair({ token: data[0].token, api: `${SUPABASE_URL}/functions/v1/dispositivo` })

// 5. Verifica finale: WiFi e server.
const esito = await capsule.test()            // { wifi: { ok }, server: { ok } }
```

Cose da sapere:

- **Dove funziona.** Web Bluetooth c'è in Chrome su Android e sul computer, non in Safari su iPhone né dentro un'app installata. Il client non dipende dal browser: basta un trasporto con la stessa forma (`kind`, `peerId`, `open`, `close`, `send`, `onMessage`, `onClose`, e per il Bluetooth `maxPacket`) sopra un plugin Bluetooth nativo. L'app di Quacky per Android e iPhone fa così con il plugin Capacitor `@capacitor-community/bluetooth-le`: chiede il permesso quando la persona tocca "Cerca la Capsule", mostra le Capsule che annunciano il servizio, si iscrive alle notifiche della caratteristica Capsule → app, scrive con risposta sull'altra e, visto che conosce la MTU negoziata, alza `maxPacket` a MTU − 3 (al massimo 512). Con `SerialTransport` lo stesso codice funziona via cavo da un computer.
- **Chiavi di legame.** `LocalKeyStore` le tiene nel `localStorage`, una per Capsule (l'app di Quacky fa così anche installata, per ora). In un'app nativa conviene il portachiavi del sistema: basta un oggetto con `load`, `save`, `remove`. Se la Capsule è stata ripristinata o la chiave non corrisponde, il client la dimentica da solo e la connessione torna "non autorizzata".
- **Stato nel tempo.** Batteria, ultimo contatto e firmware si leggono dalla tabella `dispositivi` (`batteria_pct`, `ultimo_contatto`, `firmware`), che la Capsule aggiorna a ogni contatto: non serve il Bluetooth.
- **Scollegare.** Per revocare una Capsule l'app imposta `dispositivi.revocato_il`. Al contatto successivo il server risponde 401, la Capsule smette di inviare (le note restano sulla microSD) e dopo ogni registrazione lampeggia di viola.
- **Cambio di persona.** Se la Capsule passa a un altro account, `pair({ ..., notes: 'elimina' })`.
- **Errori.** Ogni errore è un `CapsuleError` con `codice` (per decidere cosa fare) e `message` (in italiano, da mostrare se il codice non è gestito). `tempo_scaduto` e `scollegata` vengono dal client.
- **Prove senza Capsule.** [`prova/modello-capsule.js`](../client/prova/modello-capsule.js) è una Capsule finta con la crittografia vera: `new Capsule(new TrasportoBle(new ModelloCapsule()))` permette di costruire e provare la schermata prima che arrivi l'hardware.
- **Aggiornamenti.** `capsule.update(url, sha256)` con la Capsule in carica; l'avanzamento arriva in `capsule.onEvent`.
