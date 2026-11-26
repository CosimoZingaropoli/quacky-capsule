// Tipi di quacky-link.js: il client con cui l'app parla con la Capsule.

export const SERVICE_UUID: string
export const RX_UUID: string
export const TX_UUID: string
export const PROTOCOL_VERSION: number
export const USB_FILTER: { usbVendorId: number; usbProductId: number }

export function toBase64(bytes: Uint8Array): string
export function fromBase64(text: string): Uint8Array
export function toHex(bytes: Uint8Array): string
export function fromHex(text: string): Uint8Array

/** Codici d'errore che la Capsule può restituire (oltre a quelli del WiFi e dell'aggiornamento). */
export type CodiceErrore =
  | 'non_autorizzata'
  | 'non_confermato'
  | 'richiesta_non_valida'
  | 'comando_sconosciuto'
  | 'ssid_non_valido'
  | 'password_non_valida'
  | 'rete_non_trovata'
  | 'password_errata'
  | 'nessun_indirizzo'
  | 'tempo_scaduto'
  | 'occupata'
  | 'token_non_valido'
  | 'indirizzo_non_valido'
  | 'ora_non_valida'
  | 'valore_non_valido'
  | 'impostazione_sconosciuta'
  | 'impronta_non_valida'
  | 'batteria_scarica'
  | 'gia_in_corso'
  | 'chiave_non_valida'
  | 'messaggio_non_valido'
  | 'scollegata'
  | (string & {})

export class CapsuleError extends Error {
  constructor(codice: CodiceErrore, message?: string)
  codice: CodiceErrore
}

export function splitMessage(message: Uint8Array, maxPacket: number, state: { seq: number }): Uint8Array[]

export class Reassembler {
  reset(): void
  /** Restituisce il messaggio completo, oppure null se mancano pacchetti. */
  feed(packet: Uint8Array): Uint8Array | null
}

export class SecureSession {
  established: boolean
  hello(keyId?: string): Promise<Uint8Array>
  finish(
    reply: Uint8Array,
    linkKey?: Uint8Array | null,
  ): Promise<{ id: string; fw: string; modello: string; configurata: boolean; chiaveRiconosciuta: boolean }>
  seal(text: string): Promise<Uint8Array>
  open(message: Uint8Array): Promise<string>
}

/** Chiave di legame: consegnata dalla Capsule dopo la conferma con la papera. */
export interface ChiaveDiLegame {
  id: string
  /** 32 byte in base64. */
  chiave: string
}

export interface KeyStore {
  load(peerId: string): Promise<ChiaveDiLegame | null>
  save(peerId: string, key: ChiaveDiLegame): Promise<void>
  remove(peerId: string): Promise<void>
}

export class LocalKeyStore implements KeyStore {
  constructor(storageKey?: string)
  load(peerId: string): Promise<ChiaveDiLegame | null>
  save(peerId: string, key: ChiaveDiLegame): Promise<void>
  remove(peerId: string): Promise<void>
}

export class MemoryKeyStore implements KeyStore {
  load(peerId: string): Promise<ChiaveDiLegame | null>
  save(peerId: string, key: ChiaveDiLegame): Promise<void>
  remove(peerId: string): Promise<void>
}

/** Un trasporto porta messaggi interi tra l'app e la Capsule. */
export interface Transport {
  readonly kind: 'usb' | 'ble'
  readonly peerId: string
  onMessage: ((message: Uint8Array) => void) | null
  onClose: (() => void) | null
  open(): Promise<void>
  close(): Promise<void>
  send(message: Uint8Array): Promise<void>
}

export class SerialTransport implements Transport {
  static readonly supported: boolean
  /** Apre la finestra del browser per scegliere la porta: va chiamato da un gesto dell'utente. */
  static request(): Promise<SerialTransport>
  constructor(port: unknown)
  readonly kind: 'usb'
  readonly peerId: string
  onMessage: ((message: Uint8Array) => void) | null
  onClose: (() => void) | null
  /** Riceve le righe del registro del firmware. */
  onLog: ((line: string) => void) | null
  open(): Promise<void>
  close(): Promise<void>
  send(message: Uint8Array): Promise<void>
}

export class BluetoothTransport implements Transport {
  static readonly supported: boolean
  /** Apre la finestra del browser con le Capsule vicine: va chiamato da un gesto dell'utente. */
  static request(): Promise<BluetoothTransport>
  constructor(device: unknown)
  readonly kind: 'ble'
  readonly peerId: string
  /** Byte per pacchetto in scrittura (predefinito 20, sicuro con ogni telefono). */
  maxPacket: number
  onMessage: ((message: Uint8Array) => void) | null
  onClose: (() => void) | null
  open(): Promise<void>
  close(): Promise<void>
  send(message: Uint8Array): Promise<void>
}

export interface DatiCapsule {
  /** Otto cifre esadecimali che distinguono una Capsule dall'altra. */
  id: string
  fw: string
  modello: string
  /** Ha almeno una rete WiFi ed è collegata a un account. */
  configurata: boolean
}

export interface Stato {
  dispositivo: string
  fw: string
  attiva_da_s: number
  batteria_mv?: number
  batteria_pct: number | null
  alimentazione: 'usb' | 'batteria'
  microsd: boolean
  // Dove stanno le note: sulla microSD o, se manca, nella memoria interna (un minuto e mezzo di audio).
  memoria?: 'microsd' | 'interna'
  spazio_totale_mb?: number
  spazio_libero_mb?: number
  note_in_attesa?: number
  note_scartate?: number
  ora: string
  ora_valida: boolean
  configurata: boolean
  collegata: boolean
  reti: number
  registrazione: boolean
  invio_in_corso: boolean
  invio: {
    ultimo_contatto: string | null
    /** Il token non è più valido: va rifatto il collegamento all'account. */
    ricollega: boolean
    tentativi_falliti: number
    errore?: string
    pausa_fino?: string
  }
  ultima_registrazione?: { durata_ms: number; picco: number; livello: number; saturati: number; persi: number }
}

export interface Diagnosi {
  fw: string
  dispositivo: string
  ultimo_avvio: string
  memoria_libera: number
  memoria_minima: number
  partizione?: string
  tasto_premuto: boolean
  batteria_mv: number
  batteria_ok: boolean
  orologio: { risponde: boolean; regolato: boolean; ora: string }
  microsd?: { montata: boolean; memoria?: 'microsd' | 'interna'; totale_mb?: number; libero_mb?: number; scrittura?: boolean; note_in_attesa?: number; note_scartate?: number }
  microfono?: { risponde: boolean; livello?: number; picco?: number; sembra_muto?: boolean }
  crittografia?: { hkdf: boolean; aes_gcm: boolean; ecdh: boolean }
  nota?: string
}

export interface ReteSalvata {
  ssid: string
  aperta: boolean
}

export interface ReteVisibile {
  ssid: string
  /** Potenza del segnale in dBm (più vicino a zero = più forte). */
  rssi: number
  sicura: boolean
  salvata: boolean
}

export interface EsitoProva {
  wifi: { ok: boolean; ssid?: string; rssi?: number; codice?: CodiceErrore }
  server: { ok?: boolean; stato?: number; codice?: string; errore?: string; ora_server?: string }
}

export interface Impostazioni {
  durata_max_s: number
  durata_min_ms: number
  pressione_avvio_ms: number
  pressione_continua_ms: number
  /** 0 automatico, 1 a interruttore, 2 a pressione. */
  modo_tasto: 0 | 1 | 2
  /** Guadagno del microfono in sedicesimi (128 = 8 volte). */
  guadagno: number
  volume: 0 | 1 | 2 | 3
  led: 0 | 1 | 2 | 3
  invio_max_min: number
  contatto_h: number
  bluetooth: 0 | 1
  microfono_sinistro: 0 | 1
}

export interface NotaInAttesa {
  id: string
  numero: number
  registrata_il: string | null
  durata_ms: number
  byte: number
  tentativi: number
  errore?: string
  recuperata?: boolean
}

export type Evento =
  | { ev: 'nota'; id: string; durata_ms: number }
  | { ev: 'aggiornamento'; percento?: number; esito?: 'ok' | 'errore'; codice?: string }

export type NomeSegnale =
  | 'trova'
  | 'inizio'
  | 'salvata'
  | 'annullata'
  | 'errore'
  | 'batteria'
  | 'non_collegata'
  | 'invio'
  | 'conferma'
  | 'promemoria'

export class Capsule {
  constructor(transport: Transport, options?: { keyStore?: KeyStore })
  readonly transport: Transport
  device: DatiCapsule | null
  /** Vero se la Capsule accetta i comandi senza chiedere di premere la papera. */
  authorized: boolean
  onEvent: ((event: Evento) => void) | null
  onClose: (() => void) | null

  connect(): Promise<DatiCapsule>
  close(): Promise<void>
  command<T = Record<string, unknown>>(
    cmd: string,
    params?: Record<string, unknown>,
    options?: { timeoutMs?: number },
  ): Promise<T & { id: number; ok: true }>

  /** Chiede alla persona di premere la papera entro 30 secondi. */
  authorize(name?: string): Promise<void>
  info(): Promise<{ modello: string; fw: string; proto: number; dispositivo: string; configurata: boolean; collegata: boolean; autorizzata: boolean }>
  status(): Promise<Stato>
  diagnose(): Promise<Diagnosi>
  networks(): Promise<ReteSalvata[]>
  scanNetworks(): Promise<ReteVisibile[]>
  addNetwork(ssid: string, password?: string, options?: { test?: boolean }): Promise<{ provata: boolean; reti: number }>
  removeNetwork(ssid: string): Promise<unknown>
  pair(params: { token: string; api: string; notes?: 'tieni' | 'elimina' }): Promise<{ configurata: boolean }>
  unpair(): Promise<unknown>
  test(): Promise<EsitoProva>
  setClock(date?: Date): Promise<unknown>
  settings(): Promise<Impostazioni>
  setSettings(values: Partial<Impostazioni>): Promise<Impostazioni>
  sync(): Promise<unknown>
  notes(): Promise<NotaInAttesa[]>
  update(url: string, sha256: string): Promise<unknown>
  signal(name: NomeSegnale): Promise<unknown>
  forgetKeys(): Promise<unknown>
  reset(options?: { notes?: boolean }): Promise<unknown>
  restart(): Promise<unknown>
}
