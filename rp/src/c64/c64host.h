/**
 * File: c64host.h
 * Description: Runs the MCUME pico64 C64 core on core 1 of the RP2040 and
 * reports how fast it runs.
 * License: GPL v3
 */

#ifndef C64HOST_H
#define C64HOST_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Speed figures, measured on core 1 over windows of C64HOST_WINDOW_FRAMES
// emulated frames. The core is paced to the PAL C64's frame rate; "busy" is
// the time it spends emulating, the rest it waits for the next frame.
#define C64HOST_WINDOW_FRAMES 100
// A PAL C64 frame: 312 lines of 63 cycles at 985,248 Hz = 19,950 us.
#define C64HOST_FRAME_US 19950

// When core 1 starts its next frame (time_us_32), and the time it gives a
// frame: C64HOST_FRAME_US, unless core 0 follows the ST's picture with it
// (emul.c). Not used in turbo.
extern volatile uint32_t c64host_nextFrameUs;
extern volatile uint32_t c64host_frameUs;

typedef struct {
  bool running;            // core 1 has been started
  uint32_t frames;         // frames emulated since the start
  uint32_t lastWindowUs;   // duration of the last complete window
  uint32_t busyWindowUs;   // time spent emulating in the last window
  uint32_t worstFrameUs;   // longest a single frame took to emulate so far
  uint32_t videoWindowUs;  // core 1's time handing lines to the converter
                           // on core 0 in the last window
  uint32_t cpuWindowUs;    // the 6510 (without the CIAs) in the last window
  uint32_t ciaWindowUs;    // the two CIAs in the last window
  bool romsInRam;          // BASIC+KERNAL copied to RAM (C64_ROMS_IN_RAM)
  // The 6510 as core 0 sees it now (read while core 1 runs, for diagnosis):
  // registers and the three bytes of RAM at the program counter.
  uint16_t pc;
  uint8_t a, x, y, sp;
  uint8_t code[3];
  // Interrupt state: the 6510's I flag, VIC IRQ flags/mask ($D019/$D01A),
  // CIA1 interrupt flags/mask ($DC0D read/written), CIA1 timer A control,
  // the raster line and the raster IRQ line.
  bool irqDisabled;
  uint8_t vicIrq, vicMask, ciaIrq, ciaMask, ciaCra;
  uint16_t rasterLine, rasterIrqLine;
} C64HostStats;

// Bring the C64 ROMs from the SD card (c64roms), reset the C64 and start
// emulating it on core 1. Call once. False, with nothing started, when
// there are no usable ROMs (c64roms_status says why).
bool c64host_start(void);

// Hold core 1 in reset. Call before anything that writes the flash or leaves
// this app: core 1 executes the core from flash (XIP), which a flash write
// takes away, and a jump to Booster does not reset core 1, so the emulator
// would keep running and write into Booster's RAM.
void c64host_stop(void);

// Core 0: hold the C64 between two raster lines (true) or let it run on.
// Pausing waits up to 50 ms until core 1 has stopped.
void c64host_setPaused(bool paused);

// Core 0: run the C64 faster (music and games too), or not. Core 1 then
// paces frames at half the time, which it reaches only in part: it already
// needs most of a frame's time. The ST gets every second frame.
void c64host_setTurbo(bool on);
bool c64host_isTurbo(void);

// Core 0: reset the C64 at the next raster line; with autostartAfter it then
// types LOAD"*",8,1 at the BASIC prompt and RUN once that has loaded.
void c64host_requestReset(bool autostartAfter);

// Core 0: make C64DRIVE_FOLDER/name (a CRT file) the cartridge and reset the
// C64. Stops core 1 for a few seconds while the ROM goes to flash. Returns
// NULL, or why it failed; the C64 is reset without a cartridge then.
const char *c64host_insertCartridge(const char *name);

// Core 0: remove the cartridge and reset the C64.
void c64host_removeCartridge(void);

// Core 0: pause the C64, write its state (registers, VIC, CIAs, RAM,
// colour RAM; layout in c64host.cpp) to path on the SD card, let it run on.
bool c64host_writeDump(const char *path);

// A saved state's file names (in C64DRIVE_FOLDER), "" for none.
#define C64HOST_NAME_SIZE 64
typedef struct {
  char game[C64HOST_NAME_SIZE];   // the file the game was started from
  char drive[C64HOST_NAME_SIZE];  // what drive 8 held
  char cart[C64HOST_NAME_SIZE];   // the cartridge in the expansion port
} C64HostStateNames;

// Core 0, menu closed: pause the C64, write its state (c64state) with the
// names to the file path, then let it run on. NULL, or why it failed.
const char *c64host_saveState(const char *path, const C64HostStateNames *names);

// Core 0: the names in the state file path. NULL, or why it cannot be
// loaded (no such file, not a state).
const char *c64host_readStateNames(const char *path, C64HostStateNames *names);

// Core 0, menu closed: pause the C64, load the state file path into it,
// then let it run on from there. The caller mounts the disk the names say
// first and checks the cartridge. NULL, or why it failed; a file that
// breaks off while loading resets the C64.
const char *c64host_loadState(const char *path);

// What core 1 last started waiting for, recorded in the dump.
#define C64HOST_WHERE_EMULATING 0  // in the C64 core
#define C64HOST_WHERE_VIDEO 1      // handing a line or a frame to core 0
#define C64HOST_WHERE_PACING 2     // waiting for the next frame's time
#define C64HOST_WHERE_PAUSED 3     // held by core 0
#define C64HOST_WHERE_DRIVE 4      // a LOAD waiting for core 0

// Core 1: record what it waits for next (C64HOST_WHERE_*).
void c64host_setCore1Where(uint8_t where);

// Core 1, from the LOAD trap: a LOAD from drive 8 succeeded.
void c64host_loadDone(void);

// A copy of the current speed figures.
void c64host_getStats(C64HostStats *stats);

// One row (0..24) of the C64 text screen at $0400 as ASCII, 40 characters
// plus terminator. Reverse-video characters (the cursor) come out as '_'.
void c64host_getScreenRow(int row, char *out);

#ifdef __cplusplus
}
#endif

#endif  // C64HOST_H
