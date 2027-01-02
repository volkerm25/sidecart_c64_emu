/**
 * File: c64mouse.cpp
 * Description: The ST's mouse as a Commodore 1351 or a NEOS mouse (see
 * c64mouse.h).
 * License: GPL v3
 */

#include "c64mouse.h"

extern "C" {
#include "c64input.h"
#include "emuapi.h"
}

#include "Teensy64.h"

// How long a program counts as one for the NEOS mouse after a reading.
#define NEOS_FRAMES 50
// A pause this long, in raster lines, and the mouse starts over at X high.
// Revenge of Doh relies on it: it stops after X low.
#define NEOS_PAUSE 8

static uint8_t position[2];  // follows the ST's counters
// 0: control port 2 ($DC00), 1: port 1 ($DC01). Until the program has chosen
// one the buttons show in both: a title screen may wait for fire in either.
#define BOTH_PORTS (-1)
static int mousePort = BOTH_PORTS;

static uint8_t neosFrames;    // not 0: the program reads a NEOS mouse
static bool neosReading;      // the fire line is the port's only output
static bool neosLine;         // the fire line as it was
static uint8_t neosFlips;     // of the fire line in this reading
static uint32_t neosFlipped;  // the raster line of the last one
static uint32_t frameLine;    // raster lines up to this frame
static uint8_t neosSent[2];   // the position at the last reading
static uint8_t neosSteps[2];  // the steps this reading gives

static bool neosPaused(void) {
  return frameLine + cpu.vic.rasterLine - neosFlipped > NEOS_PAUSE;
}

void c64mouse_reset(void) {
  mousePort = BOTH_PORTS;
  neosFrames = 0;
  neosReading = false;
}

// A 1351's position is read once a frame, modulo 64, so a step must stay
// below 32; half the way at a time also smooths the ST's coarser rhythm.
void c64mouse_step(void) {
  for (int axis = 0; axis < 2; axis++) {
    int rest = (int8_t)(c64input_mouse[axis] - position[axis]);
    int step = rest / 2;
    if (step == 0) step = rest;
    if (step > 31) step = 31;
    if (step < -31) step = -31;
    position[axis] = (uint8_t)(position[axis] + step);
  }
  if (neosFrames > 0) neosFrames--;
  frameLine += 312;
}

uint8_t c64mouse_readPot(int axis) {
  if (!c64input_mouseOn) return 0xFF;
  if (neosFrames > 0) {
    return (axis == 0 && c64input_pad == 0) ? 0x00 : 0xFF;
  }
  uint8_t chosen = cpu.cia1.R[0x00] & 0xC0;
  if (chosen == 0x40) mousePort = 1;
  if (chosen == 0x80) mousePort = 0;
  int count = axis == 0 ? position[0] : -position[1];  // the 1351 counts up
  return (uint8_t)((count & 63) << 1);
}

void c64mouse_portWritten(int port) {
  if ((cpu.cia1.R[0x02 + port] & 0x1F) != 0x10) {
    if (port == mousePort) neosReading = false;
    return;
  }
  if (!neosReading || port != mousePort) {
    if (neosFrames == 0) {  // the first reading gives no steps
      neosSent[0] = position[0];
      neosSent[1] = position[1];
    }
    neosReading = true;
    neosLine = true;  // pulled up while it was an input
    neosFlips = 0;
    mousePort = port;
  }
  neosFrames = NEOS_FRAMES;
  bool line = (cpu.cia1.R[port] & 0x10) != 0;
  if (line == neosLine) return;
  neosLine = line;
  if (neosPaused()) neosFlips = 0;
  neosFlipped = frameLine + cpu.vic.rasterLine;
  if (neosFlips++ == 0) {
    for (int axis = 0; axis < 2; axis++) {  // left and up count up
      neosSteps[axis] = (uint8_t)(neosSent[axis] - position[axis]);
      neosSent[axis] = position[axis];
    }
  }
}

uint8_t c64mouse_lines(int port, uint8_t lines) {
  if (mousePort != BOTH_PORTS && port != mousePort) return lines;
  if (neosReading && neosFlips > 0 && !neosPaused()) {  // X high, X low, Y high, Y low
    unsigned nibble = (neosFlips - 1u) & 3u;
    uint8_t steps = neosSteps[nibble >> 1];
    return (lines & 0xF0) | ((nibble & 1u) ? (steps & 0x0F) : (steps >> 4));
  }
  uint16_t buttons = c64input_pad;
  if (buttons & MASK_JOY2_BTN) lines &= (uint8_t)~0x10;
  if ((buttons & MASK_JOY2_UP) && neosFrames == 0) lines &= (uint8_t)~0x01;
  return lines;
}
