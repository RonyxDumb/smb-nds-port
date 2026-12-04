# Super Mario Bros. — Nintendo DS Port

Port per Nintendo DS di [SMB Vanilla](https://github.com/nukep/smb-vanilla-port). Serve una copia personale di *Super Mario Bros.* per NES; la ROM non è inclusa.

ROM supportate (SHA-1):

| Versione | SHA-1 |
|---|---|
| USA/Giappone (NTSC) | `EA343F4E445A9050D4B4FBAC2C77D0693B1D0922` |
| Europa Rev A (PAL) | `AB30029EFEC6CCFC5D65DFDA7FBC6E6489A80805` |

La ROM europea viene convertita all'avvio: le tabelle spostate tornano agli indirizzi NTSC e la musica viene riaccordata e riportata al tempo a 60 Hz. Il gioco gira come la versione NTSC a 60 Hz (velocità, fisica e musica), non come quella PAL a 50 Hz.

## Compilazione

1. Metti la ROM in `nds_data/smb.nes` e l'icona in `icon.bmp` nella cartella principale.
2. Avvia `build_docker.bat` (Windows) o `./build_docker.sh` (Linux/macOS) con Docker installato. Con devkitPro puoi usare `make -f Makefile.nds`.
3. Avvia `smb-vanilla-ds.nds` su Nintendo DS o melonDS.

La ROM viene incorporata durante la compilazione. Non distribuire la ROM o una build che la contiene senza averne i diritti.

## Cosa sfrutta del DS

- **Rendering hardware.** Il motore 2D disegna sfondi e sprite al posto del rendering software. Lo scorrimento è hardware e la CPU resta quasi tutta libera per gioco e audio.
- **Niente sfarfallio degli sprite.** Il limite NES di 8 sprite per riga non esiste sul DS.
- **Schermo superiore tutto per il gioco.** La barra di stato passa sotto e lo schermo superiore mostra 192 righe del livello. La visuale scende dolcemente quando Mario è vicino al suolo, così pavimento e buche restano visibili.
- **Schermo inferiore.** Mostra il punteggio grande, monete, mondo, tempo, vite (che il NES non mostra durante il gioco), stato (normale/super/fuoco) con l'icona di Mario nei colori attuali, record, pausa e game over. Toccare lo schermo mette in pausa o riprende.
- **Audio migliorato.** Emulazione APU a 32 kHz (prima 16 kHz) in stereo: impulso 1 leggermente a sinistra, impulso 2 a destra, triangolo e rumore al centro. Un filtro leggero ammorbidisce gli acuti sugli altoparlanti DS. La sincronizzazione con il refresh del DS evita i crepitii. Per l'audio mono originale imposta `STEREO_WIDTH` a 0 in `src/platform/nds/audio_nds.cpp`.

## Comandi

| Tasto | Azione |
|---|---|
| Croce direzionale | Movimento |
| A / X | Salto |
| B / Y | Corsa / fuoco |
| Start o tocco sullo schermo | Inizia / pausa |
| Select | Scelta giocatori |

## Rimosso

- Frontend desktop (SDL, OpenGL, meson, file `.ini`, filmati FCEUX): non servivano per il DS.
- Core SMB2J (Famicom Disk System) dalla build DS: il DS incorpora solo la ROM NES.
- Rendering software, pausa su L (Start mette già in pausa) e cambio visuale su R.
