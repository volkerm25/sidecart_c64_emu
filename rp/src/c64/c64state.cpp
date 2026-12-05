/**
 * File: c64state.cpp
 * Description: The C64's state as a stream of bytes (see c64state.h).
 * License: GPL v3
 *
 * The stream, in this order:
 *   - struct cpu up to the PLA maps (registers, timing flags), then from
 *     after the maps up to the VIC (GAME/EXROM, NMI line, joystick swap)
 *   - the VIC up to its pointers (raster, bank, border and badline state),
 *     then from its registers to its end (registers, sprite line, colour
 *     RAM)
 *   - CIA1 and CIA2, their time of day as the milliseconds it shows
 *   - the RAM
 *   - the cycles cpu_clock carries into the next raster line
 *   - the SID (c64sid) and the cartridge's banks (c64cart)
 * The ranges follow the struct layout of this build: a state of another
 * build has another size, which c64host checks before loading.
 */

#include "c64state.h"

#include <stddef.h>
#include <stdint.h>

extern "C" {
#include "c64cart.h"
#include "c64sid.h"
}

#include "Teensy64.h"
#include "c64.h"

extern int cpu_clockCarry;  // patched cpu.cpp (patch_mcume.cmake)
extern "C" void pla_setCartridgeLines(int game, int exrom);  // patched pla.cpp

static bool range(C64StateIo io, void *from, void *to) {
  return io(from, (unsigned)((uint8_t *)to - (uint8_t *)from));
}

static bool transferCore(C64StateIo io) {
  uint8_t *cpuBase = (uint8_t *)&cpu;
  uint8_t *vicBase = (uint8_t *)&cpu.vic;
  return range(io, cpuBase, &cpu.plamap_r) &&
         range(io, (uint8_t *)&cpu.plamap_w + sizeof(cpu.plamap_w), vicBase) &&
         range(io, vicBase, &cpu.vic.charsetPtrBase) &&
         range(io, cpu.vic.R, vicBase + sizeof(cpu.vic)) &&
         io(&cpu.cia1, sizeof(cpu.cia1)) && io(&cpu.cia2, sizeof(cpu.cia2)) &&
         io(cpu.RAM, sizeof(cpu.RAM)) &&
         io(&cpu_clockCarry, sizeof(cpu_clockCarry)) &&
         c64sid_transferState(io) && c64cart_transferState(io);
}

// The CIAs keep their time of day as the host's millis() at 0:00; the
// state holds the time it shows, now - TOD, instead. The same subtraction
// turns it back.
static void flipTod(uint32_t now) {
  cpu.cia1.TOD = (int32_t)(now - (uint32_t)cpu.cia1.TOD);
  cpu.cia2.TOD = (int32_t)(now - (uint32_t)cpu.cia2.TOD);
}

static unsigned countedBytes;

static bool count(void *data, unsigned size) {
  (void)data;
  countedBytes += size;
  return true;
}

unsigned c64state_size(void) {
  countedBytes = 0;
  transferCore(count);
  return countedBytes;
}

bool c64state_save(C64StateIo io) {
  uint32_t now = (uint32_t)millis();
  flipTod(now);
  bool ok = transferCore(io);
  flipTod(now);
  return ok;
}

bool c64state_load(C64StateIo io) {
  bool ok = transferCore(io);
  flipTod((uint32_t)millis());
  // What was left out: the times the core measures from, the VIC's
  // pointers into memory, the colours it translated from its registers
  // (as c64host's reset makes them: colour indices), the cartridge's
  // windows and the PLA maps for the 6510 port and GAME/EXROM.
  uint32_t us = fbmicros();
  cpu.lineStartTime = us;
  cpu.exactTimingStartTime = us;
  cpu.vic.timeStart = us;
  vic_adrchange();
  cpu.vic.charsetPtr = cpu.vic.charsetPtrBase + cpu.vic.rc;
  for (int i = 0; i < 15; i++) {
    cpu.vic.colors[i] = cpu.vic.R[0x20 + i] & 0x0f;
  }
  c64cart_restoreState();
  pla_setCartridgeLines(cpu._game, cpu._exrom);
  return ok;
}
