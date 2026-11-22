// Modello della Capsule in JavaScript, per le prove del client senza hardware.
//
// Ricalca il lato Capsule del protocollo (components/qk_core/src/link_session.cpp e
// link_commands.cpp) con la crittografia vera di WebCrypto, e registra ogni operazione
// crittografica: da quella registrazione nascono i vettori con cui le prove in C++ verificano che
// il firmware faccia esattamente gli stessi calcoli (test/vettori/sessione.json).
import { Reassembler, fromBase64, splitMessage, toBase64, toHex } from '../quacky-link.js'

const encoder = new TextEncoder()
const decoder = new TextDecoder()
const subtle = globalThis.crypto.subtle
const SEALED = 0x01

function concat(...parts) {
  const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0))
  let offset = 0
  for (const p of parts) {
    out.set(p, offset)
    offset += p.length
  }
  return out
}

function nonceFor(counter) {
  const nonce = new Uint8Array(12)
  new DataView(nonce.buffer).setBigUint64(4, BigInt(counter))
  return nonce
}

export class ModelloCapsule {
  info = { id: 'A1B2C3D4', fw: '0.1.0', modello: 'capsule-v1.1', configurata: false }
  /** Chiavi di legame conosciute: identificativo -> 32 byte. */
  chiavi = new Map()
  /** La persona preme la papera quando l'app chiede la conferma? */
  tastoPremuto = true
  /** Su USB: autorizzata dopo "autorizza". */
  usbAutorizzata = false
  reti = []
  /** Registro delle operazioni crittografiche, nell'ordine in cui avvengono. */
  crypto = { casuali: [], ecdh: [], hkdf: [], aead: [] }

  #stabilita = false
  #autorizzata = false
  #legata = false
  #rxKey = null
  #txKey = null
  #rx = 0
  #tx = 0

  get autorizzata() {
    return this.#autorizzata
  }

  reset() {
    this.#stabilita = false
    this.#autorizzata = false
    this.#legata = false
    this.#rx = 0
    this.#tx = 0
  }

  #casuali(n) {
    const bytes = globalThis.crypto.getRandomValues(new Uint8Array(n))
    this.crypto.casuali.push(toHex(bytes))
    return bytes
  }

  #chiudi(codice) {
    this.reset()
    return { tipo: 'chiudi', uscita: encoder.encode(JSON.stringify({ t: 'errore', codice })) }
  }

  async #saluto(testo) {
    let saluto
    try {
      saluto = JSON.parse(testo)
    } catch {
      return this.#chiudi('saluto_non_valido')
    }
    if (saluto?.t !== 'ciao') return this.#chiudi('saluto_non_valido')
    if (saluto.v !== 1) return this.#chiudi('versione_non_supportata')
    let pkApp, nApp
    try {
      pkApp = fromBase64(saluto.pk)
      nApp = fromBase64(saluto.n)
    } catch {
      return this.#chiudi('saluto_non_valido')
    }
    if (pkApp.length !== 65 || pkApp[0] !== 4 || nApp.length !== 16) return this.#chiudi('saluto_non_valido')
    const legame = typeof saluto.chiave === 'string' ? this.chiavi.get(saluto.chiave) : undefined
    this.reset()

    // Stesso ordine del firmware: prima la coppia di chiavi, poi i 16 byte casuali.
    const coppia = await subtle.generateKey({ name: 'ECDH', namedCurve: 'P-256' }, true, ['deriveBits'])
    const pk = new Uint8Array(await subtle.exportKey('raw', coppia.publicKey))
    const n = this.#casuali(16)
    const chiaveApp = await subtle.importKey('raw', pkApp, { name: 'ECDH', namedCurve: 'P-256' }, false, [])
    const segreto = new Uint8Array(await subtle.deriveBits({ name: 'ECDH', public: chiaveApp }, coppia.privateKey, 256))
    this.crypto.ecdh.push({ pub: toHex(pk), peer: toHex(pkApp), segreto: toHex(segreto) })

    const salt = concat(nApp, n)
    const ikm = concat(segreto, legame ?? new Uint8Array(32))
    const info = concat(encoder.encode('quacky-link-v1'), pkApp, pk)
    const hkdf = await subtle.importKey('raw', ikm, 'HKDF', false, ['deriveBits'])
    const okm = new Uint8Array(await subtle.deriveBits({ name: 'HKDF', hash: 'SHA-256', salt, info }, hkdf, 512))
    this.crypto.hkdf.push({ salt: toHex(salt), ikm: toHex(ikm), info: toHex(info), okm: toHex(okm) })

    this.#rxKey = okm.slice(0, 32) // app -> Capsule
    this.#txKey = okm.slice(32, 64) // Capsule -> app
    this.#stabilita = true
    this.#legata = legame !== undefined
    const risposta = {
      t: 'ciao',
      v: 1,
      pk: toBase64(pk),
      n: toBase64(n),
      dispositivo: this.info.id,
      fw: this.info.fw,
      modello: this.info.modello,
      configurata: this.info.configurata,
      chiave: this.#legata,
    }
    return { tipo: 'risposta', uscita: encoder.encode(JSON.stringify(risposta)) }
  }

  /** Un messaggio arrivato dal Bluetooth: cosa farne. */
  async ricevi(messaggio) {
    if (messaggio.length === 0) return this.#chiudi('messaggio_vuoto')
    if (messaggio[0] === 0x7b) return this.#saluto(decoder.decode(messaggio))
    if (messaggio[0] !== SEALED) return this.#chiudi('messaggio_non_valido')
    if (!this.#stabilita) return this.#chiudi('sessione_assente')
    if (messaggio.length < 17) return this.#chiudi('messaggio_non_valido')
    const nonce = nonceFor(this.#rx)
    const aad = new Uint8Array([SEALED])
    const chiave = await subtle.importKey('raw', this.#rxKey, { name: 'AES-GCM' }, false, ['decrypt'])
    let chiaro
    try {
      chiaro = new Uint8Array(
        await subtle.decrypt({ name: 'AES-GCM', iv: nonce, additionalData: aad, tagLength: 128 }, chiave, messaggio.subarray(1)),
      )
    } catch {
      return this.#chiudi(this.#legata && this.#rx === 0 ? 'chiave_non_valida' : 'messaggio_non_valido')
    }
    this.crypto.aead.push({
      op: 'apri',
      chiave: toHex(this.#rxKey),
      nonce: toHex(nonce),
      aad: toHex(aad),
      ingresso: toHex(messaggio.subarray(1)),
      uscita: toHex(chiaro),
    })
    this.#rx++
    if (this.#legata) this.#autorizzata = true
    return { tipo: 'comando', uscita: chiaro }
  }

  async sigilla(testo) {
    const nonce = nonceFor(this.#tx)
    const aad = new Uint8Array([SEALED])
    const chiaro = encoder.encode(testo)
    const chiave = await subtle.importKey('raw', this.#txKey, { name: 'AES-GCM' }, false, ['encrypt'])
    const cifrato = new Uint8Array(
      await subtle.encrypt({ name: 'AES-GCM', iv: nonce, additionalData: aad, tagLength: 128 }, chiave, chiaro),
    )
    this.crypto.aead.push({
      op: 'sigilla',
      chiave: toHex(this.#txKey),
      nonce: toHex(nonce),
      aad: toHex(aad),
      ingresso: toHex(chiaro),
      uscita: toHex(cifrato),
    })
    this.#tx++
    return concat(new Uint8Array([SEALED]), cifrato)
  }

  /** Crea una chiave di legame (stesso ordine di estrazioni casuali del firmware). */
  concedi() {
    const id = toHex(this.#casuali(4))
    const chiave = this.#casuali(32)
    this.chiavi.set(id, chiave)
    this.#autorizzata = true
    return { id, chiave }
  }

  /** Esegue un comando (solo quelli che servono alle prove). */
  comando(testo, usb = false) {
    const richiesta = JSON.parse(testo)
    const ok = (extra = {}) => JSON.stringify({ id: richiesta.id, ok: true, ...extra })
    const errore = (codice) => JSON.stringify({ id: richiesta.id, ok: false, codice, errore: codice })
    const autorizzata = usb ? this.usbAutorizzata : this.#autorizzata
    switch (richiesta.cmd) {
      case 'info':
        return ok({ modello: this.info.modello, fw: this.info.fw, proto: 1, dispositivo: this.info.id, configurata: this.info.configurata, collegata: false, autorizzata })
      case 'autorizza': {
        if (!autorizzata && !this.tastoPremuto) return errore('non_confermato')
        if (usb) {
          this.usbAutorizzata = true
          return ok()
        }
        if (this.#autorizzata) return ok()
        const { id, chiave } = this.concedi()
        return ok({ chiave_id: id, chiave: toBase64(chiave) })
      }
      case 'stato':
        return autorizzata || usb ? ok({ stato: { batteria_pct: 80 } }) : errore('non_autorizzata')
      case 'reti.elenco':
        return autorizzata ? ok({ reti: this.reti.map((ssid) => ({ ssid, aperta: false })) }) : errore('non_autorizzata')
      case 'reti.aggiungi':
        if (!autorizzata) return errore('non_autorizzata')
        if (richiesta.password !== 'password-giusta') return errore('password_errata')
        this.reti.push(richiesta.ssid)
        return ok({ provata: true, reti: this.reti.length })
      default:
        return autorizzata ? errore('comando_sconosciuto') : errore('non_autorizzata')
    }
  }
}

/** Trasporto Bluetooth finto: collega un client al modello passando da pacchetti veri. */
export class TrasportoBle {
  kind = 'ble'
  peerId = 'Quacky-C3D4'
  onMessage = null
  onClose = null
  maxPacket = 20
  /** Se impostata, altera i messaggi in arrivo dalla Capsule (per provare le manomissioni). */
  altera = null
  aperture = 0
  #modello
  #versoCapsule = { seq: 0 }
  #versoApp = { seq: 0 }
  #inCapsule = new Reassembler()
  #inApp = new Reassembler()
  #aperto = false

  constructor(modello) {
    this.#modello = modello
  }

  async open() {
    this.aperture++
    this.#aperto = true
    this.#versoCapsule = { seq: 0 }
    this.#versoApp = { seq: 0 }
    this.#inCapsule.reset()
    this.#inApp.reset()
    this.#modello.reset()
  }

  async close() {
    this.#aperto = false
  }

  #consegna(messaggio) {
    const bytes = this.altera ? this.altera(messaggio) : messaggio
    // La Capsule notifica con pacchetti grandi quanto la MTU: qui 100 byte.
    for (const pacchetto of splitMessage(bytes, 100, this.#versoApp)) {
      const completo = this.#inApp.feed(pacchetto)
      if (completo) queueMicrotask(() => this.onMessage?.(completo))
    }
  }

  async send(bytes) {
    if (!this.#aperto) throw new Error('trasporto chiuso')
    for (const pacchetto of splitMessage(bytes, this.maxPacket, this.#versoCapsule)) {
      const messaggio = this.#inCapsule.feed(pacchetto)
      if (!messaggio) continue
      const esito = await this.#modello.ricevi(messaggio)
      if (esito.tipo === 'risposta') {
        this.#consegna(esito.uscita)
      } else if (esito.tipo === 'chiudi') {
        this.#consegna(esito.uscita)
        this.#aperto = false
        queueMicrotask(() => queueMicrotask(() => this.onClose?.()))
      } else {
        const risposta = this.#modello.comando(decoder.decode(esito.uscita))
        this.#consegna(await this.#modello.sigilla(risposta))
      }
    }
  }
}

/** Cavo USB finto: righe JSON in chiaro. */
export class TrasportoUsb {
  kind = 'usb'
  peerId = 'usb'
  onMessage = null
  onClose = null
  #modello

  constructor(modello) {
    this.#modello = modello
  }
  async open() {}
  async close() {}
  async send(bytes) {
    const risposta = this.#modello.comando(decoder.decode(bytes), true)
    queueMicrotask(() => this.onMessage?.(encoder.encode(risposta)))
  }
}
