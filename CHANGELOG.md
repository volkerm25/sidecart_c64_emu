# Changelog

## v1.5.0 (2027-01-02) - testing

A list of a disk's programs, NEOS mice, and fixes for the picture
and the sound.

- The mouse works in Arkanoid and, with its button, in Arkanoid - Revenge of
  Doh. Besides a Commodore 1351 it can now be a NEOS mouse, and it is in the
  port the game reads, 1 or 2; the emulator finds out both by itself.
- Choosing a disk in the disk menu while a cartridge is inserted removes the
  cartridge and resets the C64; Return then starts the disk, Space leaves it
  in the drive.
- D in the disk menu lists the programs on a disk, to start one that is not
  the first, such as the game behind a title picture or one of several on a
  disk.
- After a reset the screen says that the C64 is starting, instead of showing
  coloured @ signs for two seconds.
- A smoothly scrolling text no longer has a flickering strip in the border's
  colour at its left, and sprites reach the right edge of the picture
  (Arkanoid's intro, FFG version).
- Sprites behind the graphics are hidden where they should be: in The Great
  Giana Sisters, items no longer show through the blocks that hold them.
- At 50 Hz the C64's frames follow the ST's picture. A scrolling screen no
  longer shows a tear across its width that wanders up every few seconds
  (the title of The Great Giana Sisters).
- Noise through the SID's filter keeps an even volume: the wind at the
  start of The Great Giana Sisters' stages was a broken crackle.
- Raster interrupts come on the right cycle, and a frame has 312 lines, not
  313. The logo in the intro of Maniac Mansion & Zak McKracken (EasyFlash)
  no longer jerks as it scrolls, and Super Mario Bros. 64 finds a PAL C64.
- Sprites take the 6510 the cycles they take on a C64, so Super Mario Bros.
  64's picture no longer jumps now and then as it scrolls.

## v1.4.1 (2026-12-28) - release

Return and Space in the disk menu change places. The first release after
v1.1.0 outside the Testing channel, with everything from v1.2.0 on.

- In the disk menu, Return now inserts a disk and starts it, and Space only
  inserts it, to change disks: the other way round than before, and as in
  the CPC emulator.

## v1.4.0 (2026-12-28) - testing

The ST's mouse, and fixes for Lemmings and Pitfall II.

- The ST's mouse works as a Commodore 1351 in port 2, for games that support
  one, such as Lemmings. F9 now goes round three choices: joystick in port
  2, joystick in port 1, mouse; a line at the top of the picture says
  which.
- Pitfall II shows its colours, figures and title text properly: an
  indexed store to a CIA's interrupt register now reads it first, as the
  6510 does, and so acknowledges a pending interrupt.
- Lemmings shows its texts and its landscape properly. A write to a
  cartridge register no longer changes the C64's RAM underneath, and the
  6510 stops for sprite 0 and for bad lines on the cycle the VIC-II takes
  the bus, so sprite pointers changed at the end of a line take effect in
  the right one. Turbo mode is a few frames per second slower for it.

## v1.3.2 (2026-12-28) - testing

Scrolling in Super Mario Bros. 64.

- Games that scroll by delaying the VIC-II's bad line (VSP), such as Super
  Mario Bros. 64, scroll properly; before, the picture jumped back every
  eight pixels.
- `$D011` and `$D012` read at the end of a raster line return the line the
  read falls in, so raster interrupts that steady themselves on it no
  longer jitter by a cycle.

## v1.3.1 (2026-12-27) - testing

A fix for horizontal scrollers.

- In 38-column mode the right border is drawn again: horizontal scrollers
  such as R-Type and Twinworld no longer show the column they are drawing
  in at the right edge.

## v1.3.0 (2026-12-27) - testing

Overscan, and VIC-II timing closer to a real C64.

- The picture shows 240 raster lines (40-279) instead of 200: the ST opens
  its bottom border, so sprites in the C64's top and bottom borders, such
  as Turbo OutRun's speedometers, are visible.
- Every raster line takes 63 cycles, sprites steal their cycles from the
  6510, and a sprite runs its 21 (or 42) lines from where its Y started
  it. Raster splits now land on the right line: Turbo OutRun's car is
  whole.
- The border lines are redrawn every frame, so nothing of the previous
  game stays on screen after a cartridge change, and the F10 menu blanks
  the lines above and below its text.

## v1.2.0 (2026-12-27) - testing

Faster emulation.

- The C64 needs about a quarter less time per frame: its core runs from
  the Pico's RAM instead of its flash, the CIAs are brought up to date
  only when the C64 reads or writes them or a timer runs out, and the
  6510 reads its opcodes from RAM directly. Normal speed stays at 50
  frames a second; the turbo gains most, with BASIC at about 79 frames
  a second and Goonies at about 74.
- The status overlay (keypad **`(`**) no longer has the row with the
  times per frame; a build with `C64_PROFILE=1` shows it.

## v1.1.0 (2026-12-27) - release

A turbo, and a tidier setup menu.

### Turbo

- **T** in the disk menu (F10) turns the turbo on or off: the C64 runs
  faster, for long loads and slow games. Music and the key repeat run
  faster too, and the ST shows every second frame. The C64 already needs
  most of its time, so it does not run twice as fast. The turbo stays on until you press **T** again or restart the app.
- The status overlay (keypad **`(`**) has a fourth row: frames a second,
  the load of the emulating core and whether the turbo is on.

### Setup menu

- The network lines are gone (the emulator never uses Wi-Fi); the Atari,
  the C64 ROMs, SELECT and the SD card stay.
- **C** shows the load as a share of the time that passed, which is right
  with the turbo too.
- Settings are saved even when little memory is free; before, saving could
  fail without a message.

## v1.0.0 (2026-12-16) - release

- **Version 1.0.0.** The emulator is the same as in v0.6.0. The README
  describes the installation from the store without the Testing channel.

## v0.6.0 (2026-12-05) - release

Save and load a game's position.

### Saved states

- **Shift+F9** saves the running game's state, **Ctrl+F9** loads it: one
  state per game in `/c64/states` on the SD card, named after the disk or
  cartridge the game was started from with the disk menu. Loading puts
  back the disk that was in drive 8 and refuses a state saved with
  another cartridge. **F9** alone still moves the joystick between the
  ports.

## v0.5.0 (2026-12-01) - release

Better sound, two game fixes, and the app sets up its folders itself.

### Sound

- The SID reaches the YM2149 every 5 ms instead of once per frame:
  arpeggios, fast pitch changes and music players that run several times
  per frame now come through. The ST plays the extra updates from its
  MFP Timer A, which it hands back to TOS when you leave the C64.
- The waveform, the pulse width and the filter now set a voice's volume
  (the YM2149 only plays square waves): triangle and sawtooth are quieter
  than a pulse, narrow pulses quieter than wide ones, and filter sweeps
  are heard as the voice getting louder and softer. Filtered noise sounds
  darker.

### Fixes

- Turbo OutRun no longer crashes at its title screen: the C64's user port
  lines read high when nothing is connected, as on a real C64.
- Sample players driven by CIA2's NMI (Turbo OutRun's) no longer get a
  second interrupt right after the first.
- The setup menu no longer shows some lines twice (the network and
  SELECT lines) after SELECT reset the ST: the menu took one row too many
  and scrolled. The menu keys are unchanged.
- **F** in the setup menu no longer answers "Reset the Atari ST first"
  when the cartridge restarted without the ST: it resets the ST itself and
  starts the C64 after the ST's boot.

### SD card and store

- The app creates `/c64` and `/c64/roms` on the SD card at its first
  start, and no longer an empty `/test` folder.
- The app is in the Testing channel of the SidecarTridge Microfirmware
  Store; the README explains how to install it from there.

## v0.4.0 (2026-11-22) - release

Larger cartridges, a raster interrupt fix, and the ST copes with SELECT.

### Before you update

- **Keep the C64 ROMs on the SD card for the first start.** The ROMs and
  cartridges moved to other places in the flash, so the app copies the
  ROMs from `/c64/roms` again, and writes a cartridge again when it is
  inserted.

### Cartridges

- Cartridges may hold up to about 800 KB of contents (512 KB before):
  the cartridge gets the flash the code leaves. Empty banks take no
  room. A cartridge that does not fit is refused with the room there is.
- Lemmings (EasyFlash) now fits and starts, but some of its graphics
  and texts are still wrong.

### Fixes

- The raster interrupt comes at once when a program sets its line to
  the one already running, as on a real VIC; games with many splits per
  frame no longer lose some of them.
- Starting the C64 no longer leaves the ST clicking: TOS kept repeating
  the key that started the viewer.
- A short press on SELECT no longer crashes the ST with bombs. The viewer
  runs from RAM, notices that the RP has restarted, and resets the ST
  into the setup menu. It needs about 35 KB of the ST's RAM (33 KB
  before).

## v0.3.0 (2026-11-22) - release

EasyFlash cartridges, and four fixes to the C64 core that let games run
that hung or showed garbage.

### Cartridges

- **EasyFlash** cartridges up to 512 KB, read only: they start in Ultimax
  mode with bank 0, $DE00 selects the bank, $DE02 the mode, and their
  256 bytes of RAM at $DF00 are their own, apart from the C64's RAM
  under the I/O area. CRTs padded to 1 MB with empty banks load as long
  as their contents fit in 512 KB. Games that save to the cartridge
  cannot keep what they save.

### Fixes to the C64 core

- Indexed reads that cross a page make the 6510's dummy read first, so
  `CMP $DC8E,X` acknowledges both CIAs (Ghostbusters II no longer hangs
  at its start).
- In the invalid bitmap modes (ECM and BMM, used to blank the screen)
  the VIC no longer reads through a broken pointer, which crashed the
  emulator as soon as a sprite showed in such a line (Ghostbusters II
  hung on a black screen).
- A sprite at the right border no longer overwrites the characters of
  the text row it is drawn on (a band of garbage characters across the
  sky in Pole Position II's bends).
- LOAD goes through its vector when a program has pointed it at its own
  loader, as cartridges and fast loaders do, even with a disk image in
  drive 8.

### Diagnosis

- The state dump (keypad `)`) says whether the emulator itself still
  runs, what it last waited for, and where it crashed if it did; it also
  holds the cartridge's state and RAM. `tools/dev/c64dump.py` shows it.

## v0.2.0 (2026-11-18) - release

The firmware no longer contains Commodore's ROMs: they come from the SD
card.

### Before you update

- **The C64 ROMs come from the SD card.** Commodore's ROMs are no longer
  part of the firmware. Copy `basic.bin` (8 KB), `kernal.bin` (8 KB) and
  `chargen.bin` (4 KB) to `/c64/roms` (VICE's file names work too) and
  restart. At the first start they are copied to flash; after that the
  C64 runs without them on the card. Without ROMs the setup menu says
  what is missing and the C64 does not start. Tested with KERNAL
  revision 3 (901227-03).

## v0.1.0 (2026-11-18) - release

The first release of the C64 emulator. The RP2040 runs a Commodore 64
(PAL), built on the C64 core of MCUME (pico64); the Atari ST shows its
picture, plays its sound on the YM2149 and supplies keyboard and
joystick. Images and cartridges come from the `/c64` folder on the SD
card.

### C64 on the ST

- **Picture and sound.** The C64's display area goes to the ST screen,
  the border colour to the ST's border. The SID's registers are turned
  into YM2149 registers.
- **Keyboard.** Keys map by position, letters by the labels of a German
  ST keyboard. Esc and Undo are RUN/STOP, Help is RESTORE, Alt is C=,
  Tab and Ctrl are CTRL, Insert is the pound sign.
- **Joystick.** The ST's joystick port is the C64's port 2; F9 moves it
  to port 1 and back. The mouse port is not used.

### Disks and cartridges

- **Drive 8** loads from D64 (35 and 40 tracks) and D81 images, with or
  without error bytes, through the KERNAL's LOAD; there is no 1541
  emulation, so fast loaders and SAVE do not work.
- **CRT cartridges** up to 512 KB: normal (8 KB, 16 KB, Ultimax), Ocean,
  Fun Play, Super Games, C64 Game System / System 3, Dinamic and Magic
  Desk. The ROM is written to flash when a cartridge is inserted, which
  takes a few seconds; the same file is not written again. EasyFlash
  is not supported yet.
- **F10 menu** over the C64 picture: the disk images and cartridges,
  sorted by name. RETURN inserts a disk, SPACE inserts it and runs it
  (reset, `LOAD"*",8,1`, `RUN`); a cartridge goes in with a reset either
  way. E removes the cartridge, R resets, Q returns to the desktop.

### Diagnosis

- Keypad `(` shows an overlay with the C64's state; keypad `)` writes it
  to `/c64/c64dump.bin` (registers, VIC, CIAs, RAM, colour RAM), which
  `tools/dev/c64dump.py` decodes.

### Fixes to the C64 core

- The undocumented store opcodes ($93, $9B, $9C, $9E, $9F) no longer
  hang the core, and use the right index registers.
- Read-modify-write instructions write the unchanged value first, so
  `INC $D019` acknowledges VIC interrupts.
- The VIC's IRQ bit follows its flags and mask.
- An empty serial bus reads high: LOAD from a device that is not there
  reports DEVICE NOT PRESENT instead of hanging.
- The memory maps follow the cartridge lines, and are right for every
  value of the 6510 port.

## v1.3.0 (2026-09-29) - release

A reliability release. The command path between the ST and the RP now
answers at once and survives bad input, the ST says who it is at every
boot, a release build is a release build, the memory has limits that
hold, downloads can use HTTPS, and the checks this release was verified
with ship in `tools/dev/`. Measured on an ST (TOS 1.04) and a Mega STE
(TOS 2.06).

### Before you update an app built from v1.2.x

- **Release builds print nothing.** Up to v1.2.1 `DEBUG_MODE=0` still
  compiled `_DEBUG=1`, so every release UF2 was a debug build. Build
  with `debug` to get the serial console.
- **The debug console runs at 921,600 baud** (it was 115,200). Set your
  serial terminal to match.
- **Both build types are CMake `Release` (-O3)** (they were
  `MinSizeRel`); `debug` only adds `DEBUG_MODE=1`. `RP_CMAKE_BUILD_TYPE`
  builds another CMake type, with a warning. The build type must be
  `release` or `debug`, in any case; anything else stops the build.
- **`CMD_SET_SHARED_VAR` is `$FF00`** (it was 1, the terminal's
  keystroke command). The RP answers it, and the new `CMD_ST_HELLO`
  (`$FF01`), itself, before any callback.
- **SELECT's blocking helpers are gone**: `select_coreWaitPush()`,
  `select_coreWaitPushDisable()`, `select_waitPush()` and
  `select_checkPushReset()`; the first ran a watcher on core 1. Call
  `select_poll()` wherever you call `chandler_loop()`, and register the
  actions with `select_setResetCallback()` /
  `select_setLongResetCallback()`.
- **Core 0's stack is 4 KB**, all of `SCRATCH_Y` (it was 2 KB), with a
  guard at its bottom: an overflow is a HardFault instead of silent
  damage. Keep large buffers off the stack.
- **`malloc` returns NULL** instead of panicking, and the heap stops at
  the end of RAM instead of running into the cartridge window. Check
  every allocation.
- **User firmware on a Mega STE** turns the cache off around each send
  (`megaste_cache_off` / `megaste_cache_back`): with the cache on,
  commands never reach the RP. Never step the machine down to 8 MHz.
- **Every m68k module ends with a NOP tail** after
  `include "inc/sidecart_functions.s"`: `even`, eight `nop`s and a
  `<module>_end:` label.
- **Settings**: never remove an entry from an app's defaults table; add
  new ones at the end. The loader reads as many stored entries as there
  are defaults.
- **Downloads**: an `https://` URL in the default build fails with
  `DOWNLOAD_HTTPSNOTBUILT_ERROR` instead of being fetched over plain
  HTTP. Build with `APP_DOWNLOAD_HTTPS=1` to fetch it.

### Command path (ST to RP)

- **Answers at once.** The main loop drains the ROM3 ring on every pass
  and never waits; it used to wait up to 100 ms for Wi-Fi work first.
  Measured on an ST: 25.6 ms to 2.1 ms per command with a 4-byte
  payload, 324 ms to 2.5-3 ms with 1 KB. The parser's silence window is
  50 ms and restarts on every sample, so a frame that spans two drains
  is no longer thrown away.
- **An oversize frame is dropped.** A payload size past the 2 KB buffer
  used to overwrite whatever followed it (on hardware, the Wi-Fi
  driver's state, and the RP hard-faulted). The ST gets no answer, and
  the next command is answered.
- **The ST says hello at every boot.** `main.s` sends `CMD_ST_HELLO`
  until it is answered, then publishes the machine (`_MCH` cookie,
  shared variable 0) and the TOS version (variable 1).
  `chandler_stPresent()` and `chandler_consumeStBoot()` tell the app;
  `[F]irmware` waits for the hello, and an ST reset clears what was
  typed before it.
- **The senders return `d0 = 0` with Z set** on success (since the seed
  check they returned with Z clear). What each send keeps is measured
  and documented: `send_sync` keeps d1-d6, `send_write_sync` d1-d5 and
  a4.
- **The ROM3 ring is 16 KB** (8,192 samples), sized from the largest
  send with its retries. A reader that falls a whole ring behind is
  counted (`commemul_getOverruns()`) and resynchronises; the capture is
  re-armed before its transfer count runs out, so it no longer stops
  after 2^32 samples.
- **Counters.** chandler counts commands answered, dropped, repeated and
  with a bad checksum, and times them. `tools/dev/swd.py counters` reads
  them from a running RP, on a release build too.
- The exit command is held until the ST's menu loop has seen it, and
  commands are answered meanwhile.
- The cartridge image is copied into the window exactly: the last word of
  an odd-length image was dropped, and the rest of the window held an
  earlier app's code. The window is cleared first.
- Every interrupt is masked and cleared before jumping to Booster, so an
  interrupt at the jump can no longer lock the core up.

### m68k framework

- `inc/sidecart_layout.s` holds the window's layout and the command
  channel's constants, shared by `main.s` and `userfw.s`. User firmware
  includes it with the macros and the senders, so it can name the window
  and send commands. Its code must be PC-relative.
- Mega STE: `main.s` turns only the cache off from the start of the
  cartridge until it hands over, and gives back the user's setting. On a
  Mega STE with TOS 2.06 the setup menu and the user firmware at 8 MHz,
  and the command tests at 16 MHz with and without the cache, all pass.
- From md-drives-emulator: a 68030's instruction cache is cleared after
  the senders copy their wait loop (when `COMMAND_SYNC_USE_DSKBUF` is not
  0), and `inc/tos.s` gains `Mfpint` and `Flopver`.
- `programming.md` covers user firmware, what the ST and the RP may
  assume about each other, and the rules for resident trap hooks.

### Setup menu and SELECT

- The menu fits in 40 by 24 and no longer scrolls on every refresh. It
  shows the machine and TOS the ST reported, redrawn when the ST
  publishes them.
- SELECT is watched on core 0 by `select_poll()`, which never blocks; a
  GPIO edge interrupt catches a press made while nothing polls. A short
  press restarts the RP. A press held 10 s is a factory reset: the global
  settings are erased, and Booster clears every app's settings.
- After `[F]irmware` the sentinel keeps the start command, so every ST
  boot runs the user firmware again, as an app's emulation mode would. A
  short SELECT press brings the setup menu back.

### Memory

- The heap stops at the end of RAM, before the cartridge window. With
  `PICO_MALLOC_PANIC=0` a failed allocation returns NULL.
- `PICO_HEAP_SIZE` (32 KB) is the heap the link guarantees: a build
  whose static data leaves less fails to link. Measured peak: 13.1 KB.
- The large buffers are off the stack. The deepest measured use of core
  0's stack went from 7,360 bytes (past its 2 KB and through core 1's
  stack) to 1,696.

### Downloads

- `APP_DOWNLOAD_HTTPS=1` builds HTTP and HTTPS, chosen per URL, with
  mbedTLS and larger lwIP buffers (about 31 KB of static RAM, and an 8 KB
  stack for core 0). The default builds HTTP only, as before. The
  server's certificate is not verified: there is no CA bundle and no
  wall clock.
- `download_poll()` never waits: the body is written 4 KB per call, so
  the ST's commands keep flowing during a download (10 ms each, 17 ms
  over HTTPS, none lost).
- Only a 2xx response reaches the file. Any failure deletes the
  temporary file and says why (`download_getError()`,
  `download_getHttpStatus()`). Redirects are followed, up to 5, and a
  failed hop is retried twice. New error codes are appended, so the
  existing values keep their numbers.
- A URL longer than `DOWNLOAD_URL_SIZE` is refused, never cut. Explicit
  ports work, and a query string no longer ends up in the saved name.

### SD card, settings and network

- SD: the card and SPI lookups are bounded by their own tables, and
  `fatfs-sdk` is pinned to v3.6.2, which releases its locks when a read
  fails. A pulled card now fails at once instead of hanging.
- `FF_FS_TINY` is 1 for both build types.
- The Wi-Fi password is masked in every log.
- Settings: the flash size, offset and number of defaults are checked at
  run time; the `assert()`s they replace were compiled out of every
  build.
- A static IP is validated before use; a bad one leaves DHCP running and
  says why. Wi-Fi power saving stays off after every reconnect. The
  unused scan path is gone. The global defaults match Booster v2.4.1.

### Build and CI

- The build scripts stop at the first failure and leave nothing in
  `dist/`. `RELEASE_DATE` makes two builds of one commit byte-identical.
- Every build carries a build ID (`<sha7>`, `-dirty.<diff7>`, `+https`,
  `+debug`) in flash, and `rp.elf` keeps its symbols.
- mbedTLS is compiled `-Os` whatever the build type: at -O3 every TLS
  handshake failed (`library/gcm.c`).
- CI builds release and debug, HTTP and HTTPS, on every pull request,
  with ARM GNU Toolchain 14.2 and atarist-toolkit-docker v1.2.1. It used
  to be green while every m68k build failed.

### Developer tools (`tools/dev/`)

With a Raspberry Pi Debug Probe attached:

- `console.py` captures the debug console. `flash.sh` builds
  incrementally, flashes and verifies. `swd.py` reads a running RP: the
  ST's screen, the terminal, the shared variables, the heap, the
  counters, the commands in the capture ring, the last crash. On debug
  builds it also types keys and drives the firmware through a mailbox.
- Harnesses with PASS/FAIL and a JSON report: `tools_harness.py` (the
  tools), `st_harness.py` (the command path from the ST's side, with
  `--mste` for a Mega STE's speed and cache), `select_harness.py`,
  `download_harness.py` and `power_cycles.py`.
- `measure_builds.sh` and `stackdepth.py` report flash, RAM, heap and
  worst-case stack depth.

---

## v1.2.1 (2026-05-20) - release

### Sync ack: no false positives on missing hardware

The m68k `send_sync` / `send_sync_write` waiters previously ack'd a
command as soon as `RANDOM_TOKEN == d2` (the token the m68k sent).
That condition also holds when the cartridge is unplugged or the
microfirmware is not running, because the bus returns the same
open-bus / uninitialised value at both `RANDOM_TOKEN_ADDR` and
`RANDOM_TOKEN_SEED_ADDR` — apps would proceed as if the device had
replied.

The waiter now additionally requires `RANDOM_TOKEN_SEED_ADDR` to have
moved away from the value the m68k loaded at request time. The RP
side already writes a strictly-incrementing `incrementalCmdCount` to
the seed slot on every response, so a real reply always advances the
seed; absent hardware leaves it equal to `d2` and the loop runs to
timeout instead.

RP-side `chandler.c` gains a comment documenting the
SEED-must-advance invariant that the m68k waiter depends on.

Thanks to @neilrackett (PR #5) for the fix.

---

## v1.2.0 (2026-04-28) - release

### Shared 64 KB region rearranged

Single source-of-truth layout for the region mirrored at m68k
`$FA0000` / RP `0x20030000`. Cartridge code lives in the first 8 KB,
metadata block sits just above it, and the framebuffer moves to the
top so app data fills one contiguous 48 KB arena.

| m68k addr | Region                                       |
| --------- | -------------------------------------------- |
| `$FA0000` | CARTRIDGE (max 8 KB, build.sh-enforced)      |
| `$FA2000` | sentinel + random token + 60 shared vars     |
| `$FA2100` | TRANSTABLE (512 B high-res mask table)       |
| `$FA2300` | APP_FREE (~48 KB)                            |
| `$FAE0C0` | FRAMEBUFFER (8000 B)                         |

Reference offsets via the constants in `rp/src/include/chandler.h`
and `target/atarist/src/main.s`. Apps that hard-coded the old
addresses (`$FA8000` framebuffer, `$FAF000` random token) must
migrate.

### User firmware module

New per-module split via `target/atarist/src/userfw.ld`:
2 KB for `main.s` + 6 KB for the new `userfw.s` (entry at
`USERFW = $FA0800`). Pattern mirrors md-drives-emulator's
`gemdrive.ld`.

Launch path: RP terminal menu `[F]irmware` → `CMD_START = 4` on the
cartridge sentinel → `rom_function: jmp USERFW`. Default `userfw.s`
is a Cconws demo that clears the screen and prints
`Example firmware load...`.

---

## v1.1.0 (2026-04-27) - release

Architectural port of the framework improvements introduced in
md-drives-emulator. Apps derived from previous versions of this template
will need to migrate (see "Breaking changes" below).

### Memory layout
- RAM grown from 128 KB to 192 KB.
- ROM_IN_RAM reduced from 128 KB @ `0x20020000` to 64 KB @ `0x20030000`.
- Result: 64 KB of additional general-purpose RAM available to apps.

### ROM4 read engine (cartridge data path)
- Single-bank 64 KB ROM (ROM_BANKS 2 → 1). ROM3 is no longer a data
  bank; it is now used exclusively as the command channel.
- PIO program rewritten: waits directly on `ROM4_GPIO`, captures 16
  bits of address, two-channel chained DMA serves reads with no CPU
  or IRQ involvement.
- `ROMEMUL_BUS_BITS` 17 → 16; `FLASH_ROM3_LOAD_OFFSET` removed.

### ROM3 command channel — new (`commemul`)
- Dedicated PIO state machine on `ROM3_GPIO` captures every ROM3
  access into a 32 KB ring buffer via DMA in ring mode (no IRQ).
- `commemul_poll(callback)` drains the ring lock-free using
  `dma_hw->ch[ch].transfer_count` to derive the producer index.

### Command dispatcher — new (`chandler`)
- Polled command parser/dispatcher. `chandler_loop()` calls
  `commemul_poll`, parses via `tprotocol_parse`, and dispatches each
  command to a registered callback list.
- Apps register handlers with `chandler_addCB(callback)`.
- Replaces the previous `DMA_IRQ_1`-driven snoop in `term.c`.

### Terminal
- Removed `term_dma_irq_handler_lookup`. Terminal commands are now
  delivered through `term_command_cb`, which is registered with
  `chandler_addCB` during emulation startup.

### Orchestration (emul.c)
- Boot now calls
  `init_romemul(false); commemul_init(); chandler_init();
  chandler_addCB(term_command_cb);`.
- Main loop drains commands via `chandler_loop()` before `term_loop()`.
- WiFi polling callback drains both, so commands sent during the
  multi-second WiFi connect window are not dropped.

### m68k framework fixes
- `inc/tos.s`: fix `endmv` → `endm` typo in the `pchar2` macro.
- `inc/sidecart_functions.s`: rename transient `d0` → `d4` in the
  `_write_to_sidecart_*` loops. `d0` is the sync command reply
  register; reusing it mid-write clobbered the reply slot for any
  app that issued payload writes.
- New `COMMAND_WRITE_TIMEOUT` (defaults to `COMMAND_TIMEOUT`) used by
  `_start_sync_write_code_in_stack`, so apps can extend the write
  timeout for large payloads without affecting read-command timing.

### Breaking changes for downstream apps
- `init_romemul(IRQInterceptionCallback, IRQInterceptionCallback,
  bool)` → `init_romemul(bool)`.
- Removed: `dma_setResponseCB`, `romemul_getLookupDataRomDmaChannel`,
  `dma_irqHandlerLookup`, `dma_irqHandlerAddress`, the
  `IRQInterceptionCallback` typedef.
- `tprotocol`: `TransmissionProtocol.payload` is now `uint16_t[/2]`
  (was `unsigned char[]`). Static parser state is now extern; the
  template provides `tprotocol.c` defining the externs.
- `term.h`: `ADDRESS_HIGH_BIT` and the `ROM3_GPIO` define removed.

### Build
- Added `chandler.c`, `commemul.c` to `rp/src/CMakeLists.txt` sources.
- Added `pico_generate_pio_header` for `commemul.pio`.

---

## v0.0.3 (2025-07-01) - release
- First version

---
