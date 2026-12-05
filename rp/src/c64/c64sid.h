/**
 * File: c64sid.h
 * Description: The SID as YM2149 registers: the C64 core's SID writes are
 * kept, and four times per frame (every 5 ms) each voice's ADSR envelope,
 * pitch, waveform and filter become YM tone, noise, mixer and volume
 * settings. The ST writes the first set into its YM2149 at the VBL and the
 * other three from MFP Timer A, about 5 ms apart.
 * License: GPL v3
 *
 * Layout in the cartridge window (right after the video, c64video.h; mirrored
 * in target/atarist/src/userfw.s):
 *
 *   YM  4 x 12 B  four sets of YM2149 registers 0..11, one per quarter of
 *                 the frame, register n of set k at byte 12 * k + n (byte 0
 *                 is the high byte of the first word). The ST writes 0..10;
 *                 in register 7 it keeps its own I/O port direction bits
 *                 (6, 7).
 *
 * The YM2149 only plays square waves, so the waveform, the pulse width and
 * the filter become volume: triangle and sawtooth are quieter than a pulse,
 * a narrow pulse quieter than a wide one (pulse width modulation becomes a
 * changing volume), and a filtered voice is as loud as the filter lets its
 * fundamental through. Ring modulation and sync are left out. Noise uses the
 * YM's one noise generator.
 */

#ifndef C64SID_H
#define C64SID_H

#include <stdbool.h>
#include <stdint.h>

#include "c64state.h"
#include "c64video.h"

#define C64SID_YM_OFFSET C64VIDEO_END_OFFSET
#define C64SID_YM_SET_BYTES 12
#define C64SID_YM_SETS 4
#define C64SID_YM_BYTES (C64SID_YM_SET_BYTES * C64SID_YM_SETS)
#define C64SID_END_OFFSET (C64SID_YM_OFFSET + C64SID_YM_BYTES)

#ifdef __cplusplus
extern "C" {
#endif

// Reset the SID (registers, envelopes) and publish silence: on core 0
// before core 1 starts, or on core 1 when the C64 is reset.
void c64sid_init(void);

// Core 0, while core 1 is paused: publish silence (c64sid_frame publishes
// the real registers again when core 1 runs).
void c64sid_silence(void);

// Core 1, from the C64 core: a write to SID register reg (0..31).
void c64sid_write(uint8_t reg, uint8_t value);

// Core 1, from the C64 core: a read of SID register reg (0..31).
uint8_t c64sid_read(uint8_t reg);

// Core 1, after every raster line: takes the sets for the first three
// quarters of the frame.
void c64sid_line(void);

// Core 1, once per C64 frame (20 ms): take the last quarter's set and
// publish all four.
void c64sid_frame(void);

// Core 0, core 1 paused: the SID's part of a saved state (registers,
// envelopes, the noise generator games read as random numbers, the
// position in the frame) to or from io, the same bytes both ways. False if
// io failed.
bool c64sid_transferState(C64StateIo io);

#ifdef __cplusplus
}
#endif

#endif  // C64SID_H
