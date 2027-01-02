# C64-Emulator auf dem SidecarTridge Multi-device – Architektur, Risiken, Plan

Stand: 2026-11-17 · Status: Entwurf v1.3 (Phase 6 läuft: Disk-Menü und D81 fertig)

## 1. Ziel und Rahmenbedingungen

Ein C64-Emulator läuft auf dem RP2040 des SidecarTridge Multi-device (MD). Der Atari ST ist reines Terminal für Bild, Ton, Joystick und Tastatur. Basis ist der `pico64`-Kern aus MCUME (Teensy64 von Frank Bösing).

**Festgelegt (2026-11-17):**

| Thema | Entscheidung | Konsequenz |
|---|---|---|
| Zielhardware | **RP2040** (Pico W auf dem MD) | 264 KB RAM, Cortex-M0+, kein FPU → CPU- und RAM-Budget sind der Engpass |
| ST-Modelle | **Nur ST** (kein STE-Blitter, kein DMA-Sound) | Bildkopie per 68000-CPU, Ton über YM2149 |
| Ton | **SID→YM-Übersetzung** | reSID entfällt → spart viel CPU und RAM auf dem RP |
| Medien | **D64 ist Pflicht** | Virtuelles Laufwerk 8 mit D64-Images (siehe 3.4) |

Voraussetzung auf ST-Seite: Farbmonitor (Low-Res 320×200×16). Die Mindestausstattung (RAM, TOS) wird in Phase 1 festgelegt.

## 2. Ausgangslage

### 2.1 MCUME `pico64`

| Aspekt | Befund | Folge |
|---|---|---|
| Struktur | Kern (`cpu`, `vic`, `cia1/2`, `pla`, `sid`) getrennt von der Plattformschicht (`display/emuapi`, `pico_dsp`) | Plattformschicht wird komplett ersetzt |
| Takt | RP2040: `set_sys_clock_khz(250000)` | Konflikt mit dem Template-Takt (**R2**) |
| Rendering | Zeilenweise, `emu_DrawLine16()` liefert 320 px RGB565, 240 Zeilen | Hook für die Umrechnung ins ST-Format |
| Pacing | 20-ms-Timer + Busy-Wait in `emu_DrawVsync()` | Wird ersetzt |
| core1 | Von `pico_dsp` für den Display-Refresh belegt | Fällt weg → core1 frei |
| Sound | reSID (22 050 Hz) | Wird durch SID→YM ersetzt, reSID fliegt raus |
| Eingabe | USB-Scancodes → C64-Matrix, nur 1 Taste + Modifier | Wird durch eine echte 8×8-Matrix ersetzt |
| Laden | KERNAL-Trap über illegale Opcodes im gepatchten KERNAL: `$D2` → `patchLOAD()`, `$F2` → `patchSAVE()`. Nur Gerät 1, nur PRG. SAVE ist auskommentiert | Wird zum virtuellen Laufwerk 8 mit D64 ausgebaut (3.4) |
| ROMs | Kernal/Basic/Char als `const`-Arrays im Flash, Kernal mit eingebauten Trap-Opcodes | ROMs von SD laden, Trap-Patches beim Laden einspielen (**R9**) |
| Lizenz | GPL-3 (MCUME/Teensy64) | Passt: Das Template steht ebenfalls unter GPL-3 |

### 2.2 md-microfirmware-template

- Takt **225 MHz bei 1,10 V** (`RP2040_CLOCK_FREQ_KHZ`, `RP2040_VOLTAGE` in `constants.h`). Die PIO-Programme laufen mit Teiler 1 (`SAMPLE_DIV_FREQ 1.f`), ihr Timing hängt also direkt am Sys-Clock.
- ROM4-Emulation über PIO+DMA ohne CPU. ROM3 ist der Kommandokanal mit einem **16-KB-DMA-Ring** (commemul, `commRing`).
- `pico_multicore` ist eingebunden, core1 wird vom Template bisher nicht genutzt (eigener 4-KB-Stack in SCRATCH_X).
- Linker-Map: `RAM` 192 KB ab `0x20000000`, `ROM_IN_RAM` 64 KB ab `0x20030000`, SCRATCH_X/Y je 4 KB (Stacks core1/core0). Heap fest 32 KB (`PICO_HEAP_SIZE`).

## 3. Systemarchitektur

```
┌────────────────────────────── SidecarTridge MD (RP2040) ──────────────────────────────┐
│ core0: C64-Emulation (pico64)                  core1: Service                          │
│ ┌──────────────────────────────┐               ┌────────────────────────────────────┐ │
│ │ 6510 · VIC-II · CIA · PLA     │ SID-Register  │ SID→YM (50 Hz, ADSR-Modell)        │ │
│ │ SID nur als Registerfile      │ ────────────▶ │ chandler_loop() (ST-Kommandos)     │ │
│ │ pro Rasterzeile:              │               │ Frame-Publish: Dirty-Zeilen →      │ │
│ │  vic_do() → Indexzeile        │ Zeilen-Queue  │   Frontbuffer (ROM_IN_RAM)         │ │
│ │  → C2P → Backbuffer           │ ────────────▶ │ Virtuelles Laufwerk 8 (D64, SD)    │ │
│ │ KERNAL-Traps ($D2,$F2,…) ─────┼─ Requests ──▶ │ Menü / Dateiauswahl                │ │
│ └──────────────────────────────┘               └────────────────────────────────────┘ │
│ PIO+DMA: ROM4 $FA0000–$FAFFFF = ROM_IN_RAM (64 KB) · ROM3 $FB0000– = Kommandokanal     │
└───────────────────────────────▲─────────────────────────────┬─────────────────────────┘
                   Lesezugriffe  │ Bild, Palette, YM-Regs, Status│  ROM3-Reads = Kommandos
┌───────────────────────────────┴─────────────────────────────▼─────────────────────────┐
│ Atari ST (68000 @ 8 MHz, Cartridge-Firmware, TOS abgeschaltet)                         │
│  VBL: FRAME_REQ (Joystick + Tastenbitfeld) → Token abwarten → Dirty-Zeilen kopieren    │
│       → Palette setzen → 14 YM-Register schreiben                                      │
│  ACIA-IRQ: IKBD-Joystick-Events + Scancodes → Eingabezustand                           │
└────────────────────────────────────────────────────────────────────────────────────────┘
```

**SD-Zugriffe aus der Emulation:** Die Traps laufen auf core0 mitten in der CPU-Emulation. Ein LOAD darf die Emulation anhalten (auf einem echten C64 dauert das ohnehin). Es darf aber nie `chandler_loop()` blockieren. Deshalb erledigt core1 die SD-Zugriffe, während core0 im Trap wartet. Solange geladen wird, zeigt der ST den letzten Frame weiter.

### 3.1 Video-Pipeline

- **Format:** ST Low-Res 320×200, 16 Farben. Der C64-Border wird abgeschnitten.
- **RP:** Der VIC liefert Palettenindizes (`tpixel` → `uint8_t`). Per LUT werden daraus 4 interleaved Bitplanes mit 160 B/Zeile.
- **Border-Farbe:** Der Rand des ST zeigt immer Farbe 0. Der RP permutiert die Indizes pro Frame so, dass ST-Index 0 = $D020 ist. Die zugehörige Palette geht mit dem Frame an den ST.
- **Dirty-Lines:** Jede fertige Zeile wird mit dem zuletzt gesendeten Stand verglichen (Hash pro Zeile, 200 × 4 B). Übertragen werden nur geänderte Zeilen.
- **Handshake:**
  1. Der ST schickt `FRAME_REQ` mit den Eingabedaten.
  2. Der RP schreibt Dirty-Bitmap, Zeilendaten, Palette und YM-Register in `APP_FREE` und setzt das Token.
  3. Der ST kopiert. Bis zum nächsten Request bleibt der Frontbuffer unangetastet.
- **ROM4-Fenster** (`APP_FREE` ≈ 48 KB ab `$FA2300`): Frontbuffer 32 000 B + Dirty-Bitmap 25 B + Palette 32 B + YM 16 B + Status. Das passt.
- **Bandbreite (gemessen 2026-11-17, R1):** ST mit 8 MHz, 32 000 B, 50 Wiederholungen, Interrupts an:

  | Routine | ms/Bild | Zyklen/Byte | Anteil 50-Hz-Frame |
  |---|---|---|---|
  | `move.l (a0)+,(a1)+`, Cartridge → Bild | 20,6 | 5,15 | 103 % |
  | `movem.l` 40 B, Cartridge → Bild | 19,1 | 4,78 | 95,5 % |
  | `movem.l` 40 B, RAM → Bild (Referenz) | 19,1 | 4,78 | 95,5 % |

  Die Cartridge liest ohne Waitstates, so schnell wie RAM. Die Kopie war fehlerfrei, das Testbild sauber.
  **Folgen:** Ein Vollbild pro 50-Hz-Frame ist ausgeschlossen. Eine Zeile (160 B) kostet ~96 µs. Bei ~2 ms Restbudget pro Frame (VBL, Eingabe, YM, Handshake) schafft der ST bei 50 fps **bis ~180 geänderte Zeilen**, darüber 25 fps. Vollbild bei 25 fps belegt ~48 %.
- **Double Buffering auf dem ST:** Die Kopie dauert fast einen ganzen Frame. Deshalb gibt es zwei Bildschirme im ST-RAM (+32 KB), und im VBL wird über `$FF8201/03` auf den fertigen Bildschirm umgeschaltet. Das verhindert Tearing.

### 3.2 Audio: SID→YM

- core0 schreibt SID-Registerwrites ($D400–$D418) nur in ein Registerfile, reSID wird nicht kompiliert.
- core1 berechnet pro 50-Hz-Frame die YM-Register:
  - Frequenz: f = Reg × 985 248 / 2²⁴ Hz → YM-Periode = 2 000 000 / (16 · f)
  - Lautstärke aus einem vereinfachten ADSR-Modell, ausgewertet bei 50 Hz. Gate-Flanken zwischen zwei Frames werden gemerkt, damit kurze Noten nicht verloren gehen.
  - Rechteck, Dreieck und Sägezahn werden zu YM-Ton. Rauschen geht auf den YM-Noise-Kanal mit Mixer-Bit, die Rauschfrequenz wird grob gemappt.
  - Filter und Ringmodulation werden ignoriert. Pulsbreite: optional später per Lautstärke-Trick.
- Der ST schreibt die 14 Register im VBL, das sind ca. 400 Zyklen.
- Ausbaustufe (optional, später): Updates öfter als 50 Hz über MFP Timer A, dann mit mehreren Registersätzen pro Frame.

Umgesetzt (Phase 5, c6bddab):
- Das Patch-Skript leitet in `pla.cpp` die SID-Zugriffe nach `rp/src/c64/c64sid.c` um, alles auf core1.
- Hüllkurve: SID-Attack-Zeiten, Decay und Release dreimal so lang, alles linear. Ein Gate, das innerhalb eines Bildes an- und wieder ausgeht, startet trotzdem die Attack.
- Tonhöhe: YM-Periode = 2 128 585 / F. Rauschperiode = Tonperiode / 16. Lautstärke = Pegel × `$D418` auf der logarithmischen YM-Skala (Tabelle).
- Lesezugriffe: `$D41B` liefert Pseudo-Zufall (Spiele nutzen das als Zufallsquelle), `$D41C` die Hüllkurve von Stimme 3, Paddles `$FF`.
- Die YM-Register 0–11 liegen im Cartridge-Fenster hinter den Video-Stempeln. Der ST schreibt 0–10 aus einer VBL-Queue-Routine, mit gesperrten Interrupts. Er behält die Port-Richtungsbits in Register 7 und lässt die Register 14/15 (Floppy, Drucker) unberührt. F10 entfernt die Routine und schaltet den Chip stumm.
- M5 bestätigt am 2026-11-17: Testton per POKE, Musik in Hexenküche, Ruhe nach F10.
- Noch offen: Klangqualität (Pulsbreite, Filter, exponentielles Decay/Release), Update-Rate über 50 Hz, Digi-Samples über `$D418`.

### 3.3 Eingabe

Umgesetzt (Phase 3):
- Der ST übernimmt den ACIA-IRQ ($118) mit einem Handler, der als Kopie im RAM-Block läuft und ein Bit pro Scancode führt. Der IKBD bleibt im TOS-Mausmodus: Mauspakete liefern nur die Mausbewegung und die Tasten, der Joystickport kommt als Joystick 1 (`$FF`).
  - Verworfen: Joystick-Event-Mode (`$12`, `$14`). Dort kam der Joystickport wie der Mausport an.
  - Verworfen: den Mausport als C64-Port 1 nutzen. Eine ruhende Maus meldet beliebige Richtungen als gehalten. Port 1 teilt sich die Leitungen mit den Tastaturzeilen, und die Tastatur fiel aus.
- Bei jeder Änderung schickt der ST den ganzen Zustand, 16 B, als ein Kommando (`C64INPUT_CMD` $6401, `send_sync` d3–d6). Ein wiederholtes Kommando schadet nicht.
- Der RP bildet den Zustand per Tabelle auf die C64-Matrix 8×8 ab (`rp/src/c64/c64input.c`). `rp/src/c64/c64machine.cpp` ersetzt MCUMEs `c64.cpp`, dessen Tastatur nur eine Taste plus Modifier kannte. CIA1 liest jetzt die volle Matrix in beiden Scanrichtungen.
- Belegung:
  - Buchstaben nach deutscher Beschriftung, sonst nach Position.
  - Esc/Undo = RUN/STOP, Help = RESTORE (NMI), Tab/Ctrl = CTRL, Alternate = C=.
  - Cursor hoch/links sowie F2/F4/F6/F8 mit SHIFT.
  - F9 schaltet reihum: Joystick in C64-Port 2, Joystick in Port 1, Maus. F10 beendet die Anzeige.
- Maus als Commodore 1351 oder NEOS-Maus (`c64mouse.cpp`): Der ACIA-Handler zählt die Schritte aus den Mauspaketen (8 Bit je Achse) und merkt sich die Tasten. Bei einer Änderung schickt der ST beides als `C64INPUT_MOUSE_CMD` ($6402, 4 B). Zähler statt Schritte, damit ein wiederholtes Kommando nicht doppelt zählt.
  - core1 zieht die Position der 1351 einmal pro C64-Bild nach (`c64mouse_step`), je um den halben Rest und höchstens 31 Schritte, weil Programme modulo 64 lesen. `$D419`/`$D41A` liefern sie, ohne Maus `$FF`.
  - Den Mausport wählt das Programm: bei der 1351 über Bits 6-7 von `$DC00` beim Lesen von `$D419`/`$D41A`, bei der NEOS über den Port, dessen Richtungsregister es auf `$10` setzt. Bis dahin wirken die Knöpfe an beiden Ports, weil ein Titelbild auf Feuer in einem der beiden warten kann.
  - NEOS: Jeder Wechsel der Feuerleitung liefert das nächste von vier Nibbles (X hoch, X tief, Y hoch, Y tief). Nach 8 Rasterzeilen Pause beginnt die Folge von vorn; Revenge of Doh braucht das, weil es nach X aufhört. Den Knopf lesen Arkanoid und Revenge of Doh als `$D419` = `$FF`, das liefern hier beide Tasten.
  - Lemmings sucht die Maus nur im Titelmenü. Umschalten im Level wirkt erst nach der Rückkehr dorthin.
- M3 bestätigt am 2026-11-17: Tastatur, `PEEK(56320)` = 126/125/123/119/111. Noch nicht geprüft: RESTORE, F9, Mehrfachtasten im Spiel.

### 3.4 D64: virtuelles Laufwerk 8

**Grundsatz:** Eine echte 1541-Emulation (zweite 6502, 2× VIA, GCR, zyklengenauer IEC-Bus) ist auf dem RP2040 nicht machbar. Dafür fehlen CPU-Zeit und die Zyklengenauigkeit von pico64. Stattdessen gibt es ein **KERNAL-Level-Laufwerk** (vergleichbar mit den „virtual device traps“ in VICE).

**Was funktioniert:** alles, was über KERNAL-Routinen lädt, also der Großteil der One-File-Spiele und Multi-Loader, die die KERNAL-LOAD-Routine nutzen.
**Was nicht funktioniert:** Fastloader mit eigenem Drive-Code, Kopierschutz und direkte IEC-Programmierung (**R7**). Abhilfe sind gecrackte bzw. „fixed“ Versionen, die die KERNAL-Routinen verwenden.

| Stufe | Umfang | Technik |
|---|---|---|
| **D1** | `LOAD"NAME",8[,1]`, Wildcards `*`/`?`, `LOAD"$",8` (Directory als BASIC-Listing), `LOAD"*",8` | `patchLOAD()` für Gerät 8 erweitern; D64-Directory (Track 18) parsen, Sektorkette lesen |
| **D2** | `OPEN`/`GET#`/`INPUT#`/`PRINT#`/`CLOSE`, Kommandokanal 15 (Status `00, OK,00,00`), SEQ/USR-Dateien | weitere Traps auf die seriellen KERNAL-Routinen (`TALK`, `LISTEN`, `SECOND`, `TKSA`, `ACPTR`, `CIOUT`, `UNTLK`, `UNLSN`) über weitere illegale Opcodes, Kanalverwaltung im RP |
| **D3** | `SAVE`, Scratch/Rename, Schreiben ins D64 (BAM pflegen) | `patchSAVE()` reaktivieren, D64 auf SD zurückschreiben |
| auch | PRG direkt von SD, T64 (trivial) | gleiche LOAD-Logik |

**Umsetzung:**
- D64 hat 174 848 B (35 Tracks, 683 Sektoren à 256 B) und passt nicht ins RAM. Sektoren werden per `f_lseek`/`f_read` vom SD gelesen, mit einem kleinen LRU-Cache (4–8 Sektoren, 1–2 KB).
- Formate: 35 und 40 Tracks, optional mit Fehlerbytes (174 848 / 175 531 / 196 608 / 197 376 B).
- Menü: D64 auswählen → „mounten“ → optional Auto-Start `LOAD"*",8,1` + `RUN`. Disk-Wechsel bei Multi-Disk-Spielen über das Hotkey-Menü (F10), ohne Reset.
- Trap-Patches werden beim Laden des KERNAL von SD ins ROM-Abbild im RAM geschrieben. Feste Adressen, an `rom_kernal` aus MCUME validiert.

### 3.5 RAM-Budget RP2040

**Gemessen (Phase 0, unverändertes Template v1.3.0, Debug-Build):** Im 192-KB-Bereich `RAM` liegen `.data` 14,7 KB + `.bss` 70,8 KB + Heap 32 KB = **~118 KB belegt, ~74 KB frei**. Davon entfallen rund 45 KB auf WLAN/lwIP (`memp_memory_PBUF_POOL_base` 18 KB, `memp_memory_TCP_PCB_base` 10 KB, `protocolBuffers` 8 KB, `cyw43_state`, `dns_table`, `hashChunk` u. a.). Weitere Posten: `commRing` 16 KB, 2 × ~4 KB Protokollpuffer, `screen` 1 KB. `ROM_IN_RAM` (64 KB) und die Stacks (SCRATCH_X/Y) liegen außerhalb dieser 192 KB.

**Bedarf des Emulators im 192-KB-Bereich (Schätzung):**

| Posten | KB |
|---|---|
| Template ohne Netzwerk (Schätzung: 118 − ~45) | ~73 |
| C64-RAM (`cpu.RAM`) + COLORRAM | 65 |
| Backbuffer Bitplanes | 32 |
| C64-ROMs im RAM (Kernal 8, Basic 8, Char 4) – optional, wegen XIP-Speed | 20 |
| VIC-Zeilenpuffer, Sprites, Zeilenhashes, CIA/VIC-State | ~5 |
| D64-Sektorcache, Laufwerkskanäle | ~3 |
| **Summe** | **~198 von 192** |

**Folge:** Das passt nicht ohne Eingriffe. Hebel in absteigender Wirkung:
1. Netzwerk-Stack nicht linken (Voraussetzung, schon eingerechnet).
2. Heap von 32 KB verkleinern; der Emulator legt alles statisch an (−16…24 KB).
3. C64-ROMs im Flash lassen bzw. nur den Kernal ins RAM holen (−12…20 KB). Kostet Geschwindigkeit, muss gemessen werden (R5).
4. Ohne Backbuffer: Dirty-Zeilen direkt in den Frontbuffer in `ROM_IN_RAM` schreiben, sobald der ST fertig kopiert hat (−32 KB). Dann ist ein Zeilen-Ringpuffer für die Wartezeit nötig.
5. Ungenutzte Template-Module (Download, Display-OLED, devhooks im Release) prüfen.

**Gemessen (Phase 1, Kern eingebaut, Debug-Build):** Ohne WLAN (`C64_NO_WIFI`: kein WLAN-Init, lwIP-Pools minimal, cyw43-Treiber und -Firmware fallen beim Linken weg) und mit Heap 24 KB statt 32 KB (der Template-Autor hat 13,1 KB Spitze gemessen):

| Variante | belegt | frei (von 196 608 B) |
|---|---|---|
| ROMs im Flash | 171 212 B | 25 396 B |
| BASIC + KERNAL im RAM (`C64_ROMS_IN_RAM=1`) | 187 596 B | 9 012 B |

Die ROMs im RAM bringen keine Geschwindigkeit (siehe R5), sie bleiben im Flash. Ein voller 32-KB-Backbuffer passt auch dann nicht in die verbleibenden ~25 KB. Für Phase 2 heißt das: Hebel 4 (direkt in den Frontbuffer bzw. Zeilen-Ringpuffer) oder weitere Einsparungen (Hebel 5).

### 3.6 Repository-Layout (Vorschlag)

```
sidecart_c64_emu/
├── rp/src/                  # aus md-microfirmware-template
│   ├── emul.c               # Ablauf, Start core1
│   └── c64host/             # NEU, ersetzt MCUME display/emuapi
│       ├── c64host.c        # Init, Pacing, Frame-Publish
│       ├── video_c2p.c      # Indexzeile → Bitplanes, Dirty-Tracking, Border-Permutation
│       ├── sid2ym.c         # SID-Registerfile → YM-Register
│       ├── input.c          # ST-Scancodes/Joystick → C64-Matrix
│       ├── vdrive.c         # Laufwerk 8: Kanäle, Kommandos, Traps
│       ├── d64.c            # Image-Zugriff, Directory, Sektorcache
│       └── files.c          # FatFs-Anbindung, ROM-Laden
├── target/atarist/src/      # m68k: main.s, userfw.s (≤ 6 KB)
├── third_party/MCUME/       # Git-Submodule, unverändert
├── patches/                 # minimale Patches am pico64-Kern
├── host/                    # PC-Build: Kern + c64host-Logik, PPM/SDL-Ausgabe, D64-Tests
└── docs/
```

### 3.7 Spielstände (Shift+F9 / Ctrl+F9)

Umgesetzt 2026-12-05 (Commit `98c4b2e`) nach dem Vorbild des 800XL-Emulators (`../sidecart_800xl_emu`, Commit `ce4062f`, dort F7/F8). Am Gerät bestätigt: Disk-Spiel, Modul-Spiel, Laden nach Aus- und Einschalten.

**Bedienung:** Shift+F9 speichert, Ctrl+F9 lädt, F9 allein tauscht weiter den Joystickport. F7/F8 wie beim 800XL ging nicht, weil ST-F1 bis F8 die C64-Funktionstasten sind. Insert/Undo war im Gespräch, Insert ist aber die einzige £-Taste. Ein Stand pro Spiel in `/c64/states/<Startdatei>.c64s`. Der Spielname wird gesetzt beim Start mit SPACE oder beim Einlegen eines Moduls; RETURN setzt ihn nur, wenn noch keiner gesetzt ist, damit ein Diskwechsel mitten im Spiel beim selben Spiel bleibt. E (Modul auswerfen) löscht ihn. Laden legt die Diskette zurück, die beim Speichern in Laufwerk 8 lag, und verweigert einen Stand mit einem anderen Modul. Eine Zeile oben im Bild meldet das Ergebnis (`emul.c`, dieselbe Zeile wie der Dump).

**Ablauf:** Core 0 hält Core 1 zwischen zwei Rasterzeilen an (`c64host_setPaused`), schreibt oder liest die Datei und lässt Core 1 weiterlaufen. Verweigert wird, wenn Core 1 nicht anhält (ein LOAD wartet mitten in einer Zeile auf Core 0) oder der Autostart noch tippt. Dateikopf `"C64STAT1"`, Größe, Namen von Spiel, Diskette und Modul. Die Größe wird gegen den laufenden Build geprüft, das fängt Stände einer anderen Version ab. Eine nicht ganz geschriebene Datei wird gelöscht; eine beim Laden abbrechende setzt den C64 zurück.

**Was gespeichert wird** (`rp/src/c64/c64state.cpp`, Bytestrom über einen io-Callback): pico64 hat kein eigenes State-Saving, der Zustand liegt aber fast vollständig in `struct tcpu cpu`. Die Struktur wird in Abschnitten geschrieben, nicht als Ganzes:
- `cpu` bis vor `plamap_r`, dann von nach `plamap_w` bis vor `vic` (Register, Timing, GAME/EXROM, NMI-Leitung, Joystick-Tausch).
- `cpu.vic` bis vor `charsetPtrBase` (Raster, Bank, Border- und Badline-Zustand), dann ab `R` bis zum Ende (Register, Sprite-Zeile, Farb-RAM).
- `cpu.cia1`, `cpu.cia2` komplett. Die Timerzähler stecken in `R`/`W`. Die Uhrzeit (TOD) hängt an `millis()` und wird als angezeigte Zeit (`millis() - TOD`) gespeichert und beim Laden zurückgerechnet.
- Das RAM (64 KB) direkt aus `cpu.RAM`, ohne Puffer.
- Der Zyklusübertrag von `cpu_clock` in die nächste Zeile. Er war ein `static` in der Funktion; `patch_mcume.cmake` macht ihn zur globalen `cpu_clockCarry`.
- SID (`c64sid_transferState`): Register, Hüllkurven, der Rauschgenerator (Spiele lesen ihn als Zufall; die Lehre aus dem 800XL: alles, was das Programm lesen kann, gehört in den Zustand) und die Position im Bild.
- Modul (`c64cart_transferState`): Bank, Super-Games-Sperre, letzter Moduswert, EasyFlash-RAM.

**Nicht gespeichert, beim Laden neu hergestellt:** die PLA-Tabellen (`pla_setCartridgeLines` mit GAME/EXROM und `$01`), die VIC-Zeiger (`vic_adrchange`, `charsetPtr = charsetPtrBase + rc`), der Zeilentimer `lineClock` (ein Objekt, nie überschreiben), die Zeitstempel in µs (`lineStartTime`, `exactTimingStartTime`, `vic.timeStart`), die übersetzten Farben `vic.colors` (wie beim Reset: Farbindizes) und die ROM-Fenster des Moduls (`c64cart_restoreState`). Der Laufwerkszustand ist zwischen zwei Zeilen zustandslos; nur der Name der Diskette steht im Kopf.

**RAM:** Der Code liegt im Flash, alle neuen Variablen in `.bss`, `FIL` und Kopf auf dem Stack von Core 0. Nach dem Einbau endet `.data` bei `0x200031c0`, 3,6 KB unter 0x20004000.

**Test:** Es gibt keinen PC-Test wie beim 800XL (dort Rundtrip speichern, laufen lassen, laden, vergleichen). Getestet nur am Gerät. Ein Rundtrip-Vergleich auf dem Gerät wäre möglich, ist aber nicht deterministisch, solange Zeilentakt und TOD an der Echtzeit hängen.

## 4. Risiken

| # | Risiko | W'keit | Auswirkung | Gegenmaßnahme / Prüfung |
|---|---|---|---|---|
| **R1** | Bandbreite ST ← Cartridge zu gering | ~~hoch~~ **gemessen** | mittel | 4,78 Zyklen/Byte, keine Waitstates (3.1). Dirty-Lines (bis ~180 Zeilen bei 50 fps), sonst 25 fps. ST-Double-Buffering |
| **R2** | **Takt:** Das Template läuft mit 225 MHz, MCUME mit 250 MHz. Die PIO läuft mit Teiler 1, ihr Timing hängt also am Sys-Clock | ~~hoch~~ **niedrig** | hoch | 2026-11-17 vorläufig bestanden: Bei 250 MHz / 1,10 V gleicher Durchsatz wie bei 225 MHz. Dauertest mit 2 000 Durchläufen (~64 MB ROM4-Reads + 2 000 ROM3-Kommandos mit Rückleseprüfung) ohne Fehler. Offen: Langzeitlauf ≥ 30 min. Fallback: 1,15 V bzw. 225 MHz + Frameskip |
| **R3** | CPU-Budget reicht nicht für 50 Hz C64-Echtzeit | ~~mittel–hoch~~ **niedrig** | hoch | 2026-11-17 gemessen bei 250 MHz, BASIC-Bildschirm: Kern allein 70,5 fps. Mit Bildausgabe (C2P auf core0) 68,6 fps ungebremst bzw. 75 % Last im 50-Hz-Takt, schlechtestes Bild 96 % (vermutlich XIP-Konkurrenz durch core0). Spiele mit vielen Sprites noch messen. Sonst: Heißen Code ins RAM (`__not_in_flash_func`). reSID entfällt bereits. Notfalls C64 langsamer als Echtzeit oder Rendering nur jeden 2. Frame |
| **R4** | RAM: Bedarf ~198 KB bei 192 KB verfügbar (gemessen + geschätzt, 3.5) | hoch | hoch | Kern eingebaut: 25 KB frei (Netzwerk raus, Heap 24 KB, ROMs im Flash). Backbuffer (32 KB) passt nicht → Frontbuffer/Zeilen-Ringpuffer (3.5, Hebel 4) |
| **R5** | XIP-Cache-Misses (ROMs, `pla.cpp`, Opcode-Tabellen) bremsen | ~~mittel~~ **niedrig** | mittel | 2026-11-17 gemessen: BASIC + KERNAL im RAM 70,4–70,6 fps, im Flash 70,5–70,6 fps, also kein Unterschied. ROMs bleiben im Flash. Bei Spielen nachmessen |
| **R6** | Zeilenbasiertes Timing → Rastereffekte und manche Spiele falsch | sicher | mittel | Akzeptiert. Ziel: die meisten Spiele, keine Demos |
| **R7** | **D64 ohne echte 1541:** Fastloader, Drive-Code und Kopierschutz laufen nicht | sicher | mittel–hoch | KERNAL-Laufwerk D1–D3. Kompatibilitätsliste führen. „Fixed“/gecrackte Versionen empfehlen |
| **R8** | Trap-Kollisionen: Programme mit eigenem KERNAL-Ersatz/Patches oder KERNAL ausgeblendet ($01) | mittel | niedrig | Traps nur aktiv, wenn der KERNAL eingeblendet ist. Sonst normales (scheiterndes) IEC-Verhalten = „Device not present“ |
| **R9** | Commodore-ROMs nicht verteilbar | hoch | mittel | Erledigt 2026-11-18: ROMs von SD (`/c64/roms`), ins Flash kopiert; MCUMEs `roms.cpp` wird nicht mehr gelinkt (siehe Phase 6). Freie ROMs (MEGA65 OpenROMs) als Rückfall nicht umgesetzt |
| **R10** | Pacing C64 50,12 Hz vs. ST 50 Hz (PAL) / 60 Hz (NTSC) → Doppel- oder Ausfall-Frames | mittel | niedrig | Bei 50 Hz folgt der RP dem ST: Der ST meldet jeden Kopierbeginn mit einem ROM3-Lesezugriff, das nächste C64-Bild beginnt rund 13 ms danach (`emul_followStPicture`). Frei laufend wanderte alle paar Sekunden ein Versatz durchs Bild. Bei 60 Hz pacet der RP selbst |
| **R11** | SID→YM klingt zu schwach | mittel | niedrig | Früh mit typischen Tunes testen. ADSR-Modell und Update-Rate nachbessern |
| **R12** | Debugging schwer, Hatari kennt das MD nicht | hoch | mittel | Host-Build (Emulator, C2P, D64, SID→YM komplett am PC testbar). UART/picoprobe |
| **R13** | ST-Codelimit (`userfw.s` ≤ 6 KB) | niedrig | mittel | Schlanker Assembler. Bei Bedarf Code aus `APP_FREE` ins ST-RAM nachladen |
| **R15** | **core1 und Flash:** Das Template nimmt an, dass core1 nie läuft (`PICO_FLASH_ASSUME_CORE0_SAFE=1`). Ein Flash-Schreibvorgang auf core0 nimmt core1 das XIP weg, und der Sprung zum Booster setzt core1 nicht zurück | **eingetreten** | hoch | 2026-11-17: Nach `x` lief der Emulator weiter, schrieb ins RAM des Boosters und brachte ihn zum Absturz (ST bootete ins GEM). Wiederhergestellt per Neu-Flashen. Fix 7ad5cfd: `c64host_stop()` (core1 in Reset) vor dem Booster-Sprung, `save`/`erase` und Werksreset. Später: core1 per `multicore_lockout` nur pausieren, damit Einstellungen im laufenden Betrieb gespeichert werden können |
| **R14** | SD-Zugriffe während der Emulation stören Kommandoverarbeitung oder ROM-Emulation | mittel | mittel | SD nur auf core1, core0 wartet im Trap. Testen mit gleichzeitigem Frame-Polling |

## 5. Vorgehensplan

Phase 1 entscheidet über Go oder No-Go. Ab Phase 2 endet jede Phase mit einem sichtbaren Ergebnis auf dem ST.

### Phase 0 – Setup
- Git-Repo, `md-microfirmware-template` als Basis, MCUME als Submodule unter `third_party/`.
- Toolchains: Pico SDK (Version des Templates), arm-none-eabi, atarist-toolkit-docker, picoprobe.
- Template unverändert bauen und starten.
- **M0:** Eigener Build läuft auf MD + ST. ✅ 2026-11-17: Deploy per Booster-API (`make deploy`), die Demo-`userfw` startet auf dem ST.

### Phase 1 – Machbarkeit (Go/No-Go)
1. **R1:** ST kopiert 32 000 B aus `$FA2300` ins Video-RAM, Zeit messen. Mit Testbild vom RP. ✅ 2026-11-17: 19,1 ms/Bild (`movem.l`), siehe 3.1.
2. **R2:** ROM-Emulation bei 250 MHz (und ggf. 1,15 V) im Langzeittest mit Prüfsummen. ✅ vorläufig, 2026-11-17: Dauertest der Test-Firmware (`D`) bei 225 und 250 MHz ohne Fehler (1 000 bzw. 2 000 Durchläufe). Build mit `make deploy RP_CLOCK_KHZ=250000`. Offen: Langzeitlauf ≥ 30 min.
3. **R3–R5:** pico64-Kern mit Stubs in der MD-App, Frames/s bei 225 und 250 MHz, mit und ohne ROMs/Hot-Code im RAM. `.map`-Analyse für das RAM. ✅ 2026-11-17 bei 250 MHz: 70,5 fps, ROMs im RAM ohne Gewinn, 25 KB RAM frei (3.5, R3–R5). Der C64 bootet bis „READY.“ (Bildschirmspeicher über Menü `C` geprüft). 225 MHz nicht gemessen; hochgerechnet ~63 fps.
4. **R12:** Host-Build: Kern am PC, BASIC-Startbild als PPM.
- **M1:** Messbericht → Takt, Frame-Rate-Ziel, Core-Aufteilung festlegen. ✅ 2026-11-17: 250 MHz, 50 Hz (PAL-Takt), core1 = C64-Kern, core0 = Bildumwandlung, Kommandokanal, SD.

### Phase 2 – Bild
- Indexausgabe, C2P, Frame-Handshake, ST-Kopierroutine, Palette. Dann Dirty-Lines und Border-Permutation.
- **M2:** „READY.“ mit blinkendem Cursor auf dem ST. ✅ 2026-11-17, umgesetzt so:
  - Die VIC-Palette ist auf die Indizes 0–15 umgestellt, der VIC liefert also Farbnummern statt RGB565. Am Kern ist dafür nichts geändert.
  - core1 kopiert jede Zeile des Anzeigebereichs (Zeilen 20–219 der 240 VIC-Zeilen) in einen von 8 Slots und meldet sie über die Inter-Core-FIFO. Der FIFO-Interrupt auf core0 wandelt sie per Tabelle in ST-Bitplanes im Cartridge-Fenster um. Ändert sich eine Zeile, bekommt sie die laufende Bildnummer als Stempel. Das Bildende läuft durch dieselbe FIFO.
  - Die C64-Rahmenfarbe liegt auf ST-Index 0 (Tausch mit Schwarz), so dass der ST-Rand sie zeigt.
  - Der ST schreibt nichts zurück. Er zeichnet in zwei Bildschirme im Wechsel, kopiert Zeilen mit `(int16)(Stempel − Stand des Bildschirms) > 0`, schaltet im VBL um und setzt dann die Palette.
  - Layout: `rp/src/c64/c64video.h`.
  - Gemessen: Die Umwandlung kostet ~3,4 ms pro Bild. Auf core1 wäre das zu viel (54–57 fps ungebremst), deshalb läuft sie auf core0. Die Übergabe kostet core1 0,54 ms pro Bild, ungebremst 68,6 fps. Mit 50-Hz-Takt: Last 75 %, schlechtestes Bild 96 %.
  - Offen: Palette und Pixel wechseln bei einer Änderung der Rahmenfarbe nicht im selben Bild (ein Bild mit falschen Farben). Sprites im Seitenrand fehlen (pico64 rendert keine).

### Phase 3 – Eingabe
- IKBD-Handler, `FRAME_REQ` mit Eingabedaten, Scancode-Matrix, Joystick, Joystick tauschen.
- **M3:** BASIC-Programm tippen und ausführen, Joystick in einem Spiel testen. ✅ 2026-11-17: Tastatur und Joystick (über `PEEK`) bestätigt, siehe 3.3. Spieltest folgt mit Phase 4.

### Phase 4 – Dateien und D64
- ROMs von SD inkl. Trap-Patches, Menü zur Dateiauswahl.
- **D1:** LOAD von PRG und D64 (Directory, Wildcards, `"$"`), Auto-Start, Disk-Wechsel.
- Host-Tests für den D64-Parser mit einer Sammlung echter Images.
- **M4:** Spiel aus einem D64 per Menü starten und spielen (ohne Ton).

**M4 ✅ (Hexenküche läuft stabil und flüssig).** Stand:
- Umgesetzt (D1 ohne Auto-Start und Disk-Wechsel am ST):
  - `rp/src/c64/c64drive.c` und der LOAD-Trap in `rp/src/c64/c64machine.cpp`, das MCUMEs `patches.cpp` ersetzt.
  - Trap am LOAD-Vektor `$FFD5`. Bei Gerät 8 mit gemountetem D64 übergibt core1 den Auftrag an core0 und wartet. core0 liest in der Hauptschleife von SD und schreibt direkt ins C64-RAM. So greift nur core0 auf FatFs zu.
  - Abschluss über `$F5D2` („LOADING“) und `$F5A9` (CLC, X/Y = Ende), Fehler über `$F6FB + 3·(n−1)`.
  - `LOAD"$"` liefert ein Verzeichnis wie die 1541. Namen mit `*` und `?`, `0:` und `,…` werden entfernt. Geladen werden PRG, SEQ und USR.
  - SAVE und andere Geräte laufen weiter in den seriellen KERNAL-Code: DEVICE NOT PRESENT.
  - RP-Menü: `D` listet die D64 in `/c64`, `D <n>` mountet. Die Seite `C` zeigt das gemountete Image.
- Bestätigt: Hexenküche (`/c64/Hexenkueche_(HTW).d64`) lädt, startet und zeigt das Titelbild mit Animation.
- **Feuerknopf des Joysticks: gelöst** (afe7d85). Im TOS-Mausmodus kommt das Feuer des Joystickports als Maustaste im Kopf der Mauspakete. Der Handler legt diese Bits auf Scancode-Bit 0, der RP wertet sie als Feuer. Im ersten Test löste nur die Maustaste Feuer aus. Nach einem Neustart des SidecarTridge funktionierte auch der Joystick-Knopf (2026-11-17). Nebeneffekt: Ein Mausklick feuert ebenfalls.
- **Absturz von Hexenküche: gelöst.** Zwei Fehler in pico64. Der Build kompiliert korrigierte Kopien von `cpu.cpp` und `vic.cpp`, erzeugt von `rp/src/c64/patch_mcume.cmake`. Das Submodule bleibt unverändert, und fehlt eine Fundstelle, bricht der Build ab.
  1. Die undokumentierten Opcodes AHX (`$93`, `$9F`), TAS (`$9B`) und SHY (`$9C`) endeten in `while(1)`: core1 hing für immer. SHX (`$9E`) schrieb nichts, und drei der Opcodes hatten das falsche Indexregister. Jetzt verhalten sie sich wie der stabile Pfad des 6510 (2b0f38e). Danach lief das Spiel deutlich länger.
  2. VIC `$D019` Bit 7: Quittieren löschte es auch bei weiter anstehendem, freigegebenem Flag, und `$D01A` berechnete es nie neu. Das Spiel nutzt Raster- und Sprite-Kollisions-IRQs (Maske `$07`). Quittierte es eine Kollision bei anstehendem Raster-IRQ, gingen dieser und alle folgenden verloren. Das Spiel wartete endlos, und weil sein Raster-IRQ den Zeichensatz umschaltet, erschienen Buchstaben statt Spielgrafik. Jetzt gilt Bit 7 = (Flags & Maske) ≠ 0 (cbe0f0d).
  - Gefunden mit der Diagnose-Einblendung, Taste `(` auf dem Ziffernblock (63bf17e, 6037cb2). Sie zeigt drei Zeilen über dem Bild: Bildzähler und 6510-Register, Bytes am PC, teuerstes Bild und LOAD-Zähler, IRQ-Zustand. core0 zeichnet sie und zeigt sie deshalb auch, wenn core1 steht. Die Menüseite `C` taugt dafür nicht, denn der Weg dorthin (SELECT) startet den RP neu.
- **Offen: gelegentliches kurzes Aufblitzen von Grafikteilen an falscher Stelle.** Mögliche Ursachen:
  - die zeilenbasierte Emulation (R6)
  - Sprite-Multiplexing mit um eine Zeile verschobenem Raster-IRQ
  - eine Zeile, die sich ändert, während der ST sie kopiert (wird einen Durchlauf später korrigiert)
  - Zur Unterscheidung: Auf dem PC mit dem Host-Build vergleichen oder auf dem ST bei 25 fps (volle Kopie) beobachten.
- Disk-Auswahl am ST, Auto-Start und Disk-Wechsel ohne Reset: in Phase 6 erledigt (Disk-Menü). ROMs von SD: erledigt 2026-11-18 (R9).

### Phase 5 – Ton
- SID-Registerfile, SID→YM auf core1, YM-Ausgabe im ST-VBL. Feintuning des ADSR-Modells.
- **M5:** Spiel mit erkennbarer Musik. ✅ 2026-11-17, siehe 3.2.

### Phase 6 – Laufwerk ausbauen und Feinschliff
- **D2:** serielle KERNAL-Traps, Kommandokanal, SEQ-Dateien. **D3:** SAVE/Schreiben ins D64.
- Kompatibilitätsliste, Performance-Tuning, NTSC-Option, Frameskip-Einstellung über `aconfig`.
- Release: UF2 + JSON für den Booster.

**Disk-Menü ✅ (aec10c5, bestätigt 2026-11-17):**
- F10 öffnet `rp/src/c64/c64menu.c` als Text über dem C64-Bild. Er nutzt die erweiterte Text-Einblendung mit beliebig vielen Zeilen, einer invertierten Zeile und dem zweiten Zeichensatz (Groß/Klein).
- Der C64 pausiert zwischen zwei Rasterzeilen, der YM ist stumm, und der C64 sieht keine Tasten.
- Tasten:
  - Cursor wählt bzw. blättert (18 pro Seite).
  - Leertaste legt ein, ohne Reset (Diskwechsel).
  - RETURN legt ein und startet per Reset und Autostart: `L`+`⇧O"*",8,1` in den Tastaturpuffer, sobald der KERNAL auf eine Taste wartet (PC `$E5CD`–`$E5D6`), `RUN` nach erfolgreichem LOAD.
  - R setzt zurück, Q führt zum Desktop, F10/Esc schließt.
- Q läuft über einen Zähler im Cartridge-Fenster: Der ST verlässt die Anzeige, wenn er sich ändert. F10 beendet die Anzeige nicht mehr.

**D81 ✅ (7d14d1b, bestätigt 2026-11-17):**
- Das Laufwerk nimmt auch D81 (1581: 80 Spuren × 40 Sektoren, 819 200 B bzw. 822 400 B mit Fehlerbytes).
- Eine Formattabelle in `c64drive.c` hält die Unterschiede fest: Verzeichnisspur 40, erster Verzeichnissektor 40/3, Diskname bei `$04`, ID und DOS-Typ bei `$16`, Freiblöcke in 40/1 und 40/2 (6-Byte-Einträge).
- Partitionen werden nicht betreten.
- Bestätigt: Anzeige im Menü, Verzeichnis, LOAD.

**CRT-Module (Steckmodule), bestätigt 2026-11-18:** einfache Module und größere bis ~80 KB laufen; EasyFlash wird wie vorgesehen mit „CRT type 32 not supported“ abgewiesen.
- `rp/src/c64/c64cart.c`. CRT-Dateien stehen im F10-Menü neben den Disks. RETURN oder Leertaste stecken ein und setzen zurück, E zieht ab (mit Reset). Wer bei eingestecktem Modul eine Disk wählt, zieht es ebenfalls ab: RETURN startet danach die Disk, die Leertaste legt sie nur ein. Zeile 2 des Menüs zeigt das Modul.
- D zeigt die Programme der gewählten Disk (`c64drive_listPrograms`, ohne sie einzulegen). RETURN startet eines davon: Die Disk kommt ins Laufwerk, und das nächste `LOAD"*"` bekommt einmalig dieses Programm statt der ersten Datei (`c64drive_chooseProgram`). Ab dem zweiten Programm hat jedes einen eigenen Spielstand.
- Typen: 0 (8K, 16K, Ultimax), Ocean (5), Fun Play (7), Super Games (8), C64 Game System / System 3 (15), Dinamic (17), Magic Desk (19), EasyFlash (32).
- Speicher (seit 2026-11-22): Der Modulbereich beginnt am ersten 4-KB-Sektor nach dem Code (`__c64cart_data_start`) und reicht bis zum Deskriptor-Sektor bei 0x10119000; die ROMs liegen bei 0x1011A000 bis zum Ende des App-Bereichs (1152 KB).
  - Release-Build: Code ~288 KB, frei für Module ~824 KB. Debug-Build: Code ~363 KB, entsprechend weniger. `make deploy` baut deshalb Release.
  - Der ROM-Inhalt liegt in 8-KB-Plätzen. Eine Tabelle im Deskriptor ordnet jede Hälfte (64 Bänke × ROML/ROMH) einem Platz zu. Platz 0 bleibt gelöscht und dient allen leeren Hälften, leere Chips kosten also keinen Platz.
  - Der Deskriptor merkt sich die Startadresse. Ein Build anderer Größe schreibt das Modul neu.
  - Lemmings (EasyFlash, 768 KB Inhalt in 49 Bänken) passt; auf dem Host Byte für Byte gegen die CRT geprüft.
  - Lemmings war verstümmelt (gelöst 2026-12-28):
    - Texte: Schreibzugriffe auf `$DE02` landeten auch im RAM unter dem I/O-Bereich. Lemmings legt dort (`$D060`–`$E05F`) gepackte Daten ab, ein Byte wurde zerstört und der Entpacker kam aus dem Tritt.
    - Striche in der Landschaft: Sie besteht aus Sprites, deren Zeiger ein Raster-IRQ am Zeilenende umschaltet. Der VIC hält den 6510 jetzt ab Zyklus 55 (Sprite 0) bzw. 57 (Sprite 1) an, und eine Bad Line lässt ihm 20 statt 23 Takte.
    - Sonderfall Bad Line mit Sprite 0 und 3–7: Die letzten Takte der Zeile davor werden bis nach dem Lesen der Sprite-Zeiger zurückgehalten. Zwei davon gleichen aus, dass pico64 einen Interrupt zwei Takte früher annimmt als ein 6510.
    - RAM danach: rund 180 Bytes frei neben 18,5 KB Heap (712, seit `c64input.c` ganz im Flash liegt). Turbo auf dem Gerät: BASIC 73,7 fps, Goonies 71 fps.
  - Beim Einstecken hält core0 core1 im Reset (er führt den Kern aus dem Flash aus), schreibt das ROM und startet core1 neu. Als Puffer dient das C64-RAM.
  - Gleiche Datei (Name, Größe, Datum) wird nicht neu geschrieben. Der Deskriptor wird zuletzt geschrieben.
  - Der C64 liest das ROM direkt aus dem Flash (XIP). Geschwindigkeit noch messen.
- Kern-Patches (`pla.cpp`):
  - `w_ramz` wählte immer die Tabellen ohne Modul; jetzt Kartensatz je GAME/EXROM.
  - pico64s Modultabellen sind für die Port-Werte 1, 4 und 5 falsch und werden dort durch die richtigen Tabellen ersetzt.
  - I/O 1/2 melden Zugriffe an `c64cart` (Bankregister).
- EasyFlash (32), gebaut 2026-11-18, seit 2026-11-22 in `main` (v0.3.0). Stand 2026-11-22:
  - Out Run Europa: läuft. Es fragt den Joystick nur in Port 1 ab (`$DC01`), also mit F9.
  - Ghostbusters II: läuft. Drei Fehler im Kern hielten es auf, behoben in `main` (alle Spiele betroffen):
    - Blindlesezugriff indizierter Lesebefehle beim Seitenwechsel fehlte (`CMP $DC8E,X` quittiert beide CIAs).
    - VIC-Zeiger im ungültigen Bitmap-Modus (ECM+BMM) zeigte ins Leere; HardFault auf core 1.
    - Die LOAD-Falle ignorierte einen umgebogenen LOAD-Vektor `$0330`.
  - Weitere Module noch nicht getestet.
  - Nur lesend, bis 64 Bänke. Leere Chips (`$FF`) belegen keinen Platz; viele EasyFlash-CRTs sind damit auf 1 MB aufgefüllt.
  - Start im Ultimax-Modus mit Bank 0. `$DE00` wählt die Bank, `$DE02` den Modus (Boot-Jumper gesetzt).
  - Eigene 256 Byte RAM bei `$DF00` (`c64cart_io2Ram`), getrennt vom C64-RAM unter dem I/O-Bereich, das Spiele für Grafik nutzen. Im Ultimax-Modus lieferten Lesezugriffe auf I/O 1/2 bisher 0; jetzt lesen sie wie in den anderen Modi.
- Nicht unterstützt: Ultimax-Grafik (der VIC sieht das Modul-ROM nicht), EasyFlash schreiben (EAPI), Freezer.
- Host-Test des CRT-Parsers mit synthetischen Dateien aller Typen: Bänke, Spiegelung, Abschalten, Sperrbit bestanden.
- Vorsicht RAM: `.data` endete damals 72 Bytes unter 0x20004000 (2026-12-05 gemessen: 3,6 KB, siehe 3.7). Darüber rückt `.bss` wegen des 16-KB-ausgerichteten `commRing` um 16 KB nach oben, und der Link scheitert mit „region RAM overflowed“. Neue Variablen deshalb nicht initialisieren.

**ROMs von der SD-Karte, bestätigt 2026-11-18:**
- `rp/src/c64/c64roms.c`. Dateien in `/c64/roms`: `basic.bin`, `kernal.bin`, `chargen.bin`. Die VICE-Namen und die Namen mit Teilenummer werden auch erkannt.
- Eigener Flash-Bereich `C64ROMS_FLASH` (seit 2026-11-22 bei 0x1011A000 am Ende des App-Bereichs, vorher 0x10079000; 20 KB ROMs + 4 KB Deskriptor). Der Linker legt `rom_basic`, `rom_kernal` und `rom_characters` dorthin (`PROVIDE`, damit `C64_ROMS_IN_RAM` sie überschreiben kann).
- Beim Start vor core1: Vergleich mit dem Flash, Schreiben nur bei Unterschied, Puffer ist das C64-RAM. Ohne Dateien auf der Karte gilt die Kopie im Flash.
- Die Trap-Opcodes für LOAD/SAVE (`$D2`/`$F2` statt `JMP` bei `$FFD5`/`$FFD8`) setzt der Lader. Ein KERNAL ohne die beiden `JMP` wird abgewiesen.
- Ohne ROMs startet der C64 nicht. Das Setup-Menü zeigt „C64 ROMs : …“, und `[F]irmware` wird mit einem Hinweis verweigert.
- Das UF2 enthält keine Commodore-Daten mehr (geprüft: BASIC-Texte und Zeichensatz-Stücke nicht im Binary).

## 6. Offene Punkte

1. Mindestausstattung des ST (RAM, TOS-Version) – nach Phase 1.
2. Belegung der Sondertasten (F10/Help/Undo) – Vorschlag in 3.3.
3. Welche D64-Testsammlung wird für die Kompatibilitätsliste genutzt?

## 7. Agenten im Projekt

| Agent | Zuständigkeit |
|---|---|
| `mcume-expert` | pico64-Kern, Portierung, Performance, VIC/SID, KERNAL-Traps |
| `sidecartridge-md-expert` | Template, PIO/DMA, Protokoll, Shared Memory, Build/Deploy |
| `atari-st-expert` | 68000-Assembler, IKBD, YM2149, Video, Timing |
| `static-analysis-expert` | Statische Analyse und Optimierung des C/C++-Codes: Nebenläufigkeit, UB, RAM/Flash, heiße Pfade |
