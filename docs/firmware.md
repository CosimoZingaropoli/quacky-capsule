# Firmware della Capsule

Il programma che gira dentro la Capsule (M5Stack Capsule v1.1, ESP32-S3): registra le note vocali sulla microSD, le invia al server appena trova una rete WiFi conosciuta e si lascia configurare dall'app via Bluetooth o USB. Sta in [firmware/](../README.md); i protocolli sono in [protocollo.md](protocollo.md).

**Stato al 13 novembre 2026: scritto, compilato e provato sul PC, mai acceso su una Capsule.** La scheda non era ancora arrivata. Cosa è verificato e cosa no è scritto in [Cosa è provato](#cosa-è-provato-e-cosa-no); l'elenco dei controlli da fare con la scheda in mano è in [Prima accensione](#prima-accensione-cosa-controllare).

## Come si usa

| Gesto | Cosa succede |
|---|---|
| Tenere premuta la papera finché fa bip (poco più di mezzo secondo) | Inizia la registrazione: LED rosso |
| Rilasciare subito dopo il bip, poi premere di nuovo | Registrazione "a interruttore": si ferma alla seconda pressione |
| Continuare a tenere premuto mentre si parla, poi rilasciare | Registrazione "a pressione": si ferma al rilascio |
| Fermare entro 1,2 secondi dal bip | Ripensamento: la nota è annullata (bip basso, giallo) |
| Un tocco breve | Niente: un urto in borsa non registra |
| Metterla in carica | Per 10 minuti l'app può collegarsi via Bluetooth (LED azzurro che pulsa) |
| Premere quando l'app lo chiede (LED bianco che lampeggia) | Conferma che chi sta configurando la Capsule ce l'ha in mano |

Una nota dura al massimo 5 minuti (9,6 MB: il server ne accetta 10). Dopo la registrazione la Capsule prova subito a inviare; se non trova una rete conosciuta riprova da sola dopo 2, 5, 10, 20 e poi ogni 30 minuti, finché ci sono note in coda. Senza note si sveglia una volta al giorno per dire al server quanta batteria ha.

Il modo del tasto (automatico, sempre a interruttore, sempre a pressione), le durate, il volume e la luminosità si cambiano dall'app: vedi le [impostazioni](protocollo.md#impostazioni).

### Segnali

| Stato | LED | Suono |
|---|---|---|
| Inizio registrazione | Rosso fisso | Un bip |
| Nota salvata | Verde | Due bip |
| Nota annullata (troppo corta) | Giallo | Un bip basso |
| microSD assente o piena, errore di scrittura | Arancione, tre lampi | Tre bip bassi |
| Batteria quasi scarica (dopo la nota), o troppo scarica per registrare | Arancione | Tre bip brevi |
| Non collegata a un account, o collegamento revocato (dopo la nota) | Viola, due lampi | Nessuno |
| Invio in corso | Blu che lampeggia | Nessuno |
| Invio riuscito | Verde breve | Nessuno |
| In attesa dell'app (in carica) | Azzurro che pulsa | Nessuno |
| "Premi la papera per confermare" | Bianco veloce | Un bip |
| Conferma ricevuta | Verde | Due bip acuti |
| Aggiornamento del firmware | Viola e blu alternati | Nessuno |
| Avviso dell'agenda (impegno o promemoria, se acceso "Sulla Capsule") | Giallo | Tre coppie di bip |

Sono definiti in [signals.cpp](../components/qk_core/src/signals.cpp) come sequenze di passi (colore, durata, tono): cambiarli non richiede di toccare altro.

## Scelte e ragioni

| Scelta | Perché | Alternativa scartata |
|---|---|---|
| ESP-IDF 6.1, senza Arduino né M5Unified | Controllo su avvio, consumi, partizioni, aggiornamenti e crittografia; nessuna libreria di mezzo. M5Unified 0.3.0 peraltro non accende il LED della v1.1, che è alimentato dal GPIO 38 | Arduino + M5Unified (la scelta iniziale): più rapido da avviare, ma i pin andavano verificati comunque e l'avvio è più lento |
| PlatformIO per compilare, con struttura standard ESP-IDF | Su Windows installa tutto da solo; chi preferisce `idf.py` usa gli stessi file | Solo ESP-IDF: installazione più laboriosa per chi non lo usa già |
| Logica separata dall'hardware ([qk_core](../components/qk_core)) | La parte delicata (coda delle note, recupero, regole d'invio, protocollo) si prova sul PC in pochi secondi; per un'altra scheda si riscrive solo [qk_board](../components/qk_board) | Tutto in un blocco: impossibile da provare senza scheda |
| Audio in WAV 16 kHz mono 16 bit | Il formato più compatibile con chi trascrive; se la corrente manca a metà, il file si recupera correggendo l'intestazione | Opus: file dieci volte più piccoli, ma un codificatore in più da far girare in tempo reale. In tabella di marcia |
| Invio via WiFi, non via telefono | Funziona senza che l'app sia aperta: oggi l'app è una PWA e non può restare in ascolto del Bluetooth in secondo piano | Passare le note al telefono via Bluetooth: utile fuori casa, richiede l'app nativa. In tabella di marcia |
| Bluetooth acceso solo in carica, per 10 minuti | A batteria la Capsule è spenta: tenerla in ascolto la scaricherebbe in pochi giorni. E una Capsule configurata non ha motivo di farsi vedere | Bluetooth sempre acceso |
| Protezione del collegamento nel protocollo, non nell'abbinamento Bluetooth del telefono | Funziona uguale da browser, app nativa e cavo; nessuna finestra di abbinamento del sistema, nessun "dimentica dispositivo" da fare a mano dopo un ripristino | Abbinamento del sistema operativo ("Just Works"): stessa protezione, più problemi pratici |
| Ogni modifica chiede di premere la papera, anche via USB | Chi configura deve avere la Capsule in mano: un caricatore pubblico manomesso o un vicino non possono riconfigurarla | Fidarsi del cavo |
| Identificativo della nota generato dalla Capsule | Se la risposta del server si perde e la Capsule riprova, la nota non si duplica | Lasciare l'id al server: doppioni a ogni rete ballerina |
| Età della nota oltre all'ora | L'età è una differenza tra due letture dello stesso orologio: è giusta anche se l'orologio non è mai stato regolato | Solo l'ora: una Capsule con l'orologio sballato darebbe alle note l'ora di arrivo |

## Come è fatto

```
firmware/
  main/                      il programma: attività, WiFi, Bluetooth, USB, aggiornamento
    app.cpp                  chi decide cosa fare e quando spegnersi; la registrazione
    sync.cpp, net.cpp        sessione d'invio e chiamate al server
    link.cpp, ble.cpp        collegamento con l'app: console USB e Bluetooth
    services.cpp             ciò che i comandi dell'app chiedono al firmware (stato, diagnosi...)
    recorder.cpp             dal microfono al file WAV
    ota.cpp                  aggiornamento senza cavo
    platform.cpp             memoria delle impostazioni, crittografia (PSA), orologio
  components/
    qk_core/                 logica portabile, senza ESP-IDF: si prova sul PC
    qk_board/                l'hardware della Capsule: pin, alimentazione, orologio, LED, microfono, microSD
    cjson/                   cJSON 1.7.19 (MIT), copiato senza modifiche
  client/                    quacky-link.js: il client per l'app, con le sue prove
  strumenti/capsule.py       messa in servizio e diagnosi dal PC, via USB
  test/host/                 prove della logica sul PC
  test/vettori/              conversazione registrata tra client e Capsule, per la prova incrociata
```

### Le attività

| Attività | Cosa fa |
|---|---|
| principale | Decide: inviare, aspettare, spegnersi |
| tasto | Segue la papera e conduce la registrazione |
| microfono | Legge l'audio senza mai fermarsi e lo mette in un serbatoio di due secondi |
| collegamento | Esegue i comandi dell'app, da USB o Bluetooth, uno alla volta |
| console | Legge le righe dalla USB |
| segnali | LED e cicalino |
| aggiornamento | Scarica e installa un firmware nuovo, quando richiesto |

La registrazione ha sempre la precedenza: se si preme la papera durante un invio, l'invio si interrompe e riprende dopo.

### Alimentazione: accesa solo quando serve

La Capsule passa quasi tutta la vita spenta (circa 35 µA secondo M5Stack). Si accende per tre motivi:

| Motivo | Come lo riconosce | Cosa fa |
|---|---|---|
| Papera premuta | Il tasto è premuto all'avvio | Registra, poi invia |
| Orologio (BM8563) | Il segnale del timer o dell'allarme è attivo | Invia le note in coda, fa il contatto giornaliero o suona un avviso dell'agenda |
| Alimentazione | Nessuno dei due: USB collegata, tasto di reset, riavvio | In carica: console e Bluetooth |

Finito il lavoro programma il prossimo risveglio sull'orologio e toglie il segnale HOLD (GPIO 46), che a batteria spegne la scheda. **Se dopo mezzo secondo è ancora accesa, è alimentata dalla USB**: non c'è un pin che lo dica, e questo è il modo per scoprirlo. In carica resta sveglia con HOLD basso, così se si stacca il cavo si spegne da sola; lo rialza solo mentre lavora (registrazione, invio, aggiornamento), per poter finire a batteria.

Casi particolari già gestiti:

- **Riavvio a batteria.** Durante un reset HOLD cade e la scheda si spegne: per "riavviarsi" il firmware programma l'orologio a due secondi e poi si riavvia.
- **Tasto incastrato.** Il tasto premuto alimenta la scheda da solo, quindi non ci si può spegnere. Dopo una nota (al massimo 5 minuti) e mezzo minuto di attesa la Capsule va in sonno profondo; quando il tasto si libera la corrente manca davvero. Se al risveglio (ogni 10 minuti) è ancora premuto, torna a dormire senza registrare.
- **Blocco.** A batteria, dieci minuti senza attività fanno scattare lo spegnimento di sicurezza.
- **Falsa carica.** Se la Capsule si crede in carica ma la batteria scende di 300 mV, l'ipotesi è sbagliata: dorme un'ora invece di scaricarsi.
- **Batteria scarica.** Sotto 3,35 V non registra e non usa il WiFi (rischierebbe di rovinare un file); sotto 3,6 V avvisa dopo ogni nota.

### Gli avvisi dell'agenda

Se la persona accende "Sulla Capsule" nel Profilo, il server manda a ogni contatto gli istanti dei prossimi avvisi (al massimo 8, senza titoli: vedi [protocollo.md](protocollo.md#avvisi-dellagenda)). La Capsule li tiene nella memoria delle impostazioni (chiave `avvisi`), programma l'orologio anche per il prossimo e all'ora giusta suona il segnale "promemoria", poi torna a dormire. Le regole stanno in [alerts.cpp](../components/qk_core/src/alerts.cpp) e nel piano di risveglio di [policy.cpp](../components/qk_core/src/policy.cpp), con le loro prove sul PC. Limiti: conosce solo gli avvisi dell'ultimo contatto (di solito una volta al giorno), e con l'orologio che ha perso il conto non suona finché non risente il server. Mai provato sulla scheda.

### Le note sulla microSD

Cartella `QUACKY`, nomi 8.3 (niente nomi lunghi: meno codice e meno memoria):

| File | Contenuto |
|---|---|
| `N0000123.JSN` | Scheda della nota in JSON: identificativo (UUID), ora d'inizio, durata, tentativi d'invio |
| `N0000123.WAV` | Audio pronto da inviare |
| `N0000123.TMP` | Audio in corso di registrazione |
| `SCARTI/` | Note che il server ha rifiutato in modo definitivo: non si cancellano, restano le ultime 20 |

La scheda si scrive prima dell'audio, e l'audio viene messo al sicuro ogni due secondi. Se la corrente manca a metà, al riavvio la nota si recupera fino all'ultimo salvataggio: l'intestazione WAV viene corretta sulla dimensione reale del file e la nota entra in coda segnata come "recuperata". Una nota inviata viene eliminata subito dalla scheda.

La microSD va formattata in FAT32. Il firmware non la formatta mai da solo: potrebbe contenere note.

**Senza microSD.** Se la microSD manca o non si legge, le note vanno nella memoria interna: la partizione `riserva` di [partitions.csv](../partitions.csv), 2,9 MB con FAT e livellamento dell'usura, cioè circa un minuto e mezzo di audio in tutto. La prima volta il firmware la formatta da sé: è sua, non può contenere altro. La scelta si fa al montaggio, a ogni accensione: con una microSD inserita vale quella, e le note rimaste nella memoria interna partono solo quando la microSD non c'è. Ogni nota si ferma da sola quando lo spazio libero, tolti 64 KB per le schede delle note, sta per finire, e viene salvata come quando arriva alla durata massima; lo stesso vale per una microSD quasi piena. `stato` e `diagnosi` dicono dove stanno le note (`memoria`: `microsd` o `interna`). Provato il 26 novembre 2026: note da 2,4, 7,7 e 9,5 secondi senza campioni persi, anche se la memoria interna si scrive più lentamente della microSD. Con la microSD (32 GB, 1° dicembre 2026) lo stesso: nessun campione perso.

### L'orologio

L'orologio tiene l'ora in UTC e continua a contare a Capsule spenta. Viene regolato sull'ora del server a ogni contatto (o dall'app al collegamento), se sbaglia di almeno due secondi.

Se la batteria si scarica del tutto l'orologio perde il conto. Il firmware se ne accorge, lo fa ripartire dal 2000 e cambia "epoca". Una nota registrata in quel periodo non ha un'ora vera, ma ha un'età: quando la Capsule sente il server, tutte le note della stessa epoca passano all'ora giusta. Solo se l'orologio perde il conto due volte tra la registrazione e l'invio la nota prende l'ora di arrivo.

### L'invio

Una sessione: accendere il WiFi, cercare le reti, collegarsi alla più forte tra quelle salvate (fino a 5), inviare le note dalla più vecchia, regolare l'orologio, spegnere il WiFi. Le regole stanno in [policy.cpp](../components/qk_core/src/policy.cpp):

| Risposta del server | Cosa fa la Capsule |
|---|---|
| 201, 200 | Elimina la nota dalla microSD |
| Nessuna risposta (rete caduta) | Interrompe la sessione; riprova dopo 2, 5, 10, 20, 30 minuti |
| 5xx | Riprova quella nota dopo 1, 5, 15, 30, 60 minuti |
| 401 (token revocato) | Smette di provare finché l'app non la ricollega; le note restano sulla scheda |
| 403, 402, 404 (consensi, account sospeso, indirizzo sbagliato) | Pausa di 6 ore |
| 429 (tetto del mese) | Pausa di 12 ore, o quanto dice `Retry-After` |
| 400, 409, 413, 415 | Nota tra gli scarti |

Una nota nuova azzera le attese: si riprova subito. L'ESP32-S3 vede solo le reti a 2,4 GHz: l'hotspot del telefono va impostato così ("Massimizza compatibilità" su iPhone). Le reti nascoste e quelle con pagina di accesso (alberghi) non sono supportate.

Due impostazioni di rete in [sdkconfig.defaults](../sdkconfig.defaults) vengono dalla prima accensione. **Certificati incrociati:** Supabase manda la catena WE1, GTS Root R4, GlobalSign Root CA, e l'ultima non è più tra le autorità di ESP-IDF; senza `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_CROSS_SIGNED_VERIFY` la verifica si fermava lì anche se GTS Root R4 c'è, e la Capsule non raggiungeva il server. **Segmenti piccoli:** con i segmenti TCP da 1440 byte le richieste piccole passavano ma l'audio restava fermo finché non scadeva l'attesa; con `CONFIG_LWIP_TCP_MSS=536` le note sono partite al primo colpo. lwIP non scopre da solo il pacchetto massimo della strada, e 536 byte li accetta ogni rete, anche l'hotspot del telefono.

## Sicurezza

Cosa protegge:

- **Chi ascolta il Bluetooth** non legge nulla: password del WiFi e token viaggiano in una sessione cifrata (scambio ECDH P-256, chiavi da HKDF-SHA256, AES-256-GCM con contatore). Algoritmi standard di mbedTLS e WebCrypto, nessuna crittografia fatta in casa.
- **Chi è nei paraggi** non può configurare la Capsule: ogni modifica chiede la pressione della papera, oppure una chiave di legame consegnata in precedenza a un'app che l'aveva ottenuta così.
- **Dalla Capsule non esce mai** una password o il token: i comandi li scrivono e basta.
- **Le note non si duplicano e non si perdono** per colpa della rete: stesso identificativo a ogni tentativo, eliminazione solo dopo la conferma del server.
- **Un aggiornamento** si attiva solo se l'impronta SHA-256 coincide con quella indicata dall'app e l'immagine è valida; se il firmware nuovo non arriva a funzionare, al riavvio torna il precedente.
- **Il server** vede il token solo come impronta, e può revocarlo dall'app.

Cosa non protegge, oggi:

- **Chi si mette in mezzo durante il primo collegamento Bluetooth** (non chi ascolta: chi intercetta e modifica i messaggi in quel minuto, con attrezzatura apposita). Lo scambio di chiavi non è autenticato, come nel "Just Works" del Bluetooth: l'unica difesa è il gesto fisico. Rimedio previsto: un codice a colori mostrato dal LED e dall'app, da confrontare prima di premere.
- **Chi trova la Capsule** può leggere dalla microSD le note non ancora inviate (di solito poche ore di note) e, con un computer e le competenze giuste, la password del WiFi e il token dalla memoria. Il token permette solo di inviare note e si revoca dall'app. Rimedi previsti: cifratura delle note sulla scheda e della memoria delle impostazioni (quest'ultima "brucia" un fusibile del chip: è irreversibile, quindi va decisa).
- **Chi ha la Capsule e un cavo** può caricarci un firmware qualsiasi: l'avvio sicuro non è attivo.
- **Gli aggiornamenti non sono firmati**: ci si fida dell'app autorizzata che indica file e impronta.

## Cosa è provato e cosa no

| Cosa | Come | Esito |
|---|---|---|
| Logica portabile: orari, WAV, filtro audio, gesti del tasto, coda delle note e recupero, regole d'invio, configurazione, pacchetti, sessione, comandi | 47 prove sul PC (`test/host/run.py`) | Tutte superate |
| Client dell'app: pacchetti, sessione, conferma, chiave di legame, manomissioni, USB | 10 prove in Node contro un modello della Capsule (`npm test` in `client`), compresa quella che controlla che la copia nell'app sia identica | Tutte superate |
| Sezione "La tua Capsule" nell'app | Percorso completo nel browser, nella dimostrazione, con una Capsule finta che risponde agli stessi comandi: collegamento, conferma con la papera, password sbagliata e giusta, collegamento al diario, prova, impostazioni | Tutto come previsto; mai provata con la Capsule vera |
| Algoritmi crittografici uguali da entrambe le parti | Vettori noti (RFC 5869, NIST, RFC 5903) verificati con WebCrypto; gli stessi sono nella diagnosi della Capsule | Verificati da entrambe le parti (diagnosi del 26 novembre 2026) |
| Firmware e app fanno gli stessi calcoli | Una conversazione vera tra client e modello, registrata in `test/vettori/sessione.json`, rivissuta dal codice del firmware: ogni byte deve coincidere | Superata; alterando apposta l'ordine del sale, fallisce |
| Il firmware intero | Compila senza errori né avvisi: 1,28 MB su 2,5 disponibili | Acceso il 26 novembre 2026 su una Capsule v1.1 |
| Hardware, prima accensione (26 novembre 2026, con la USB collegata e senza microSD) | Diagnosi, segnali, note, `rete-aggiungi`, `collega-account`, invio | Memoria interna, microfono, orologio (regolato dal server), batteria letta, LED, cicalino, crittografia, WiFi (WPA3), server e invio: funzionano |
| A batteria (26 novembre 2026) | Cavo staccato, nota registrata dalla Capsule spenta | Bip in meno di un secondo, nota da 4,4 secondi al server dopo 12 secondi e nel diario dopo 25, con l'ora giusta; poi la Capsule si è spenta da sola |
| microSD (1° dicembre 2026) | microSD da 32 GB in FAT32, `diagnosi`, due note con la USB collegata | Montata e scritta al primo colpo, `memoria: microsd`; note da 2,2 e 12,4 secondi senza campioni persi, al server in una quindicina di secondi e nel diario, trascritte bene |
| Hardware ancora da provare | — | Risveglio a tempo, Bluetooth con l'app, avvisi dell'agenda, consumi e autonomia |

Le prove hanno già trovato un difetto vero: nella risposta al comando `info` il campo `id` compariva due volte (numero della richiesta e identificativo della Capsule) e l'app avrebbe perso la risposta. Ora l'identificativo si chiama `dispositivo`.

La prima accensione ne ha trovati altri due, tutti e due nell'invio e invisibili senza la scheda: il certificato del server che la Capsule non riconosceva e i segmenti TCP troppo grandi (vedi [L'invio](#linvio)). Ha anche mostrato che il cicalino al volume "medio" è forte: sulla Capsule di prova è impostato su "basso" (`imposta volume=1`, o dall'app).

## Prima accensione: cosa controllare

In ordine, con la Capsule collegata al computer. I comandi sono in [README.md](../README.md#messa-in-servizio). Il 26 novembre 2026 sono stati fatti 1, 2 e 4 (nella memoria interna, senza microSD), 3, 5, 6, 7 e 8; il 1° dicembre 2026 di nuovo 2 e 4 con una microSD da 32 GB. Restano 9, 10 e 11.

1. **Si carica e parte.** `capsule.py info` risponde.
2. **Diagnosi.** `capsule.py diagnosi` prova microSD (montaggio e scrittura), orologio, batteria, microfono e i tre vettori crittografici. Da guardare:
   - `microfono.sembra_muto`: se è vero il microfono trasmette sull'altro canale; si corregge con `capsule.py imposta microfono_sinistro=1`.
   - `batteria_mv`: tra 3300 e 4200. Se è assurda, il partitore non è quello previsto (GPIO 6, diviso due).
   - `crittografia`: tre `true`.
3. **Segnali.** `capsule.py segnale trova`: si devono vedere il LED e sentire il cicalino. Se il LED resta spento, è il GPIO 38.
4. **Una nota.** Tenere premuta la papera fino al bip, parlare, fermare. `capsule.py stato` mostra `ultima_registrazione`: `picco` vicino a 32768 o `saturati` alto vogliono dire guadagno troppo alto (`imposta guadagno=64`); `picco` sotto 2000 parlando normalmente, troppo basso. `persi` deve essere 0.
5. **Tempo dal tasto al bip.** A batteria, da spenta: dovrebbe stare sotto il secondo. Se un tocco normale non basta, abbassare `pressione_avvio_ms`.
6. **Spegnimento.** Staccare il cavo: la Capsule deve spegnersi. Premere di nuovo: deve riaccendersi e registrare. È l'ipotesi più importante di tutto il progetto dell'alimentazione.
7. **Rete e server.** `rete-aggiungi`, `collega-account`, `prova`: WiFi e server devono rispondere `ok`.
8. **Invio vero.** Registrare una nota a batteria: entro un minuto deve comparire nel diario, con l'ora giusta.
9. **Risveglio a tempo.** Registrare una nota con il WiFi spento, riaccenderlo: deve arrivare da sola entro una decina di minuti, senza toccare la Capsule.
10. **Bluetooth.** Dall'app installata su Android e su iPhone, o con Chrome su Android: permesso del Bluetooth, elenco con "Quacky-XXXX", conferma con la papera, seconda volta senza papera, elenco delle reti (il messaggio più lungo), collegamento al diario, Capsule staccata dal cavo mentre è collegata.
11. **Con la scocca.** Ripetere il punto 4 dentro la scocca: se la voce è ovattata, vanno allargati i fori (vedi [scocca/README.md](../scocca/README.md)).

Ancora da misurare: l'autonomia reale. La stima è di 10–15 mAh al giorno con una decina di note (registrazione circa 0,5 mAh a nota, invio 0,3–0,5 mAh, riposo meno di 1 mAh al giorno), cioè due o tre settimane con 250 mAh. È un conto fatto sui dati di targa, non una misura.

## Tabella di marcia

| Cosa | Perché | Note |
|---|---|---|
| Prima accensione e correzioni | Nulla di ciò che tocca l'hardware è provato | Elenco qui sopra |
| Provare gli avvisi dell'agenda sulla scheda | Scritti il 22 novembre 2026, provati solo sul PC | Un impegno tra dieci minuti con "Sulla Capsule" acceso, un contatto, poi la Capsule spenta a batteria: deve svegliarsi e suonare. Valutare un contatto più frequente quando ci sono avvisi |
| Provare la sezione "La tua Capsule" con la scheda vera | Scritta il 14 novembre, provata solo con la Capsule finta; il Bluetooth dell'app installata, del 26 novembre, solo con un plugin finto | Dall'app installata su Android e iPhone, da Chrome su Android, e via cavo dal computer |
| Pagina per caricare il firmware dal browser | Chi riceve una Capsule non deve installare PlatformIO | ESP Web Tools, con i file di una release |
| Doppia pressione = "sintomo adesso" | Segnare l'ora quando non si può parlare | Il gesto c'è già (una nota fermata subito oggi è annullata); manca decidere come l'app lo mostra |
| Fermarsi da sola dopo un lungo silenzio | Una nota dimenticata accesa dura 5 minuti | Serve tarare la soglia sul microfono vero |
| Audio compresso (Opus) | File dieci volte più piccoli: invio più rapido, meno batteria | |
| Note al telefono via Bluetooth | Arrivano anche fuori casa | Richiede l'app nativa in secondo piano |
| Cifratura delle note sulla microSD e della memoria | Capsule smarrita | La seconda è irreversibile |
| Codice a colori al primo collegamento | Chiude il caso di chi si mette in mezzo | |
| Aggiornamenti firmati e avviso dal server | Aggiornare senza passare da un comando manuale | |
| ESP-IDF e piattaforma aggiornati | Le versioni sono fissate in `platformio.ini` | Un aggiornamento si prova prima di adottarlo |

