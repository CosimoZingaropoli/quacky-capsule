// Genera test/vettori/sessione.json: una conversazione completa tra il client vero
// (SecureSession, WebCrypto) e il modello della Capsule, con tutte le operazioni crittografiche
// del lato Capsule registrate. La prova C++ test_interop.cpp la rivive con il codice del firmware:
// se ogni byte coincide, firmware e app fanno gli stessi calcoli.
//
//   node client/prova/genera-vettori.js
//
// Va rigenerato solo se cambia il protocollo; ogni volta le chiavi sono nuove, quindi il file cambia.
import { mkdirSync, writeFileSync } from 'node:fs'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

import { SecureSession, toBase64, toHex } from '../quacky-link.js'
import { ModelloCapsule } from './modello-capsule.js'

const decoder = new TextDecoder()
const modello = new ModelloCapsule()
const passi = []

async function ricevi(messaggio, nota) {
  const esito = await modello.ricevi(messaggio)
  passi.push({
    tipo: 'ricevi',
    nota,
    messaggio: toHex(messaggio),
    esito: esito.tipo,
    uscita: toHex(esito.uscita),
    autorizzata: modello.autorizzata,
  })
  return esito
}

async function sigilla(testo) {
  const uscita = await modello.sigilla(testo)
  passi.push({ tipo: 'sigilla', testo, uscita: toHex(uscita) })
  return uscita
}

function concedi(etichetta) {
  const { id, chiave } = modello.concedi()
  passi.push({ tipo: 'concedi', etichetta, chiave_id: id, chiave: toHex(chiave) })
  return { id, chiave }
}

function reset() {
  modello.reset()
  passi.push({ tipo: 'reset' })
}

function verifica(condizione, cosa) {
  if (!condizione) throw new Error(`conversazione non coerente: ${cosa}`)
}

// 1. Primo collegamento, senza chiave di legame.
const app = new SecureSession()
let esito = await ricevi(await app.hello(), 'saluto senza chiave')
verifica(esito.tipo === 'risposta', 'risposta al saluto')
await app.finish(esito.uscita, null)

esito = await ricevi(await app.seal('{"id":1,"cmd":"info"}'), 'comando info')
verifica(esito.tipo === 'comando' && decoder.decode(esito.uscita) === '{"id":1,"cmd":"info"}', 'comando decifrato')
let risposta = await sigilla('{"id":1,"ok":true,"autorizzata":false}')
verifica((await app.open(risposta)) === '{"id":1,"ok":true,"autorizzata":false}', "risposta letta dall'app")

// 2. Conferma con la papera: la Capsule consegna la chiave di legame dentro la sessione cifrata.
esito = await ricevi(await app.seal('{"id":2,"cmd":"autorizza","nome":"Telefono"}'), 'comando autorizza')
verifica(esito.tipo === 'comando', 'autorizza decifrato')
const legame = concedi('Telefono')
risposta = await sigilla(JSON.stringify({ id: 2, ok: true, chiave_id: legame.id, chiave: toBase64(legame.chiave) }))
verifica(JSON.parse(await app.open(risposta)).chiave_id === legame.id, 'chiave arrivata')
reset()

// 3. Nuovo collegamento con la chiave: autorizzata al primo messaggio cifrato bene.
const dopo = new SecureSession()
esito = await ricevi(await dopo.hello(legame.id), 'saluto con chiave di legame')
verifica(esito.tipo === 'risposta', 'risposta al saluto con chiave')
const dati = await dopo.finish(esito.uscita, legame.chiave)
verifica(dati.chiaveRiconosciuta, 'chiave riconosciuta')
esito = await ricevi(await dopo.seal('{"id":1,"cmd":"reti.elenco"}'), 'comando con chiave di legame')
verifica(esito.tipo === 'comando' && modello.autorizzata, 'autorizzata dalla chiave')
risposta = await sigilla('{"id":1,"ok":true,"reti":[]}')
verifica((await dopo.open(risposta)) === '{"id":1,"ok":true,"reti":[]}', 'risposta con chiave')
reset()

// 4. Chi conosce l'identificativo della chiave ma non la chiave non entra.
const estraneo = new SecureSession()
esito = await ricevi(await estraneo.hello(legame.id), "saluto di chi conosce solo l'identificativo")
await estraneo.finish(esito.uscita, new Uint8Array(32).fill(7))
esito = await ricevi(await estraneo.seal('{"id":1,"cmd":"reti.elenco"}'), 'comando con la chiave sbagliata')
verifica(esito.tipo === 'chiudi' && decoder.decode(esito.uscita).includes('chiave_non_valida'), 'chiave sbagliata rifiutata')

// 5. Un messaggio manomesso chiude la sessione.
const ultimo = new SecureSession()
esito = await ricevi(await ultimo.hello(), 'saluto prima della manomissione')
await ultimo.finish(esito.uscita, null)
const manomesso = await ultimo.seal('{"id":1,"cmd":"info"}')
manomesso[manomesso.length - 1] ^= 1
esito = await ricevi(manomesso, 'messaggio manomesso')
verifica(esito.tipo === 'chiudi' && decoder.decode(esito.uscita).includes('messaggio_non_valido'), 'manomissione scoperta')

const cartella = join(dirname(fileURLToPath(import.meta.url)), '..', '..', 'test', 'vettori')
mkdirSync(cartella, { recursive: true })
const file = join(cartella, 'sessione.json')
writeFileSync(
  file,
  JSON.stringify({ versione: 1, protocollo: 'quacky-link-v1', dispositivo: modello.info, passi, crypto: modello.crypto }, null, 1) + '\n',
)
console.log(`${passi.length} passi scritti in ${file}`)
