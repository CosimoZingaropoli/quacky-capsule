// Prove del client:  node --test client/prova/
import assert from 'node:assert/strict'
import { test } from 'node:test'

import {
  Capsule,
  CapsuleError,
  MemoryKeyStore,
  Reassembler,
  SecureSession,
  fromBase64,
  fromHex,
  splitMessage,
  toBase64,
  toHex,
} from '../quacky-link.js'
import { ModelloCapsule, TrasportoBle, TrasportoUsb } from './modello-capsule.js'

const subtle = globalThis.crypto.subtle

// Gli stessi risultati noti che il firmware controlla con il comando "diagnosi" (PsaCrypto::self_test):
// se WebCrypto e la Capsule li ottengono entrambi, parlano la stessa lingua.
test('vettori noti: HKDF, AES-GCM, ECDH', async () => {
  // RFC 5869, caso di prova 1.
  const hkdfKey = await subtle.importKey('raw', new Uint8Array(22).fill(0x0b), 'HKDF', false, ['deriveBits'])
  const okm = await subtle.deriveBits(
    { name: 'HKDF', hash: 'SHA-256', salt: fromHex('000102030405060708090a0b0c'), info: fromHex('f0f1f2f3f4f5f6f7f8f9') },
    hkdfKey,
    42 * 8,
  )
  assert.equal(
    toHex(new Uint8Array(okm)),
    '3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865',
  )

  // AES-256-GCM, vettore NIST: chiave e nonce a zero, 16 byte a zero.
  const aes = await subtle.importKey('raw', new Uint8Array(32), { name: 'AES-GCM' }, false, ['encrypt'])
  const sealed = await subtle.encrypt({ name: 'AES-GCM', iv: new Uint8Array(12), tagLength: 128 }, aes, new Uint8Array(16))
  assert.equal(toHex(new Uint8Array(sealed)), 'cea7403d4d606b6e074ec5d3baf39d18d0d1c8a799996bf0265b98b5d48ab919')

  // ECDH P-256, RFC 5903 sezione 8.1.
  const b64url = (hex) => Buffer.from(hex, 'hex').toString('base64url')
  const privata = await subtle.importKey(
    'jwk',
    {
      kty: 'EC',
      crv: 'P-256',
      d: b64url('c88f01f510d9ac3f70a292daa2316de544e9aab8afe84049c62a9c57862d1433'),
      x: b64url('dad0b65394221cf9b051e1feca5787d098dfe637fc90b9ef945d0c3772581180'),
      y: b64url('5271a0461cdb8252d61f1c456fa3e59ab1f45b33accf5f58389e0577b8990bb3'),
    },
    { name: 'ECDH', namedCurve: 'P-256' },
    false,
    ['deriveBits'],
  )
  const pubblica = await subtle.importKey(
    'raw',
    fromHex(
      '04d12dfb5289c8d4f81208b70270398c342296970a0bccb74c736fc7554494bf63' +
        '56fbf3ca366cc23e8157854c13c58d6aac23f046ada30f8353e74f33039872ab',
    ),
    { name: 'ECDH', namedCurve: 'P-256' },
    false,
    [],
  )
  const segreto = await subtle.deriveBits({ name: 'ECDH', public: pubblica }, privata, 256)
  assert.equal(toHex(new Uint8Array(segreto)), 'd6840f6b42f6edafd13116e0e12565202fef8e9ece7dce03812464d04b9442de')
})

test('base64 ed esadecimale', () => {
  const bytes = new Uint8Array([0, 255, 16, 128, 127])
  assert.deepEqual(fromBase64(toBase64(bytes)), bytes)
  assert.equal(toBase64(new TextEncoder().encode('quack')), 'cXVhY2s=')
  assert.deepEqual(fromHex(toHex(bytes)), bytes)
})

test('pacchetti: messaggio lungo, corto e pacchetto perso', () => {
  const messaggio = Uint8Array.from({ length: 1000 }, (_, i) => (i * 7) & 255)
  const stato = { seq: 62 } // vicino al giro del contatore
  const pacchetti = splitMessage(messaggio, 244, stato)
  assert.equal(pacchetti.length, 5)
  assert.ok(pacchetti[0][0] & 0x80)
  assert.ok(pacchetti.at(-1)[0] & 0x40)
  const r = new Reassembler()
  let completo = null
  for (const p of pacchetti) completo = r.feed(p)
  assert.deepEqual(completo, messaggio)

  const corto = splitMessage(new Uint8Array([123, 125]), 20, stato)
  assert.equal(corto.length, 1)
  assert.equal(corto[0][0] & 0xc0, 0xc0)
  assert.deepEqual(r.feed(corto[0]), new Uint8Array([123, 125]))

  // Il secondo pacchetto si perde: il messaggio è scartato, il successivo passa.
  const altri = splitMessage(messaggio, 200, stato)
  const perso = new Reassembler()
  assert.equal(perso.feed(altri[0]), null)
  assert.equal(perso.feed(altri[2]), null)
  let dopo = null
  for (const p of splitMessage(messaggio, 200, stato)) dopo = perso.feed(p)
  assert.deepEqual(dopo, messaggio)
})

test('Bluetooth: collegamento, conferma con la papera e chiave di legame', async () => {
  const modello = new ModelloCapsule()
  const chiavi = new MemoryKeyStore()
  const trasporto = new TrasportoBle(modello)
  const capsule = new Capsule(trasporto, { keyStore: chiavi })

  const dati = await capsule.connect()
  assert.equal(dati.id, 'A1B2C3D4')
  assert.equal(dati.fw, '0.1.0')
  assert.equal(capsule.authorized, false)
  await assert.rejects(capsule.networks(), (e) => e instanceof CapsuleError && e.codice === 'non_autorizzata')

  // Nessuno preme la papera.
  modello.tastoPremuto = false
  await assert.rejects(capsule.authorize('Telefono'), (e) => e.codice === 'non_confermato')
  assert.equal(capsule.authorized, false)
  assert.equal(await chiavi.load(trasporto.peerId), null)

  modello.tastoPremuto = true
  await capsule.authorize('Telefono')
  assert.equal(capsule.authorized, true)
  const salvata = await chiavi.load(trasporto.peerId)
  assert.equal(salvata.id.length, 8)
  assert.equal(fromBase64(salvata.chiave).length, 32)
  assert.deepEqual(await capsule.networks(), [])
  await assert.rejects(capsule.addNetwork('Casa', 'password-sbagliata'), (e) => e.codice === 'password_errata')
  await capsule.addNetwork('Casa', 'password-giusta')
  assert.deepEqual(await capsule.networks(), [{ ssid: 'Casa', aperta: false }])
  await capsule.close()

  // La volta dopo: autorizzata senza toccare la papera.
  modello.tastoPremuto = false
  const dopo = new Capsule(new TrasportoBle(modello), { keyStore: chiavi })
  await dopo.connect()
  assert.equal(dopo.authorized, true)
  assert.deepEqual(await dopo.networks(), [{ ssid: 'Casa', aperta: false }])
})

test('Bluetooth: chiave di legame sbagliata o dimenticata dalla Capsule', async () => {
  const modello = new ModelloCapsule()
  const chiavi = new MemoryKeyStore()
  const primo = new Capsule(new TrasportoBle(modello), { keyStore: chiavi })
  await primo.connect()
  await primo.authorize()
  const buona = await chiavi.load('Quacky-C3D4')

  // L'app ha una chiave rovinata: la Capsule chiude, il client la dimentica e si ricollega da zero.
  await chiavi.save('Quacky-C3D4', { id: buona.id, chiave: toBase64(new Uint8Array(32).fill(7)) })
  const trasporto = new TrasportoBle(modello)
  const rovinata = new Capsule(trasporto, { keyStore: chiavi })
  await rovinata.connect()
  assert.equal(rovinata.authorized, false)
  assert.equal(await chiavi.load('Quacky-C3D4'), null)
  assert.equal(trasporto.aperture, 2)

  // La Capsule è stata ripristinata: la chiave dell'app non esiste più nemmeno lì.
  await chiavi.save('Quacky-C3D4', buona)
  modello.chiavi.clear()
  const ripristinata = new Capsule(new TrasportoBle(modello), { keyStore: chiavi })
  await ripristinata.connect()
  assert.equal(ripristinata.authorized, false)
  assert.equal(await chiavi.load('Quacky-C3D4'), null)
})

test('Bluetooth: un messaggio manomesso non passa', async () => {
  const modello = new ModelloCapsule()
  const trasporto = new TrasportoBle(modello)
  const capsule = new Capsule(trasporto)
  await capsule.connect()
  trasporto.altera = (messaggio) => {
    const copia = messaggio.slice()
    copia[copia.length - 1] ^= 1
    return copia
  }
  await assert.rejects(capsule.info(), (e) => e.codice === 'messaggio_non_valido')
})

test('sessione: i due versi usano chiavi diverse e i contatori avanzano', async () => {
  const modello = new ModelloCapsule()
  const app = new SecureSession()
  const saluto = await modello.ricevi(await app.hello())
  assert.equal(saluto.tipo, 'risposta')
  const dati = await app.finish(saluto.uscita, null)
  assert.equal(dati.chiaveRiconosciuta, false)

  const uno = await app.seal('{"id":1,"cmd":"info"}')
  const due = await app.seal('{"id":1,"cmd":"info"}')
  assert.notDeepEqual(uno, due) // stesso testo, contatore diverso
  assert.equal((await modello.ricevi(uno)).tipo, 'comando')
  // Ripetere il primo messaggio non funziona: la Capsule chiude.
  const ripetuto = await modello.ricevi(uno)
  assert.equal(ripetuto.tipo, 'chiudi')

  // Un comando in chiaro non è mai accettato.
  const chiaro = await modello.ricevi(new TextEncoder().encode('{"cmd":"stato"}'))
  assert.equal(chiaro.tipo, 'chiudi')
})

test('USB: comandi in chiaro e conferma', async () => {
  const modello = new ModelloCapsule()
  const capsule = new Capsule(new TrasportoUsb(modello))
  const dati = await capsule.connect()
  assert.equal(dati.modello, 'capsule-v1.1')
  assert.equal(capsule.authorized, false)
  assert.deepEqual(await capsule.status(), { batteria_pct: 80 }) // con il cavo lo stato si legge subito
  await assert.rejects(capsule.networks(), (e) => e.codice === 'non_autorizzata')
  await capsule.authorize()
  assert.equal(capsule.authorized, true)
  assert.deepEqual(await capsule.networks(), [])
})

test('una Capsule che non risponde fa scadere il comando', async () => {
  const muta = { kind: 'usb', peerId: 'usb', open: async () => {}, close: async () => {}, send: async () => {} }
  const capsule = new Capsule(muta)
  capsule.connect().catch(() => {})
  await assert.rejects(capsule.command('stato', {}, { timeoutMs: 30 }), (e) => e.codice === 'tempo_scaduto')
})

// L'app ne tiene una copia in app/src/lib/capsule: deve restare identica a questa.
test("la copia del client nell'app è identica", async () => {
  const { readFile } = await import('node:fs/promises')
  const qui = new URL('../', import.meta.url)
  const app = new URL('../../../app/src/lib/capsule/', import.meta.url)
  for (const file of ['quacky-link.js', 'quacky-link.d.ts']) {
    let copia
    try {
      copia = await readFile(new URL(file, app), 'utf8')
    } catch {
      continue // la cartella firmware pubblicata da sola non ha l'app accanto
    }
    const originale = await readFile(new URL(file, qui), 'utf8')
    assert.equal(copia.replace(/\r\n/g, '\n'), originale.replace(/\r\n/g, '\n'), `${file}: copia nell'app diversa, ricopiala da firmware/client`)
  }
})
