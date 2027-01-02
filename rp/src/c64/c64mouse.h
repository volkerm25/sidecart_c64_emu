/**
 * File: c64mouse.h
 * Description: The ST's mouse as a C64 mouse in a joystick port, while the
 * user has chosen it (c64input_mouseOn). Programs want one of two mice, in
 * the port of their choice; what they do with the port tells which:
 *
 *   Commodore 1351  its position in the SID's paddle registers $D419/$D41A,
 *                   read with bits 6-7 of $DC00 choosing the port. Left
 *                   button fire, right button up.
 *   NEOS            the steps since the last reading as four nibbles on the
 *                   port's direction lines, the next one each time the
 *                   program flips the fire line, its only output. Left
 *                   button fire; the right one makes $D419 read $FF, and so
 *                   does the left one here, as Arkanoid knows only that.
 *
 * All of it runs on core 1.
 * License: GPL v3
 */

#ifndef C64MOUSE_H
#define C64MOUSE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The C64 was reset: forget what the program wanted.
void c64mouse_reset(void);

// Once a frame: follow the ST's counters.
void c64mouse_step(void);

// What paddle register $D419 (axis 0) or $D41A (axis 1) reads; $FF when no
// mouse is chosen.
uint8_t c64mouse_readPot(int axis);

// With the mouse chosen: the program wrote a port ($DC00 0, $DC01 1) or its
// direction register.
void c64mouse_portWritten(int port);

// With the mouse chosen: a port's lines as the program reads them, from
// lines without the mouse.
uint8_t c64mouse_lines(int port, uint8_t lines);

#ifdef __cplusplus
}
#endif

#endif  // C64MOUSE_H
