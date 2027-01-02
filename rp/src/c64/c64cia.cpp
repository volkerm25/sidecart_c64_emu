/**
 * File: c64cia.cpp
 * Description: Clocks the C64's two CIAs only when it matters. MCUME's core
 * calls cia1_clock and cia2_clock after every 6510 instruction, about
 * 12,000 calls a frame. The link sends those calls here (--wrap in
 * CMakeLists.txt): the cycles are summed, and a CIA is clocked once they
 * reach the next cycle on which one of its timers can run out, so its
 * interrupt flag is set after the same instruction as before. Before a
 * register of a CIA is read or written, it is clocked up to date first; a
 * write or a reset can start or change a timer, so the next such cycle is
 * worked out again after it.
 * License: GPL v3
 */

#include "c64cia.h"

#include <stdint.h>

#include "hardware/structs/systick.h"
#include "pico/platform.h"

#include "Teensy64.h"

extern "C" {
#include "c64input.h"
#include "c64mouse.h"
}

#if defined(C64_EVENT_TRACE)
extern "C" void c64trace_event(uint8_t kind, uint16_t address, uint8_t value);
#endif
extern "C" void __real__Z10cia1_clocki(int clk);
extern "C" void __real__Z10cia2_clocki(int clk);
extern "C" uint8_t __real__Z9cia1_readm(uint32_t address);
extern "C" uint8_t __real__Z9cia2_readm(uint32_t address);
extern "C" void __real__Z10cia1_writemh(uint32_t address, uint8_t value);
extern "C" void __real__Z10cia2_writemh(uint32_t address, uint8_t value);
extern "C" void __real__Z9resetCia1v(void);
extern "C" void __real__Z9resetCia2v(void);

uint32_t c64cia_cycles = 0;

// Per CIA: the cycles not yet clocked, and how many it may collect before
// a timer can run out.
typedef struct {
  int32_t pending;
  int32_t due;
} Lazy;

static Lazy lazy1 = {0, 1};
static Lazy lazy2 = {0, 1};

// No timer runs: clock it now and then, so a long wait stays small.
#define C64CIA_IDLE_DUE 20000

// The cycles until a timer of this CIA can run out, from its registers as
// cia1_clock and cia2_clock read them: timer A counts the clock when CRA
// bits 0 and 5 are 1 and 0; timer B counts when CRB bit 0 is set, the
// underflows of A when CRB bits 5-6 are 10 (then A's time bounds it), the
// clock otherwise. A timer at t runs out on the cycle that takes it past 0,
// after t + 1 cycles.
static int32_t __not_in_flash_func(dueOf)(const volatile uint8_t *r) {
  int32_t due = C64CIA_IDLE_DUE;
  uint8_t cra = r[0x0E];
  uint8_t crb = r[0x0F];
  if ((cra & 0x21) == 0x01) {
    int32_t a = (int32_t)(r[0x04] | (r[0x05] << 8)) + 1;
    if (a < due) due = a;
  }
  if ((crb & 0x01) && (crb & 0x60) != 0x40) {
    int32_t b = (int32_t)(r[0x06] | (r[0x07] << 8)) + 1;
    if (b < due) due = b;
  }
  // Timer B counting timer A's underflows: the core counts B down on every
  // call while A's underflow flag stands (until the interrupt register is
  // read), not once per underflow. Clocked after every instruction then,
  // as before, so programs see the timing they did.
  if ((crb & 0x61) == 0x41 && (r[0x0D] & 0x01)) due = 1;
  return due;
}

static void __not_in_flash_func(flush1)(void) {
  if (lazy1.pending > 0) {
    uint32_t start = systick_hw->cvr;
    __real__Z10cia1_clocki((int)lazy1.pending);
    c64cia_cycles += (start - systick_hw->cvr) & 0xFFFFFFu;
    lazy1.pending = 0;
  }
  lazy1.due = dueOf(cpu.cia1.R);
}

static void __not_in_flash_func(flush2)(void) {
  if (lazy2.pending > 0) {
    uint32_t start = systick_hw->cvr;
    __real__Z10cia2_clocki((int)lazy2.pending);
    c64cia_cycles += (start - systick_hw->cvr) & 0xFFFFFFu;
    lazy2.pending = 0;
  }
  lazy2.due = dueOf(cpu.cia2.R);
}

extern "C" void __not_in_flash_func(__wrap__Z10cia1_clocki)(int clk) {
  lazy1.pending += clk;
  if (lazy1.pending >= lazy1.due) flush1();
}

extern "C" void __not_in_flash_func(__wrap__Z10cia2_clocki)(int clk) {
  lazy2.pending += clk;
  if (lazy2.pending >= lazy2.due) flush2();
}

extern "C" uint8_t __not_in_flash_func(__wrap__Z9cia1_readm)(uint32_t address) {
  flush1();
  return __real__Z9cia1_readm(address);
}

extern "C" uint8_t __not_in_flash_func(__wrap__Z9cia2_readm)(uint32_t address) {
  flush2();
  return __real__Z9cia2_readm(address);
}

// An indexed store (5 cycles or more; a plain one takes 4) reads its address
// before it writes, and reading the interrupt register acknowledges the
// interrupt. Pitfall II clears the CIA with STA $DC00,X and relies on it:
// without the read its raster handler, which never looks at the CIA, was
// called again without end.
#define C64CIA_READS_FIRST(address) \
  (((address) & 0x0F) == 0x0D && cpu.ticks >= 5)

extern "C" void __not_in_flash_func(__wrap__Z10cia1_writemh)(uint32_t address,
                                                             uint8_t value) {
  flush1();
  if (C64CIA_READS_FIRST(address)) __real__Z9cia1_readm(address);
  __real__Z10cia1_writemh(address, value);
  if (c64input_mouseOn && (address & 0x0F) < 4) c64mouse_portWritten(address & 1);
  lazy1.due = dueOf(cpu.cia1.R);
}

extern "C" void __not_in_flash_func(__wrap__Z10cia2_writemh)(uint32_t address,
                                                             uint8_t value) {
  flush2();
#if defined(C64_EVENT_TRACE)
  if ((address & 0x0F) >= 0x0D) c64trace_event(2, 0xDD00 | (address & 0x0F), value);
#endif
  if (C64CIA_READS_FIRST(address)) __real__Z9cia2_readm(address);
  __real__Z10cia2_writemh(address, value);
  lazy2.due = dueOf(cpu.cia2.R);
}

extern "C" void __wrap__Z9resetCia1v(void) {
  __real__Z9resetCia1v();
  lazy1.pending = 0;
  lazy1.due = dueOf(cpu.cia1.R);
}

extern "C" void __wrap__Z9resetCia2v(void) {
  __real__Z9resetCia2v();
  lazy2.pending = 0;
  lazy2.due = dueOf(cpu.cia2.R);
}

extern "C" void c64cia_sync(void) {
  flush1();
  flush2();
}

extern "C" void c64cia_restart(void) {
  lazy1.pending = 0;
  lazy2.pending = 0;
  lazy1.due = dueOf(cpu.cia1.R);
  lazy2.due = dueOf(cpu.cia2.R);
}
