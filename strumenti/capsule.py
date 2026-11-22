#!/usr/bin/env python3
"""Parla con la Capsule attraverso il cavo USB: stato, diagnosi, reti WiFi, collegamento all'account.

È lo strumento per mettere in servizio una Capsule senza l'app e per capire cosa non va.
Usa gli stessi comandi dell'app (docs/protocollo.md): una riga JSON per richiesta.

    python strumenti/capsule.py stato
    python strumenti/capsule.py diagnosi
    python strumenti/capsule.py rete-aggiungi "Casa"
    python strumenti/capsule.py collega --api https://<progetto>.supabase.co/functions/v1/dispositivo
    python strumenti/capsule.py prova

Password del WiFi e token si digitano quando lo strumento li chiede: non si vedono a schermo e non
restano nella cronologia dei comandi. Serve pyserial (c'è già nell'ambiente di PlatformIO).
"""
from __future__ import annotations

import argparse
import getpass
import json
import os
import sys
import time
import urllib.error
import urllib.request

# Accenti leggibili anche nei terminali di Windows.
for flusso in (sys.stdout, sys.stderr):
    if hasattr(flusso, "reconfigure"):
        flusso.reconfigure(encoding="utf-8")

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    sys.exit("Manca pyserial: pip install pyserial (oppure usa il Python di .venv).")

# USB nativa dell'ESP32-S3 (USB Serial/JTAG).
USB_VID, USB_PID = 0x303A, 0x1001


def trova_porta() -> str:
    porte = [p for p in list_ports.comports() if p.vid == USB_VID and p.pid == USB_PID]
    if not porte:
        elenco = ", ".join(p.device for p in list_ports.comports()) or "nessuna"
        sys.exit(f"Nessuna Capsule trovata. Porte presenti: {elenco}. Collegala con un cavo USB dati "
                 "(non di sola ricarica) oppure indica la porta con --porta.")
    if len(porte) > 1:
        sys.exit("Più di una Capsule collegata: scegli con --porta " + " / ".join(p.device for p in porte))
    return porte[0].device


class Capsule:
    def __init__(self, porta: str, registro: bool = False):
        self.registro = registro
        self.prossimo_id = 1
        self.seriale = serial.Serial()
        self.seriale.port = porta
        self.seriale.baudrate = 115200
        self.seriale.timeout = 0.2
        # Con questi segnali alti l'ESP32-S3 si riavvierebbe all'apertura della porta.
        self.seriale.dtr = False
        self.seriale.rts = False
        self.seriale.open()
        self.resto = b""

    def chiudi(self) -> None:
        self.seriale.close()

    def righe(self, secondi: float):
        """Restituisce le righe complete arrivate entro il tempo dato."""
        fine = time.monotonic() + secondi
        while time.monotonic() < fine:
            dati = self.seriale.read(4096)
            if not dati:
                continue
            self.resto += dati
            while b"\n" in self.resto:
                riga, self.resto = self.resto.split(b"\n", 1)
                yield riga.decode("utf-8", "replace").rstrip("\r")

    def comando(self, cmd: str, attesa: float = 20.0, **parametri) -> dict:
        numero = self.prossimo_id
        self.prossimo_id += 1
        richiesta = json.dumps({"id": numero, "cmd": cmd, **parametri}, ensure_ascii=False)
        self.seriale.write(richiesta.encode("utf-8") + b"\n")
        for riga in self.righe(attesa):
            if riga.startswith("{"):
                try:
                    risposta = json.loads(riga)
                except json.JSONDecodeError:
                    continue
                if risposta.get("id") == numero:
                    return risposta
                if "ev" in risposta:
                    print(f"  avviso: {riga}", file=sys.stderr)
            elif self.registro and riga:
                print(f"  | {riga}", file=sys.stderr)
        return {"ok": False, "codice": "tempo_scaduto", "errore": "La Capsule non ha risposto"}

    def comando_autorizzato(self, cmd: str, attesa: float = 20.0, **parametri) -> dict:
        """Come comando, ma se serve chiede la conferma con la papera e riprova."""
        risposta = self.comando(cmd, attesa, **parametri)
        if risposta.get("codice") != "non_autorizzata":
            return risposta
        print("La Capsule chiede conferma: premi la papera entro 30 secondi (il LED lampeggia bianco)...",
              file=sys.stderr)
        conferma = self.comando("autorizza", 40.0)
        if not conferma.get("ok"):
            return conferma
        return self.comando(cmd, attesa, **parametri)


def chiama_supabase(url: str, chiave: str, percorso: str, corpo: dict, accesso: str | None = None) -> dict:
    richiesta = urllib.request.Request(
        url.rstrip("/") + percorso,
        data=json.dumps(corpo).encode("utf-8"),
        headers={"apikey": chiave, "Content-Type": "application/json",
                 **({"Authorization": f"Bearer {accesso}"} if accesso else {})},
        method="POST",
    )
    try:
        with urllib.request.urlopen(richiesta, timeout=20) as risposta:
            return json.loads(risposta.read().decode("utf-8"))
    except urllib.error.HTTPError as errore:
        testo = errore.read().decode("utf-8", "replace")
        try:
            dettagli = json.loads(testo)
        except json.JSONDecodeError:
            dettagli = {}
        messaggio = dettagli.get("error_description") or dettagli.get("msg") or dettagli.get("message") or testo
        sys.exit(f"Il server ha risposto {errore.code}: {messaggio}")
    except urllib.error.URLError as errore:
        sys.exit(f"Server non raggiungibile: {errore.reason}")


def collega_account(capsule: Capsule, url: str, chiave: str, nome: str, elimina_note: bool) -> dict:
    """Accede all'account, crea la Capsule sul server e le consegna il token senza mostrarlo."""
    email = input("Email dell'account Quacky: ").strip()
    password = getpass.getpass("Password: ")
    sessione = chiama_supabase(url, chiave, "/auth/v1/token?grant_type=password",
                               {"email": email, "password": password})
    creata = chiama_supabase(url, chiave, "/rest/v1/rpc/crea_dispositivo", {"p_nome": nome},
                             sessione["access_token"])
    riga = creata[0] if isinstance(creata, list) else creata
    risposta = capsule.comando_autorizzato(
        "collega", token=riga["token"], api=url.rstrip("/") + "/functions/v1/dispositivo",
        note="elimina" if elimina_note else "tieni")
    if not risposta.get("ok"):
        print("La Capsule non ha accettato il collegamento: quella appena creata sul server resta "
              "inutilizzata e si può eliminare dall'app.", file=sys.stderr)
    return risposta


def mostra(risposta: dict) -> int:
    print(json.dumps(risposta, ensure_ascii=False, indent=2))
    return 0 if risposta.get("ok") else 1


def main() -> int:
    parser = argparse.ArgumentParser(description="Parla con la Capsule Quacky attraverso il cavo USB.")
    parser.add_argument("--porta", help="porta seriale (COM5, /dev/ttyACM0...); senza, la cerca da sé")
    parser.add_argument("--registro", action="store_true", help="mostra anche i messaggi del firmware")
    sub = parser.add_subparsers(dest="azione", required=True)

    sub.add_parser("porte", help="elenca le porte seriali")
    for nome, aiuto in [
        ("info", "modello, firmware, identificativo"),
        ("stato", "batteria, microSD, note in coda, ultimo invio"),
        ("diagnosi", "prova microSD, microfono, orologio, batteria e crittografia"),
        ("autorizza", "chiede la conferma con la papera"),
        ("reti", "reti WiFi salvate"),
        ("cerca", "reti WiFi visibili"),
        ("scollega", "dimentica il collegamento all'account"),
        ("prova", "prova WiFi e server"),
        ("ora", "regola l'orologio con l'ora di questo computer"),
        ("sincronizza", "invia adesso le note in coda"),
        ("note", "note non ancora inviate"),
        ("impostazioni", "mostra le impostazioni"),
        ("riavvia", "riavvia la Capsule"),
        ("registro", "mostra i messaggi del firmware finché non si preme Ctrl+C"),
    ]:
        sub.add_parser(nome, help=aiuto)

    p = sub.add_parser("rete-aggiungi", help="aggiunge una rete WiFi (la password viene chiesta)")
    p.add_argument("ssid")
    p.add_argument("--aperta", action="store_true", help="rete senza password")
    p.add_argument("--senza-prova", action="store_true", help="salva senza provare a collegarsi")

    p = sub.add_parser("rete-rimuovi", help="toglie una rete WiFi salvata")
    p.add_argument("ssid")

    p = sub.add_parser("collega", help="collega la Capsule all'account (il token viene chiesto)")
    p.add_argument("--api", required=True, help="indirizzo della funzione dispositivo")
    p.add_argument("--elimina-note", action="store_true", help="elimina le note già registrate")

    p = sub.add_parser("collega-account",
                       help="accede all'account, crea la Capsule sul server e la collega (chiede email e password)")
    p.add_argument("--supabase", default=os.environ.get("QUACKY_SUPABASE_URL"),
                   help="indirizzo del progetto Supabase (o variabile QUACKY_SUPABASE_URL)")
    p.add_argument("--chiave", default=os.environ.get("QUACKY_SUPABASE_KEY"),
                   help="chiave pubblica sb_publishable_... (o variabile QUACKY_SUPABASE_KEY)")
    p.add_argument("--nome", default="Quacky", help="nome della Capsule nell'app")
    p.add_argument("--elimina-note", action="store_true", help="elimina le note già registrate")

    p = sub.add_parser("imposta", help="cambia impostazioni: nome=valore ...")
    p.add_argument("valori", nargs="+")

    p = sub.add_parser("segnale", help="prova un segnale: trova, inizio, salvata, annullata, errore...")
    p.add_argument("nome")

    p = sub.add_parser("aggiorna", help="installa un firmware da un indirizzo https")
    p.add_argument("--url", required=True)
    p.add_argument("--sha256", required=True)

    p = sub.add_parser("ripristina", help="ripristino di fabbrica")
    p.add_argument("--note", action="store_true", help="elimina anche le note non inviate")

    p = sub.add_parser("raw", help="manda una richiesta JSON così com'è")
    p.add_argument("json")

    args = parser.parse_args()

    if args.azione == "porte":
        for porta in list_ports.comports():
            capsule = " <- Capsule" if (porta.vid, porta.pid) == (USB_VID, USB_PID) else ""
            print(f"{porta.device}  {porta.description}{capsule}")
        return 0

    capsule = Capsule(args.porta or trova_porta(), args.registro or args.azione == "registro")
    try:
        a = args.azione
        if a == "registro":
            print("Messaggi della Capsule (Ctrl+C per uscire):", file=sys.stderr)
            try:
                while True:
                    for riga in capsule.righe(1.0):
                        print(riga)
            except KeyboardInterrupt:
                return 0
        if a == "info":
            return mostra(capsule.comando("info"))
        if a == "stato":
            return mostra(capsule.comando("stato"))
        if a == "diagnosi":
            print("Diagnosi in corso: parla vicino alla Capsule per provare il microfono...", file=sys.stderr)
            return mostra(capsule.comando("diagnosi", 30.0))
        if a == "autorizza":
            print("Premi la papera entro 30 secondi...", file=sys.stderr)
            return mostra(capsule.comando("autorizza", 40.0))
        if a == "reti":
            return mostra(capsule.comando_autorizzato("reti.elenco"))
        if a == "cerca":
            return mostra(capsule.comando_autorizzato("reti.cerca", 30.0))
        if a == "rete-aggiungi":
            password = "" if args.aperta else getpass.getpass(f"Password della rete {args.ssid}: ")
            return mostra(capsule.comando_autorizzato("reti.aggiungi", 45.0, ssid=args.ssid, password=password,
                                                      prova=not args.senza_prova))
        if a == "rete-rimuovi":
            return mostra(capsule.comando_autorizzato("reti.rimuovi", ssid=args.ssid))
        if a == "collega":
            token = getpass.getpass("Token della Capsule (qk_...): ").strip()
            return mostra(capsule.comando_autorizzato("collega", token=token, api=args.api,
                                                      note="elimina" if args.elimina_note else "tieni"))
        if a == "collega-account":
            if not args.supabase or not args.chiave:
                sys.exit("Servono --supabase e --chiave (indirizzo del progetto e chiave pubblica).")
            return mostra(collega_account(capsule, args.supabase, args.chiave, args.nome, args.elimina_note))
        if a == "scollega":
            return mostra(capsule.comando_autorizzato("scollega"))
        if a == "prova":
            return mostra(capsule.comando_autorizzato("prova", 60.0))
        if a == "ora":
            return mostra(capsule.comando_autorizzato("ora", unix=int(time.time())))
        if a == "sincronizza":
            return mostra(capsule.comando_autorizzato("sincronizza"))
        if a == "note":
            return mostra(capsule.comando_autorizzato("note.elenco"))
        if a == "impostazioni":
            return mostra(capsule.comando_autorizzato("impostazioni"))
        if a == "imposta":
            valori = {}
            for voce in args.valori:
                nome, _, valore = voce.partition("=")
                if not valore.lstrip("-").isdigit():
                    sys.exit(f"{voce}: serve nome=numero")
                valori[nome] = int(valore)
            return mostra(capsule.comando_autorizzato("imposta", valori=valori))
        if a == "segnale":
            return mostra(capsule.comando_autorizzato("segnale", nome=args.nome))
        if a == "aggiorna":
            risposta = capsule.comando_autorizzato("aggiorna", url=args.url, sha256=args.sha256)
            if not risposta.get("ok"):
                return mostra(risposta)
            print("Aggiornamento avviato: attendere la fine (qualche minuto)...", file=sys.stderr)
            for riga in capsule.righe(600.0):
                if riga.startswith('{"ev":"aggiornamento"') or '"ev":"aggiornamento"' in riga:
                    print(riga)
                    if '"esito"' in riga:
                        return 0 if '"ok"' in riga else 1
            return 1
        if a == "ripristina":
            conferma = input("Ripristino di fabbrica: reti, collegamento e impostazioni saranno cancellati. Scrivi SI: ")
            if conferma.strip() != "SI":
                return 1
            return mostra(capsule.comando_autorizzato("ripristina", note=args.note))
        if a == "riavvia":
            return mostra(capsule.comando_autorizzato("riavvia"))
        if a == "raw":
            richiesta = json.loads(args.json)
            cmd = richiesta.pop("cmd")
            richiesta.pop("id", None)
            return mostra(capsule.comando(cmd, 60.0, **richiesta))
        return 1
    finally:
        capsule.chiudi()


if __name__ == "__main__":
    sys.exit(main())
