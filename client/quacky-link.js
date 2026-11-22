// Quacky Link: il client con cui l'app (o una pagina web) parla con la Capsule.
//
// Un solo file, senza dipendenze: usa WebCrypto, Web Bluetooth e Web Serial del browser.
// Il protocollo è descritto in docs/protocollo.md; qui c'è l'implementazione lato app.
//
//   const capsule = new Capsule(await BluetoothTransport.request(), { keyStore: new LocalKeyStore() })
//   await capsule.connect()
//   if (!capsule.authorized) await capsule.authorize('Il mio telefono')   // "premi la papera"
//   await capsule.addNetwork('Casa', 'password')
//   await capsule.pair({ token, api })
//
// I tipi TypeScript sono in quacky-link.d.ts.

export const SERVICE_UUID = '8c5f0001-3b2a-4c1d-9e7f-51a6c0de0001'
export const RX_UUID = '8c5f0002-3b2a-4c1d-9e7f-51a6c0de0001' // app -> Capsule
export const TX_UUID = '8c5f0003-3b2a-4c1d-9e7f-51a6c0de0001' // Capsule -> app
export const PROTOCOL_VERSION = 1
export const USB_FILTER = { usbVendorId: 0x303a, usbProductId: 0x1001 } // USB nativa dell'ESP32-S3

const FRAME_START = 0x80
const FRAME_END = 0x40
const FRAME_SEQ = 0x3f
const MAX_MESSAGE = 8192
const SEALED = 0x01
const TAG_BYTES = 16
const INFO_LABEL = 'quacky-link-v1'

const encoder = new TextEncoder()
const decoder = new TextDecoder()
const subtle = () => globalThis.crypto.subtle

// ---------------------------------------------------------------------------- utilità

export function toBase64(bytes) {
  let text = ''
  for (const b of bytes) text += String.fromCharCode(b)
  return btoa(text)
}

export function fromBase64(text) {
  const raw = atob(text)
  const out = new Uint8Array(raw.length)
  for (let i = 0; i < raw.length; i++) out[i] = raw.charCodeAt(i)
  return out
}

export function toHex(bytes) {
  return Array.from(bytes, (b) => b.toString(16).padStart(2, '0')).join('')
}

export function fromHex(text) {
  const out = new Uint8Array(text.length / 2)
  for (let i = 0; i < out.length; i++) out[i] = parseInt(text.slice(i * 2, i * 2 + 2), 16)
  return out
}

function concat(...parts) {
  const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0))
  let offset = 0
  for (const p of parts) {
    out.set(p, offset)
    offset += p.length
  }
  return out
}

/** Errore restituito dalla Capsule: `codice` è per il programma, `message` per la persona. */
export class CapsuleError extends Error {
  constructor(codice, message) {
    super(message || codice)
    this.name = 'CapsuleError'
    this.codice = codice
  }
}

// ---------------------------------------------------------------------------- pacchetti Bluetooth

/** Divide un messaggio in pacchetti; `state.seq` è il contatore del verso di trasmissione. */
export function splitMessage(message, maxPacket, state) {
  const chunk = Math.max(1, maxPacket - 1)
  const packets = []
  let offset = 0
  do {
    const n = Math.min(chunk, message.length - offset)
    let header = state.seq & FRAME_SEQ
    if (offset === 0) header |= FRAME_START
    if (offset + n === message.length) header |= FRAME_END
    const packet = new Uint8Array(n + 1)
    packet[0] = header
    packet.set(message.subarray(offset, offset + n), 1)
    packets.push(packet)
    state.seq = (state.seq + 1) & FRAME_SEQ
    offset += n
  } while (offset < message.length)
  return packets
}

/** Ricompone i messaggi dai pacchetti; `feed` restituisce il messaggio completo oppure null. */
export class Reassembler {
  #parts = []
  #size = 0
  #active = false
  #next = null

  reset() {
    this.#parts = []
    this.#size = 0
    this.#active = false
    this.#next = null
  }

  feed(packet) {
    if (packet.length < 1) return null
    const header = packet[0]
    const seq = header & FRAME_SEQ
    const inOrder = this.#next === null || seq === this.#next
    this.#next = (seq + 1) & FRAME_SEQ
    if (header & FRAME_START) {
      this.#parts = []
      this.#size = 0
      this.#active = true
    } else if (!this.#active || !inOrder) {
      this.#active = false
      this.#parts = []
      return null // pacchetto perso: il messaggio in corso è da buttare
    }
    this.#size += packet.length - 1
    if (this.#size > MAX_MESSAGE) {
      this.#active = false
      this.#parts = []
      return null
    }
    this.#parts.push(packet.subarray(1))
    if (!(header & FRAME_END)) return null
    this.#active = false
    const message = concat(...this.#parts)
    this.#parts = []
    return message
  }
}

// ---------------------------------------------------------------------------- crittografia

async function hkdfSha256(salt, ikm, info, bytes) {
  const key = await subtle().importKey('raw', ikm, 'HKDF', false, ['deriveBits'])
  return new Uint8Array(await subtle().deriveBits({ name: 'HKDF', hash: 'SHA-256', salt, info }, key, bytes * 8))
}

function nonceFor(counter) {
  const nonce = new Uint8Array(12)
  new DataView(nonce.buffer).setBigUint64(4, BigInt(counter))
  return nonce
}

async function aesKey(raw) {
  return subtle().importKey('raw', raw, { name: 'AES-GCM' }, false, ['encrypt', 'decrypt'])
}

/**
 * Sessione cifrata, lato app (vedi components/qk_core/include/qk/link/session.h).
 * Scambio ECDH P-256, chiavi da HKDF-SHA256, messaggi in AES-256-GCM con contatore.
 */
export class SecureSession {
  #keyPair = null
  #publicKey = null
  #nonce = null
  #txKey = null
  #rxKey = null
  #tx = 0
  #rx = 0
  established = false

  /** Primo messaggio, in chiaro. `keyId` è l'identificativo della chiave di legame, se c'è. */
  async hello(keyId) {
    this.established = false
    this.#keyPair = await subtle().generateKey({ name: 'ECDH', namedCurve: 'P-256' }, true, ['deriveBits'])
    this.#publicKey = new Uint8Array(await subtle().exportKey('raw', this.#keyPair.publicKey))
    this.#nonce = globalThis.crypto.getRandomValues(new Uint8Array(16))
    const hello = { t: 'ciao', v: PROTOCOL_VERSION, pk: toBase64(this.#publicKey), n: toBase64(this.#nonce) }
    if (keyId) hello.chiave = keyId
    return encoder.encode(JSON.stringify(hello))
  }

  /**
   * Completa lo scambio con la risposta della Capsule. `linkKey` (32 byte) si usa solo se la
   * Capsule dichiara di conoscerla. Restituisce i dati della Capsule.
   */
  async finish(replyBytes, linkKey) {
    const reply = JSON.parse(decoder.decode(replyBytes))
    if (reply.t === 'errore') throw new CapsuleError(reply.codice, 'La Capsule ha rifiutato il collegamento')
    if (reply.t !== 'ciao' || reply.v !== PROTOCOL_VERSION) throw new CapsuleError('saluto_non_valido')
    const peerPublic = fromBase64(reply.pk)
    const peerNonce = fromBase64(reply.n)
    if (peerPublic.length !== 65 || peerNonce.length !== 16) throw new CapsuleError('saluto_non_valido')

    const peerKey = await subtle().importKey('raw', peerPublic, { name: 'ECDH', namedCurve: 'P-256' }, false, [])
    const shared = new Uint8Array(
      await subtle().deriveBits({ name: 'ECDH', public: peerKey }, this.#keyPair.privateKey, 256),
    )
    const psk = reply.chiave && linkKey ? linkKey : new Uint8Array(32)
    const okm = await hkdfSha256(
      concat(this.#nonce, peerNonce),
      concat(shared, psk),
      concat(encoder.encode(INFO_LABEL), this.#publicKey, peerPublic),
      64,
    )
    this.#txKey = await aesKey(okm.subarray(0, 32)) // app -> Capsule
    this.#rxKey = await aesKey(okm.subarray(32, 64)) // Capsule -> app
    this.#tx = 0
    this.#rx = 0
    this.#keyPair = null
    this.established = true
    return {
      id: reply.dispositivo,
      fw: reply.fw,
      modello: reply.modello,
      configurata: !!reply.configurata,
      chiaveRiconosciuta: !!reply.chiave,
    }
  }

  async seal(text) {
    if (!this.established) throw new CapsuleError('sessione_assente')
    const sealed = new Uint8Array(
      await subtle().encrypt(
        { name: 'AES-GCM', iv: nonceFor(this.#tx), additionalData: new Uint8Array([SEALED]), tagLength: 128 },
        this.#txKey,
        encoder.encode(text),
      ),
    )
    this.#tx++
    return concat(new Uint8Array([SEALED]), sealed)
  }

  async open(message) {
    if (!this.established || message[0] !== SEALED || message.length < 1 + TAG_BYTES) {
      throw new CapsuleError('messaggio_non_valido')
    }
    let plain
    try {
      plain = await subtle().decrypt(
        { name: 'AES-GCM', iv: nonceFor(this.#rx), additionalData: new Uint8Array([SEALED]), tagLength: 128 },
        this.#rxKey,
        message.subarray(1),
      )
    } catch {
      throw new CapsuleError('messaggio_non_valido', 'Messaggio della Capsule non autentico')
    }
    this.#rx++
    return decoder.decode(plain)
  }
}

// ---------------------------------------------------------------------------- chiavi di legame

/** Conserva le chiavi di legame nel browser. Per un'app nativa conviene il portachiavi di sistema. */
export class LocalKeyStore {
  constructor(storageKey = 'quacky.chiavi') {
    this.storageKey = storageKey
  }
  #read() {
    try {
      return JSON.parse(globalThis.localStorage.getItem(this.storageKey) || '{}')
    } catch {
      return {}
    }
  }
  async load(peerId) {
    return this.#read()[peerId] || null
  }
  async save(peerId, key) {
    const all = this.#read()
    all[peerId] = key
    globalThis.localStorage.setItem(this.storageKey, JSON.stringify(all))
  }
  async remove(peerId) {
    const all = this.#read()
    delete all[peerId]
    globalThis.localStorage.setItem(this.storageKey, JSON.stringify(all))
  }
}

export class MemoryKeyStore {
  #keys = new Map()
  async load(peerId) {
    return this.#keys.get(peerId) || null
  }
  async save(peerId, key) {
    this.#keys.set(peerId, key)
  }
  async remove(peerId) {
    this.#keys.delete(peerId)
  }
}

// ---------------------------------------------------------------------------- trasporti
//
// Un trasporto porta messaggi interi: { kind, peerId, open(), close(), send(bytes), onMessage, onClose }.

/** Cavo USB (Web Serial): righe di testo JSON. Le altre righe sono messaggi di diagnostica. */
export class SerialTransport {
  kind = 'usb'
  peerId = 'usb'
  onMessage = null
  onClose = null
  /** Riceve le righe che non sono del protocollo (il registro del firmware). */
  onLog = null
  #port
  #writer = null
  #reader = null
  #closed = false

  constructor(port) {
    this.#port = port
  }

  static get supported() {
    return typeof navigator !== 'undefined' && 'serial' in navigator
  }

  /** Apre la finestra del browser per scegliere la porta. Va chiamato da un gesto dell'utente. */
  static async request() {
    return new SerialTransport(await navigator.serial.requestPort({ filters: [USB_FILTER] }))
  }

  async open() {
    await this.#port.open({ baudRate: 115200 })
    this.#writer = this.#port.writable.getWriter()
    this.#reader = this.#port.readable.getReader()
    this.#closed = false
    this.#readLoop()
  }

  async #readLoop() {
    let pending = ''
    try {
      for (;;) {
        const { value, done } = await this.#reader.read()
        if (done) break
        pending += decoder.decode(value, { stream: true })
        let end
        while ((end = pending.indexOf('\n')) >= 0) {
          const line = pending.slice(0, end).replace(/\r$/, '')
          pending = pending.slice(end + 1)
          if (line.startsWith('{')) this.onMessage?.(encoder.encode(line))
          else if (line) this.onLog?.(line)
        }
      }
    } catch {
      // cavo staccato
    }
    if (!this.#closed) this.onClose?.()
  }

  async send(bytes) {
    await this.#writer.write(concat(bytes, encoder.encode('\n')))
  }

  async close() {
    this.#closed = true
    try {
      await this.#reader?.cancel()
      this.#reader?.releaseLock()
      this.#writer?.releaseLock()
      await this.#port.close()
    } catch {
      // già chiusa
    }
  }
}

/** Bluetooth LE (Web Bluetooth). I messaggi viaggiano a pacchetti. */
export class BluetoothTransport {
  kind = 'ble'
  onMessage = null
  onClose = null
  /**
   * Byte per pacchetto in scrittura, intestazione compresa. 20 funziona con qualsiasi telefono;
   * un'app nativa che conosce la MTU può alzarlo fino a MTU - 3.
   */
  maxPacket = 20
  #device
  #rx = null
  #tx = null
  #seq = { seq: 0 }
  #reassembler = new Reassembler()
  #onValue = (event) => {
    const view = event.target.value
    const message = this.#reassembler.feed(new Uint8Array(view.buffer, view.byteOffset, view.byteLength))
    if (message) this.onMessage?.(message)
  }
  #onDisconnect = () => this.onClose?.()

  constructor(device) {
    this.#device = device
  }

  static get supported() {
    return typeof navigator !== 'undefined' && 'bluetooth' in navigator
  }

  /** Apre la finestra del browser con le Capsule vicine. Va chiamato da un gesto dell'utente. */
  static async request() {
    return new BluetoothTransport(await navigator.bluetooth.requestDevice({ filters: [{ services: [SERVICE_UUID] }] }))
  }

  /** Nome annunciato ("Quacky-A1B2"): distingue una Capsule dall'altra per le chiavi di legame. */
  get peerId() {
    return this.#device.name || this.#device.id
  }

  async open() {
    const server = await this.#device.gatt.connect()
    const service = await server.getPrimaryService(SERVICE_UUID)
    this.#rx = await service.getCharacteristic(RX_UUID)
    this.#tx = await service.getCharacteristic(TX_UUID)
    this.#seq = { seq: 0 }
    this.#reassembler.reset()
    this.#tx.addEventListener('characteristicvaluechanged', this.#onValue)
    this.#device.addEventListener('gattserverdisconnected', this.#onDisconnect)
    await this.#tx.startNotifications()
  }

  async send(bytes) {
    for (const packet of splitMessage(bytes, this.maxPacket, this.#seq)) {
      await this.#rx.writeValueWithResponse(packet)
    }
  }

  async close() {
    this.#device.removeEventListener('gattserverdisconnected', this.#onDisconnect)
    this.#tx?.removeEventListener('characteristicvaluechanged', this.#onValue)
    if (this.#device.gatt.connected) this.#device.gatt.disconnect()
  }
}

// ---------------------------------------------------------------------------- la Capsule

const DEFAULT_TIMEOUT_MS = 20000

export class Capsule {
  /** Dati ricevuti al collegamento: { id, fw, modello, configurata }. */
  device = null
  /** Vero se la Capsule accetta i comandi senza chiedere di premere la papera. */
  authorized = false
  /** Riceve gli avvisi spontanei: { ev: 'nota' | 'aggiornamento', ... }. */
  onEvent = null
  /** Chiamato quando il collegamento cade. */
  onClose = null

  #transport
  #keyStore
  #session = null
  #nextId = 1
  #pending = new Map()
  #plainWaiter = null

  /**
   * @param transport SerialTransport, BluetoothTransport o un oggetto con la stessa forma
   * @param options.keyStore dove conservare le chiavi di legame (solo Bluetooth)
   */
  constructor(transport, options = {}) {
    this.#transport = transport
    this.#keyStore = options.keyStore || new MemoryKeyStore()
  }

  get transport() {
    return this.#transport
  }

  async connect() {
    this.#transport.onMessage = (bytes) => this.#receive(bytes)
    this.#transport.onClose = () => this.#closed()
    await this.#transport.open()
    if (this.#transport.kind === 'ble') {
      await this.#handshake(true)
    } else {
      const info = await this.command('info')
      this.device = { id: info.dispositivo, fw: info.fw, modello: info.modello, configurata: info.configurata }
      this.authorized = !!info.autorizzata
    }
    return this.device
  }

  async #handshake(allowRetry) {
    const peerId = this.#transport.peerId
    const stored = await this.#keyStore.load(peerId)
    this.#session = new SecureSession()
    const reply = await this.#plainExchange(await this.#session.hello(stored?.id))
    const info = await this.#session.finish(reply, stored ? fromBase64(stored.chiave) : null)
    this.device = { id: info.id, fw: info.fw, modello: info.modello, configurata: info.configurata }
    // La Capsule non conosce più la chiave (è stata ripristinata): va dimenticata anche qui.
    if (stored && !info.chiaveRiconosciuta) await this.#keyStore.remove(peerId)
    try {
      this.authorized = !!(await this.command('info')).autorizzata
    } catch (error) {
      // Chiave di legame sbagliata: la Capsule chiude. Si dimentica la chiave e si ricomincia.
      if (error instanceof CapsuleError && error.codice === 'chiave_non_valida' && allowRetry) {
        await this.#keyStore.remove(peerId)
        await this.#transport.close().catch(() => {})
        await this.#transport.open()
        return this.#handshake(false)
      }
      throw error
    }
  }

  #plainExchange(bytes) {
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.#plainWaiter = null
        reject(new CapsuleError('tempo_scaduto', 'La Capsule non risponde'))
      }, DEFAULT_TIMEOUT_MS)
      this.#plainWaiter = (reply) => {
        clearTimeout(timer)
        this.#plainWaiter = null
        resolve(reply)
      }
      this.#transport.send(bytes).catch((error) => {
        clearTimeout(timer)
        this.#plainWaiter = null
        reject(error)
      })
    })
  }

  async #receive(bytes) {
    let text
    if (this.#transport.kind === 'ble') {
      if (bytes[0] === 0x7b) {
        // In chiaro arrivano solo la risposta al saluto e gli errori che chiudono la sessione.
        if (this.#plainWaiter) return this.#plainWaiter(bytes)
        let error = null
        try {
          const parsed = JSON.parse(decoder.decode(bytes))
          if (parsed.t === 'errore') error = new CapsuleError(parsed.codice, 'La Capsule ha chiuso la sessione')
        } catch {
          // messaggio illeggibile: ignorato
        }
        if (error) this.#failAll(error)
        return
      }
      try {
        text = await this.#session.open(bytes)
      } catch (error) {
        return this.#failAll(error)
      }
    } else {
      text = decoder.decode(bytes)
    }

    let message
    try {
      message = JSON.parse(text)
    } catch {
      return
    }
    if (message.ev) return this.onEvent?.(message)
    const waiter = this.#pending.get(message.id)
    if (!waiter) return
    this.#pending.delete(message.id)
    clearTimeout(waiter.timer)
    if (message.ok) waiter.resolve(message)
    else waiter.reject(new CapsuleError(message.codice || 'errore', message.errore))
  }

  #failAll(error) {
    for (const waiter of this.#pending.values()) {
      clearTimeout(waiter.timer)
      waiter.reject(error)
    }
    this.#pending.clear()
  }

  #closed() {
    this.#failAll(new CapsuleError('scollegata', 'Collegamento con la Capsule interrotto'))
    this.onClose?.()
  }

  /** Manda un comando e aspetta la risposta. Lancia CapsuleError se la Capsule risponde con un errore. */
  async command(cmd, params = {}, { timeoutMs = DEFAULT_TIMEOUT_MS } = {}) {
    const id = this.#nextId++
    const text = JSON.stringify({ id, cmd, ...params })
    const bytes = this.#transport.kind === 'ble' ? await this.#session.seal(text) : encoder.encode(text)
    const reply = new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.#pending.delete(id)
        reject(new CapsuleError('tempo_scaduto', 'La Capsule non risponde'))
      }, timeoutMs)
      this.#pending.set(id, { resolve, reject, timer })
    })
    await this.#transport.send(bytes)
    return reply
  }

  async close() {
    await this.#transport.close()
  }

  // ------------------------------------------------------------------ comandi

  /** Chiede alla persona di premere la papera (30 secondi). `name` è il nome di questa app. */
  async authorize(name = '') {
    const reply = await this.command('autorizza', name ? { nome: name } : {}, { timeoutMs: 45000 })
    if (reply.chiave) {
      await this.#keyStore.save(this.#transport.peerId, { id: reply.chiave_id, chiave: reply.chiave })
    }
    this.authorized = true
  }

  info() {
    return this.command('info')
  }
  async status() {
    return (await this.command('stato')).stato
  }
  /** Prova microSD, microfono, orologio, batteria e crittografia: dura un paio di secondi. */
  async diagnose() {
    return (await this.command('diagnosi', {}, { timeoutMs: 30000 })).diagnosi
  }
  async networks() {
    return (await this.command('reti.elenco')).reti
  }
  async scanNetworks() {
    return (await this.command('reti.cerca', {}, { timeoutMs: 30000 })).reti
  }
  /** Con `test` (predefinito) la Capsule prova a collegarsi prima di salvare la rete. */
  addNetwork(ssid, password = '', { test = true } = {}) {
    return this.command('reti.aggiungi', { ssid, password, prova: test }, { timeoutMs: 45000 })
  }
  removeNetwork(ssid) {
    return this.command('reti.rimuovi', { ssid })
  }
  /**
   * Collega la Capsule all'account: `token` viene da rpc('crea_dispositivo'), `api` è l'indirizzo
   * della funzione "dispositivo". `notes`: 'tieni' (predefinito) o 'elimina' le note già registrate.
   */
  pair({ token, api, notes = 'tieni' }) {
    return this.command('collega', { token, api, note: notes })
  }
  unpair() {
    return this.command('scollega')
  }
  /** Prova il percorso completo: WiFi e server. */
  async test() {
    return (await this.command('prova', {}, { timeoutMs: 60000 })).prova
  }
  setClock(date = new Date()) {
    return this.command('ora', { unix: Math.floor(date.getTime() / 1000) })
  }
  async settings() {
    return (await this.command('impostazioni')).impostazioni
  }
  async setSettings(values) {
    return (await this.command('imposta', { valori: values })).impostazioni
  }
  sync() {
    return this.command('sincronizza')
  }
  async notes() {
    return (await this.command('note.elenco')).note
  }
  /** Avvia l'aggiornamento; l'avanzamento arriva in onEvent ({ ev: 'aggiornamento', percento }). */
  update(url, sha256) {
    return this.command('aggiorna', { url, sha256 })
  }
  signal(name) {
    return this.command('segnale', { nome: name }, { timeoutMs: 10000 })
  }
  forgetKeys() {
    return this.command('chiavi.dimentica')
  }
  /** Ripristino di fabbrica. Con `notes` elimina anche le note non ancora inviate. */
  reset({ notes = false } = {}) {
    return this.command('ripristina', { note: notes })
  }
  restart() {
    return this.command('riavvia')
  }
}
