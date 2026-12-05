/**
 * File: c64state.h
 * Description: The C64's state (6510, RAM, VIC, CIAs, SID, cartridge banks)
 * as a stream of bytes, to save and load a game's position.
 * License: GPL v3
 *
 * pico64 has no state saving of its own. Nearly all of its state is in the
 * global struct cpu; c64state writes it in ranges, leaving out what points
 * into memory or the host's clock (the PLA maps, the VIC's pointers, its
 * line timer, the translated colours), and makes those afresh after a load.
 * The CIAs' time of day is written as the time it shows, not as the host's
 * clock. Call both with core 1 held between two raster lines
 * (c64host_setPaused). What the drive holds is not part of it.
 */

#ifndef C64STATE_H
#define C64STATE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Moves size bytes to (save) or from (load) where the stream goes. False
// when that failed; the transfer then stops.
typedef bool (*C64StateIo)(void *data, unsigned size);

// The bytes c64state_save writes in this build. Touches nothing, so core 1
// may run meanwhile.
unsigned c64state_size(void);

// Write the state through io. False if io failed.
bool c64state_save(C64StateIo io);

// Read a state written by c64state_save through io. False if io failed;
// the C64 then holds part of it.
bool c64state_load(C64StateIo io);

#ifdef __cplusplus
}
#endif

#endif  // C64STATE_H
