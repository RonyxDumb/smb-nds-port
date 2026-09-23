# Super Mario Bros — Nintendo DS Port

Port per Nintendo DS di [SMB Vanilla](https://github.com/nukep/smb-vanilla-port). Frontend DS di Francesco Pio Pipino. Richiede una copia personale di *Super Mario Bros.* NTSC (SHA-1 `EA343F4E445A9050D4B4FBAC2C77D0693B1D0922`); la ROM non è inclusa.

## Compilazione

1. Metti la ROM in `nds_data/smb.nes` e l'icona in `icon.bmp` nella cartella principale.
2. Su Windows, installa Docker Desktop e avvia `build_docker.bat`. Con devkitPro puoi usare `make -f Makefile.nds`.
3. Avvia `smb-vanilla-ds.nds` su Nintendo DS o melonDS.

La ROM viene incorporata durante la compilazione: il gioco non richiede NitroFS all'avvio. Non distribuire la ROM o una build che la contiene senza averne i diritti.

## Comandi

Direzioni: croce direzionale · Salto: A/X · Corsa: B/Y · Start/Select: pulsanti omonimi · Pausa: L · Visuale pixel: R.

Lo schermo inferiore mostra il titolo, i crediti e gli eventuali errori. Audio e prestazioni su hardware originale restano da verificare; questa build DS supporta SMB1 NTSC.
