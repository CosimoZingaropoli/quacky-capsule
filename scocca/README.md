# La scocca della Capsule

Tre pezzi da stampare in 3D per la M5Stack Capsule v1.1, senza viti né colla:

| Pezzo | File | Cosa fa |
|---|---|---|
| Scocca | `quacky-scocca.stl`, `.step` | Il manicotto celeste in cui la Capsule entra dal lato USB. Dall'alto si vede solo il LED, da una finestrella tonda |
| Papera | `quacky-papera.stl`, `.step` | Il tasto giallo. Ha un bordo più largo del foro: entra dall'interno e preme la linguetta WAKE della Capsule |
| Tappo | `quacky-tappo.stl`, `.step` | Chiude il lato USB e lascia passare solo la spina. Due ganci laterali scattano nelle finestrelle della scocca |

Ingombro con tappo e occhiello: 28,8 × 55,5 × 21,5 mm, circa 14 g in PLA.

## Stampa

| | Scocca | Papera | Tappo |
|---|---|---|---|
| Materiale | PLA opaco | PLA opaco | PETG, se c'è un colore simile alla scocca; altrimenti PLA |
| Colore | Celeste pastello (riferimento Pantone 283–291 C) | Giallo | Come la scocca |
| Riempimento | 100% | 100% | 100% |
| Orientamento | In piedi sul lato aperto, occhiello in alto. Niente supporti nella cavità, nei fori e nelle finestrelle | Capovolta sulla faccia piatta, senza supporti | Sulla faccia esterna, ganci in verticale, senza supporti |

Conviene stampare due papere e due tappi: sono piccoli e i ganci del tappo si piegano a ogni apertura. Il PLA si ammorbidisce sopra i 55 °C circa: se la Capsule resterà spesso al caldo, meglio il PETG anche per la scocca.

## Montaggio

1. Inserire la microSD nella Capsule.
2. Capovolgere la scocca, con il foro a papera verso il basso, e infilare la papera dalla bocca con il bordo rivolto verso l'alto. Farla scorrere fino in fondo: cade da sola nel foro.
3. Sempre a scocca capovolta, infilare la Capsule con la linguetta del tasto verso la papera e la USB verso la bocca.
4. Raddrizzare la scocca, appoggiare il tappo sulla bocca con l'apertura in alto, dalla parte della papera, e i ganci dentro gli incavi dei fianchi. Spingere finché i due ganci fanno clic.

Per aprire: infilare l'unghia nell'incavo, oltre la punta di un gancio, e sollevarlo appena mentre si tira il tappo da quel lato; poi lo stesso dall'altro lato.

## Da controllare sulla prima stampa

- **Attrito:** se la Capsule entra a fatica, raschiare le quattro nervature sui fianchi.
- **Ganci del tappo:** devono fare clic e restare a filo dei fianchi. Se un gancio si crepa, stampare il tappo in PETG.
- **Corsa del tasto:** la papera deve fare clic senza restare premuta; premuta al centro non si inclina.
- **LED:** la sua posizione è stimata dalle foto ufficiali (±0,5 mm); se si vede solo in parte, allargare il foro con una punta da 5 mm.
- **Spina USB-C:** l'apertura del tappo accoglie un collare fino a 12,35 × 7,8 mm; un cavo con il collare più grosso non entra fino in fondo.
- **Microfono:** confrontare una registrazione con e senza scocca; se la voce è ovattata, allargare i fori accanto alla papera.

## Licenza

I file di questa cartella sono distribuiti con licenza CERN-OHL-P v2 (vedi [LICENSE](LICENSE)). Il nome Quacky e la sagoma della papera non sono compresi nella licenza: puoi stampare e modificare la scocca per te, ma non venderla con quel nome.
