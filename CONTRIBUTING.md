# Contribuire

Grazie se vuoi dare una mano. La Capsule è un progetto piccolo e il firmware è giovane: le segnalazioni di chi l'ha accesa su una scheda vera valgono quanto il codice.

## Segnalare un problema

Apri una issue con:

- la versione del firmware (`version.txt`, oppure `python strumenti/capsule.py info`);
- cosa hai fatto, cosa ti aspettavi e cosa è successo;
- l'uscita di `python strumenti/capsule.py diagnosi` e, se c'entra, di `python strumenti/capsule.py registro`.

Non incollare mai password del WiFi, token della Capsule o chiavi: lo strumento non li mostra, ma controlla anche ciò che copi da altre finestre.

Per un problema di sicurezza (per esempio un modo di leggere o cambiare la configurazione senza premere la papera) non aprire una issue pubblica: scrivi ad **info@quacky.eu**.

## Proporre una modifica

1. Una modifica per richiesta, piccola quanto basta per essere letta in una volta.
2. Prima di aprire la richiesta fai girare le prove:

   ```bash
   python test/host/run.py
   npm test --prefix client
   pio run
   ```

   La CI le rifà a ogni richiesta, e il firmware deve compilare senza avvisi.
3. Se tocchi la logica di `components/qk_core`, aggiungi una prova in `test/host`. Se cambi il protocollo, aggiorna `docs/protocollo.md`, il client e i vettori (`npm run vettori --prefix client`).
4. Se tocchi l'hardware (`components/qk_board`, alimentazione, pin), scrivi su quale scheda l'hai provato e come.

## Come è scritto

- I nomi nel codice sono in inglese; commenti, documenti, messaggi e campi del protocollo sono in italiano, come il resto del progetto.
- C++17, nessuna eccezione, niente allocazioni dove si può evitare. La logica in `qk_core` non include ESP-IDF: così si prova sul PC.
- Le versioni di piattaforma e framework sono fissate in `platformio.ini`: un aggiornamento si prova prima di adottarlo, in una richiesta a parte.
- Niente segreti nel codice né negli esempi: indirizzo del server e token arrivano dall'app.

Inviando una modifica accetti che sia distribuita con la stessa licenza del progetto (MIT per il firmware).
