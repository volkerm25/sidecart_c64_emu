# Writes a copy of a MCUME pico64 source file into the build directory with
# fixes applied. The submodule itself stays untouched.
#
# Input:  MCUME_SOURCE (the original file), MCUME_PATCHED (output path)
# The file name picks the fixes. Every replacement must find its text, or the
# build stops.
#
# cpu.cpp: the undocumented store opcodes. In the original, AHX ($93, $9F),
# TAS ($9B) and SHY ($9C) print "Unsupported Opcode" and spin in while(1):
# core 1 hangs for good while the ST keeps showing the last picture. SHX
# ($9E) stored nothing, and $9F, $9E and $9C used the wrong index register.
# They now behave as on a 6510's stable path: the stored value is ANDed with
# the high byte of the base address plus one.
# Also in cpu.cpp: the 6510's read-modify-write instructions (INC, DEC, ASL,
# LSR, ROL, ROR, and the undocumented ones built on them) write the unchanged
# value before the result. Programs rely on that to acknowledge VIC
# interrupts with INC $D019 (the first write, of the value read, clears the
# flags that were set); pico64 wrote only the result, the raster IRQ stayed
# pending and fired again at once, and the main program never ran on (Great
# Giana Sisters). The extra write is made for I/O addresses ($D000-$DFFF)
# only, where it has an effect.
# Also in cpu.cpp: indexed reads (abs,X, abs,Y, (zp),Y) that cross a page
# read first from the address whose high byte is not yet fixed, as the 6510
# does. Programs use that to acknowledge both CIAs with one instruction:
# CMP $DC8E,X with X = $7F reads $DC0D, then $DD0D. Without it a CIA1
# interrupt left pending stayed asserted, the CPU went back into the IRQ
# handler after every RTI, and the main program never ran on (Ghostbusters
# II, EasyFlash). As for the writes above, only in the I/O area.
# Also in cpu.cpp: the NMI. The 6510 takes it on an edge: CIA2 pulls the
# line low when its interrupt fires and lets it go when $DD0D is read.
# pico64 latched the request in nmiLine, which cia2_clock set again on
# every call while the CIA's interrupt bit stood, and reading $DD0D did not
# clear it: right after the handler acknowledged, before its RTI, a second
# NMI came. Sample players whose handler is not reentrant broke (Turbo
# OutRun's saves A in zero page, and the main program got a wrong A back).
# Reading $DD0D now clears the latched request too. cpu_nmi also printed a
# line on every one of those calls, which cost time even with nowhere to
# print to.
#
# vic.cpp: the VIC's IRQ bit ($D019 bit 7). Acknowledging any flag cleared
# it even with another enabled flag still set, and changing the mask
# ($D01A) never recomputed it. A game enabling raster and sprite collision
# IRQs that acknowledged a collision while a raster IRQ was pending lost
# that IRQ, and since the raster flag stayed set, every later one too: the
# game hung waiting for it. Bit 7 is now (flags & mask) != 0, as on a VIC.
# Also in vic.cpp: with ECM and BMM both set (the invalid bitmap modes games
# use to blank the screen) the VIC's address bits 9 and 10 are 0. pico64
# cleared them in the RP2040's pointer to the bitmap instead of in the C64
# address, which left a pointer to unmapped memory; the first line with a
# sprite in that mode read through it, and core 1 took a HardFault and
# locked up (Ghostbusters II, EasyFlash). The bits are now cleared in the
# C64 address.
# Also in vic.cpp: sprites near the right border. The line buffer for
# sprite pixels ends at X 344, and the VIC's character codes and colours
# for the current text row (lineMemChr, lineMemCol) and the colour RAM
# follow it in memory. A sprite starting left of 344 was drawn in full, so
# one at X 321 or more wrote past the end and replaced the row's characters
# with sprite pixels: a band of garbage characters as tall as the sprite
# across the screen (clouds drifting right in Pole Position II's bends).
# Drawing now stops at the end of the buffer; of an expanded multicolour
# sprite, drawn 4 pixels at a time, up to the last 3 of the 320 visible
# pixels are lost there.
# Also in vic.cpp: graphics under sprites. Five display modes shifted the
# character's bits on before they tested whether the pixel is foreground, so
# a sprite behind the graphics, and the collision with them, went by the
# pixel beside it: an item hidden in a block shone through (The Great Giana
# Sisters). In the hires bitmap mode the lines with sprites were also one
# pixel further left, with $D021 as their background colour.
# Also in vic.cpp: the raster compare. pico64 compared only at the start
# of a line, so an interrupt handler that set $D012 (or bit 8 in $D011) to
# the line already running got its interrupt a frame late. A VIC raises it
# at once when the compare value changes to the current line. Games with
# many splits per frame lost splits whenever a handler ran long (Lemmings'
# sprite text showed the wrong rows).
# Also in vic.cpp: sprites that a program moves while they are shown.
# pico64 drew a sprite on every line from its Y on, for 21 lines (42 when
# expanded), from whatever Y held at that line. A VIC starts a sprite when
# the raster reaches its Y, and the sprite then runs its 21 lines whatever
# Y is set to meanwhile; only then can a new Y start it again. Programs that
# reuse sprites set the next Y early (Turbo OutRun sets its car's lower half
# while the upper half is drawn), and the rest of the upper half vanished.
# Each sprite now keeps the line it started on. A sprite turned off in
# $D015 stops.
# Also in vic.cpp: the length of a raster line. A PAL line is 63 cycles,
# and a CIA timer counts all of them. pico64 gave the 240 lines it draws
# 68 (1 + 6 cycles before the 40 of the display window, 5 after it, where
# a VIC has 16 cycles from the line's start to the window and 2 after it),
# and every line 3 cycles too few, those of sprites 0-2, whose accounting
# MCUME had switched off: 68 and 60 cycles instead of 63. Timers ran about
# 8 % ahead of the raster in the picture, and interrupts timed with them
# came lines early. A line now has 63: the window starts at cycle 16, and
# sprites 0-2 take their 3 cycles again. The 38-column mode added one more
# cycle, and another with XSCROLL set; they are gone (Turbo OutRun's car
# switched to its lower half's graphics 3 lines early).
# Also in vic.cpp: the cycles sprites 3-7 take. pico64 sets 5 cycles a line
# aside for them: the 6510 gets those the sprites leave, the CIAs all 5.
# With more sprites shown the VIC takes more (2 a sprite, and 1 more), and
# the CIAs got all of them, while the 6510 still got its full share of the
# line: a line ran more than 63 cycles for the CIAs, and their timers ran
# ahead of the raster. Turbo OutRun times its car's lower half with a CIA2
# timer from line 1; with its sprites the NMI came 14 lines early, before
# the upper half had started, and only the lower half showed. The cycles
# past the 5 now come off the 6510's share, as on a C64.
# Also in vic.cpp: the lines it draws. pico64 drew raster lines 31-270, 20
# above and below the display area; it now draws 40-279, 11 above and 29
# below, where games that open the bottom border put their sprites (Turbo
# OutRun's speedometers end on line 279).
# Lines wholly in the border were filled with the border colour but never
# handed to emu_DrawLine16; outside the display area they kept whatever was
# drawn there last (black after a reset, another game's sprites). They are
# handed on now.
# Also in cpu.cpp: the 6510's reads at the program counter. Every byte,
# opcodes included, went through a call into the PLA's map for its page;
# opcodes and operands in plain RAM are now read directly (the map still
# decides which pages are RAM).
#
# cia2.cpp: the serial bus lines. Off the Teensy READ_CLK_DATA() is 0, so
# CLK and DATA always read low, as if a device held them: the KERNAL took any
# serial access to a device (OPEN, or LOAD from device 9) as answered, then
# waited forever for the device to let DATA go. An empty bus now reads high
# on both lines unless the C64 pulls them low itself (port A bits 4 and 5
# set as outputs), so the KERNAL reports DEVICE NOT PRESENT. Bits 0-5 read
# what was written to them even when set as inputs; inputs now read high,
# as the port's pull-ups make them with nothing attached. Turbo OutRun
# checks user port line PA2 (bit 2, an input) and leaves its check with RTI
# instead of RTS when it reads low, which crashed the game at its title.
#
# pla.cpp: SID accesses. Without reSID (HAS_SND unset) writes went nowhere
# and reads returned 0; they now go to c64/c64sid.c, which turns the SID
# into YM2149 registers.
# Also in pla.cpp: cartridges (c64/c64cart.c). pico64 had the ROM windows as
# 1-byte placeholders, and a write to the 6510 port ($01) always picked the
# maps without a cartridge, so a cartridge vanished at the first bank
# switch. pla_setCartridgeLines now builds the set of maps for the GAME and
# EXROM lines, which the port selects from. pico64's cartridge tables are
# wrong for some port values (BASIC or I/O where the C64 has RAM); the set
# takes their right rows and pico64's own maps for the others, as the C64's
# PLA does. In Ultimax mode writes use the map with I/O for every port
# value. ROML and ROMH read through c64cart's bank pointers, and I/O 1
# ($DE00) and I/O 2 ($DF00) tell c64cart about accesses (bank registers);
# what is read there and that writes land in RAM is unchanged. A cartridge
# with RAM at I/O 2 (EasyFlash) gets those accesses instead, apart from the
# C64's RAM under the I/O area, which games use for graphics. In Ultimax
# mode I/O 1/2 read 0; they now read as in the other modes (EasyFlash's boot
# code runs in Ultimax mode and uses its RAM).

file(READ "${MCUME_SOURCE}" source)
get_filename_component(name "${MCUME_SOURCE}" NAME)

function(mcume_replace from to)
    string(FIND "${source}" "${from}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "patch_mcume: text not found in ${name}:\n${from}")
    endif()
    string(REPLACE "${from}" "${to}" patched "${source}")
    set(source "${patched}" PARENT_SCOPE)
endfunction()

if(name STREQUAL "cpu.cpp")

# Diagnosis (C64_EVENT_TRACE, off by default): every NMI taken into
# c64host's event ring, with the PC it interrupted.
mcume_replace(
    "\t\t\tif (!cpu.nmi && ((cpu.cia2.R[0x0D] & 0x80) | cpu.nmiLine)) {\n\t\t\t\tcpu_nmi_do();"
    "\t\t\tif (!cpu.nmi && ((cpu.cia2.R[0x0D] & 0x80) | cpu.nmiLine)) {\n#if defined(C64_EVENT_TRACE)\n\t\t\t\t{ extern void c64trace_nmi(uint16_t pc); c64trace_nmi(cpu.pc); }\n#endif\n\t\t\t\tcpu_nmi_do();")

# The raster interrupt: the VIC pulls IRQ low as a line begins, and the 6510
# sees it two cycles before an instruction ends, so no handler starts in the
# line's first two cycles. pico64 took it there, and handlers ran two cycles
# early: the check that steadies a raster interrupt (see $D012 in vic.cpp)
# read the same line whether it was a cycle late or not, and a picture
# scrolled with VSP jumped (Onslaught's intro of Maniac Mansion).
mcume_replace(
    "				if (((cpu.vic.R[0x19] | cpu.cia1.R[0x0D]) & 0x80)) {"
    "				if ((cpu.cia1.R[0x0D] & 0x80) || ((cpu.vic.R[0x19] & 0x80) && cpu.lineCyclesAbs - c >= 2)) {")

# AHX/SHA, both forms Y-indexed: A & X & (H + 1).
mcume_replace(
    "INLINEOP void ahx() { //todo (is unstable)\n\tUNSUPPORTED\n}"
    "INLINEOP void ahx() { // stable path: A & X & (H + 1), Y-indexed\n\tputvalue(cpu.a & cpu.x & (uint8_t)(((cpu.ea - cpu.y) >> 8) + 1));\n}")

# $9F AHX abs,Y (was abs,X).
mcume_replace(
    "OPCODE void op0x9F(void) { //undocumented\n\tcpu.ticks = 5;\n\tabsx();\n\tahx();"
    "OPCODE void op0x9F(void) { //undocumented\n\tcpu.ticks = 5;\n\tabsy();\n\tahx();")

# $9B TAS abs,Y: SP = A & X, store SP & (H + 1).
mcume_replace(
    "\tabsy();\n\t//tas();\n\tUNSUPPORTED;"
    "\tabsy();\n\tcpu.sp = cpu.a & cpu.x;\n\tputvalue(cpu.sp & (uint8_t)(((cpu.ea - cpu.y) >> 8) + 1));")

# $9C SHY abs,X (was abs,Y): Y & (H + 1).
mcume_replace(
    "\tabsy();\n\t//shy();\n\tUNSUPPORTED;"
    "\tabsx();\n\tputvalue(cpu.y & (uint8_t)(((cpu.ea - cpu.x) >> 8) + 1));")

# Read-modify-write: the unchanged value first, for I/O.
mcume_replace(
    "INLINEOP void inc() {\n\tuint32_t result = getvalue() + 1;\n"
    "INLINEOP void inc() {\n\tuint32_t original = getvalue();\n\tif ((cpu.ea & 0xF000) == 0xD000) putvalue(original); // 6510 RMW: writes the unchanged value first\n\tuint32_t result = original + 1;\n")
mcume_replace(
    "INLINEOP void dec() {\n\tuint32_t result = getvalue() - 1;\n"
    "INLINEOP void dec() {\n\tuint32_t original = getvalue();\n\tif ((cpu.ea & 0xF000) == 0xD000) putvalue(original); // 6510 RMW: writes the unchanged value first\n\tuint32_t result = original - 1;\n")
mcume_replace(
    "INLINEOP void asl() {\n\tuint32_t result = getvalue();\n"
    "INLINEOP void asl() {\n\tuint32_t result = getvalue();\n\tif ((cpu.ea & 0xF000) == 0xD000) putvalue(result); // 6510 RMW: writes the unchanged value first\n")
mcume_replace(
    "\tuint32_t value = getvalue();\n\tuint32_t result = value >> 1;\n"
    "\tuint32_t value = getvalue();\n\tif ((cpu.ea & 0xF000) == 0xD000) putvalue(value); // 6510 RMW: writes the unchanged value first\n\tuint32_t result = value >> 1;\n")
mcume_replace(
    "\tuint16_t value = getvalue();\n\tuint16_t result = (value << 1) | (cpu.cpustatus & FLAG_CARRY);\n"
    "\tuint16_t value = getvalue();\n\tif ((cpu.ea & 0xF000) == 0xD000) putvalue(value); // 6510 RMW: writes the unchanged value first\n\tuint16_t result = (value << 1) | (cpu.cpustatus & FLAG_CARRY);\n")
mcume_replace(
    "\tuint32_t value = getvalue();\n\tuint16_t result = (value >> 1) | ((cpu.cpustatus & FLAG_CARRY) << 7);\n"
    "\tuint32_t value = getvalue();\n\tif ((cpu.ea & 0xF000) == 0xD000) putvalue(value); // 6510 RMW: writes the unchanged value first\n\tuint16_t result = (value >> 1) | ((cpu.cpustatus & FLAG_CARRY) << 7);\n")

# Diagnosis (C64_PC_TRACE, off by default): the last 256 instructions,
# until the first one in [C64_PC_TRACE_FROM, C64_PC_TRACE_TO) or the stack
# pointer below C64_PC_TRACE_SP_BELOW, or at the first BRK with
# C64_PC_TRACE_BRK (c64host.cpp).
mcume_replace(
    "void cpu_nmi();\n"
    "void cpu_nmi();\n#if defined(C64_PC_TRACE_FROM)\nextern \"C\" volatile uint32_t c64trace_ring[256];\nextern \"C\" volatile uint8_t c64trace_pos;\nextern \"C\" volatile uint8_t c64trace_frozen;\n#endif\n")
mcume_replace(
    "\t\t\topcode = read6502(cpu.pc++);\n"
    "#if defined(C64_PC_TRACE_FROM)\n\t\t\tif (!c64trace_frozen) {\n\t\t\t\tc64trace_ring[c64trace_pos++] = ((uint32_t)cpu.pc << 16) | ((uint32_t)cpu.sp << 8) | cpu.a;\n\t\t\t\tif ((cpu.pc >= C64_PC_TRACE_FROM && cpu.pc < C64_PC_TRACE_TO) || cpu.sp < C64_PC_TRACE_SP_BELOW) c64trace_frozen = 1;\n\t\t\t}\n#endif\n\t\t\topcode = read6502(cpu.pc++);\n#if defined(C64_PC_TRACE_FROM)\n\t\t\tif (C64_PC_TRACE_BRK && opcode == 0x00) c64trace_frozen = 1;\n#endif\n")

# Saved states (c64/c64state.cpp): the cycles cpu_clock carries from one
# raster line into the next were a static inside it; they are now a global
# the state can save and restore. Not initialised, to stay out of .data.
mcume_replace(
    "void cpu_clock(int cycles) {\nstatic int c = 0;\n"
    "int cpu_clockCarry; // cycles carried into the next line\nvoid cpu_clock(int cycles) {\nint &c = cpu_clockCarry;\n")

# NMI: reading $DD0D clears the latched request; no printf.
mcume_replace(
    "void cpu_nmi() {\n  cpu.nmiLine = 1;\n  printf(\"nmiLine=1\\n\");\n}\nvoid cpu_clearNmi() {\n\tcpu.nmi = 0;\n}"
    "void cpu_nmi() {\n  cpu.nmiLine = 1;\n}\nvoid cpu_clearNmi() { // CIA2's $DD0D read: the line is released\n\tcpu.nmi = 0;\n\tcpu.nmiLine = 0;\n}")

# Indexed reads crossing a page: the read before the high byte is fixed.
mcume_replace(
    "\tuint16_t h = read6502(cpu.pc) + cpu.x;\n\tif (h & 0x100) cpu.ticks += 1;\n\tcpu.ea = h + (read6502(cpu.pc + 1) << 8);\n"
    "\tuint16_t h = read6502(cpu.pc) + cpu.x;\n\tuint16_t high = read6502(cpu.pc + 1) << 8;\n\tif (h & 0x100) {\n\t\tcpu.ticks += 1;\n\t\tif ((high & 0xF000) == 0xD000) read6502(high | (h & 0xFF)); // 6510: dummy read before the page is fixed\n\t}\n\tcpu.ea = h + high;\n")
mcume_replace(
    "\tuint16_t h = read6502(cpu.pc) + cpu.y;\n\tif (h & 0x100) cpu.ticks += 1;\n\tcpu.ea = h + (read6502(cpu.pc + 1) << 8);\n"
    "\tuint16_t h = read6502(cpu.pc) + cpu.y;\n\tuint16_t high = read6502(cpu.pc + 1) << 8;\n\tif (h & 0x100) {\n\t\tcpu.ticks += 1;\n\t\tif ((high & 0xF000) == 0xD000) read6502(high | (h & 0xFF)); // 6510: dummy read before the page is fixed\n\t}\n\tcpu.ea = h + high;\n")
mcume_replace(
    "\tif (((h + cpu.y) & 0xff) != (h & 0xff)) cpu.ticks += 1;\n\tcpu.ea = h + cpu.y;\n"
    "\tif (((h + cpu.y) & 0xff) != (h & 0xff)) cpu.ticks += 1;\n\tif (((h & 0xff) + cpu.y) > 0xff && (h & 0xF000) == 0xD000) read6502((h & 0xff00) | ((h + cpu.y) & 0xff)); // 6510: dummy read before the page is fixed\n\tcpu.ea = h + cpu.y;\n")

# $9E SHX abs,Y (was abs,X, and stored nothing): X & (H + 1).
mcume_replace(
    "\tabsx();\n\t//shx();"
    "\tabsy();\n\tputvalue(cpu.x & (uint8_t)(((cpu.ea - cpu.y) >> 8) + 1));")

# Opcodes and operands from plain RAM without the call through the PLA's
# map. Only the reads at the program counter: inlined into every opcode,
# the same for all reads and writes would cost 18 KB more RAM.
mcume_replace("read6502(cpu.pc" "read6502PC(cpu.pc")
mcume_replace(
    "INLINEOP uint8_t read6502ZP(const uint32_t address) __attribute__ ((hot));"
    "uint8_t r_ram(uint32_t address);\nINLINEOP uint8_t read6502PC(const uint32_t address) {\n\tr_ptr_t read = (*cpu.plamap_r)[address >> 8];\n\tif (read == r_ram) return cpu.RAM[address];\n\treturn read(address);\n}\n\nINLINEOP uint8_t read6502ZP(const uint32_t address) __attribute__ ((hot));")

elseif(name STREQUAL "vic.cpp")

# Diagnosis (C64_EVENT_TRACE, off by default): VIC writes into c64host's
# event ring.
mcume_replace(
    "void vic_write(uint32_t address, uint8_t value) {\n\n  address &= 0x3F;\n"
    "#if defined(C64_EVENT_TRACE)\nextern \"C\" void c64trace_event(uint8_t kind, uint16_t address, uint8_t value);\n#endif\nvoid vic_write(uint32_t address, uint8_t value) {\n\n  address &= 0x3F;\n#if defined(C64_EVENT_TRACE)\n  if (C64_EVENT_TRACE > 1 || address == 0x03 || address == 0x05 || address == 0x07 || address == 0x15 || address == 0x17) c64trace_event(1, 0xD000 | address, value);\n#endif\n")

# $D019: acknowledging clears the flags written as 1; bit 7 stays if an
# enabled flag is left.
mcume_replace(
    "    case 0x19 : //IRQs\n      cpu.vic.R[0x19] &= (~value & 0x0f);\n      break;"
    "    case 0x19 : //IRQs\n      cpu.vic.R[0x19] &= (~value & 0x0f);\n      if (cpu.vic.R[0x19] & cpu.vic.R[0x1a]) cpu.vic.R[0x19] |= 0x80;\n      break;")

# $D01A: a new mask raises or drops bit 7 at once.
mcume_replace(
    "    case 0x1A : //IRQ Mask\n      cpu.vic.R[address] = value & 0x0f;\n      break;"
    "    case 0x1A : //IRQ Mask\n      cpu.vic.R[address] = value & 0x0f;\n      if (cpu.vic.R[0x19] & cpu.vic.R[0x1a] & 0x0f) cpu.vic.R[0x19] |= 0x80;\n      else cpu.vic.R[0x19] &= 0x7f;\n      break;")

# Graphics under sprites: shift after the pixel, not before.
mcume_replace(
    "for (unsigned i = 0; i < 4; i++) {\n          if (p >= pe) break;\n          int c = (chr >> 6) & 0x03;\n          chr = chr << 2;\n"
    "for (unsigned i = 0; i < 4; i++, chr <<= 2) {\n          if (p >= pe) break;\n          int c = (chr >> 6) & 0x03;\n")
mcume_replace(
    "for (unsigned i = 0; i < 4; i++) {\n          if (p >= pe) break;\n\n          chr = chr << 2;\n"
    "for (unsigned i = 0; i < 4; i++, chr <<= 2) {\n          if (p >= pe) break;\n")
mcume_replace(
    "for (unsigned i = 0; i < 4; i++) {\n        if (p >= pe) break;\n\n        chr = chr << 2;\n"
    "for (unsigned i = 0; i < 4; i++, chr <<= 2) {\n        if (p >= pe) break;\n")
mcume_replace(
    "for (unsigned i = 0; i < m; i++) {\n\n        int sprite = *spl++;\n\n        chr = chr << 1;\n"
    "for (unsigned i = 0; i < m; i++, chr <<= 1) {\n\n        int sprite = *spl++;\n\n")
mcume_replace(
    "for (unsigned i = 0; i < m; i++) {\n\n        int sprite = *spl;\n        *spl++ = 0;\n\n        chr = chr << 1;\n"
    "for (unsigned i = 0; i < m; i++, chr <<= 1) {\n\n        int sprite = *spl;\n        *spl++ = 0;\n\n")
mcume_replace(
    "pixel = (chr & 0x80) ? fgcol :cpu.vic.B0C;"
    "pixel = (chr & 0x80) ? fgcol : bgcol;")

# Sprite pixels stop at the end of the line buffer.
mcume_replace(
    "uint16_t * slp = &cpu.vic.spriteLine[x]; //Sprite-Line-Pointer"
    "uint16_t * slp = &cpu.vic.spriteLine[x]; //Sprite-Line-Pointer\n          uint16_t * const slpEnd = &cpu.vic.spriteLine[SPRITE_MAX_X]; // lineMemChr follows\n          const int slpStep = ((cpu.vic.MMC & b) ? 2 : 1) * ((cpu.vic.MXE & b) ? 2 : 1);")
mcume_replace(
    "for (unsigned cnt = 0; (spriteData > 0) && (cnt < 24); cnt++) {"
    "for (unsigned cnt = 0; (spriteData > 0) && (cnt < 24) && (slp + slpStep <= slpEnd); cnt++) {")

# Raster compare written to the current line: interrupt at once.
mcume_replace(
    "      cpu.vic.intRasterLine = (cpu.vic.intRasterLine & 0xff) | ((((uint16_t) value) << 1) & 0x100);\n"
    "      {\n        uint16_t oldCompare = cpu.vic.intRasterLine;\n        cpu.vic.intRasterLine = (cpu.vic.intRasterLine & 0xff) | ((((uint16_t) value) << 1) & 0x100);\n        if (cpu.vic.intRasterLine != oldCompare && cpu.vic.rasterLine == cpu.vic.intRasterLine) cpu.vic.R[0x19] |= 1 | ((cpu.vic.R[0x1a] & 1) << 7); // compare met at once\n      }\n")
mcume_replace(
    "      cpu.vic.intRasterLine = (cpu.vic.intRasterLine & 0x100) | value;\n"
    "      {\n        uint16_t oldCompare = cpu.vic.intRasterLine;\n        cpu.vic.intRasterLine = (cpu.vic.intRasterLine & 0x100) | value;\n        if (cpu.vic.intRasterLine != oldCompare && cpu.vic.rasterLine == cpu.vic.intRasterLine) cpu.vic.R[0x19] |= 1 | ((cpu.vic.R[0x1a] & 1) << 7); // compare met at once\n      }\n")

# Sprites 3-7 past their 5 cycles: taken from the 6510, not added to the
# line.
mcume_replace(
    "    int t = MAXCYCLESSPRITES3_7 - cpu.vic.spriteCycles3_7;\n    if (t > 0) cpu_clock(t);\n"
    "    int t = MAXCYCLESSPRITES3_7 - cpu.vic.spriteCycles3_7;\n    if (t > 0) cpu_clock(t);\n    else { extern int cpu_clockCarry; cpu_clockCarry += t; } // the VIC's cycles come off the 6510's\n")

# 63 cycles a line: 16 before the display window, 2 after it, and sprites
# 0-2's 3 cycles.
mcume_replace(
    "  spl = &cpu.vic.spriteLine[24];\n  cpu_clock(6);\n"
    "  spl = &cpu.vic.spriteLine[24];\n  cpu_clock(1); // with the 15 before: the display window starts at cycle 16\n")
mcume_replace(
    "\tcpu_clock(5);\n    fastFillLineNoSprites(p, pe + BORDER_RIGHT, cpu.vic.colors[0]);"
    "\tcpu_clock(2);\n    fastFillLineNoSprites(p, pe + BORDER_RIGHT, cpu.vic.colors[0]);")
mcume_replace(
    "//Rechter Rand nach CSEL, im Textbereich\ncpu_clock(5);\n"
    "//Rechter Rand nach CSEL, im Textbereich\ncpu_clock(2);\n")
mcume_replace(
    "#if 0\n  {\n    int t = MAXCYCLESSPRITES0_2 - cpu.vic.spriteCycles0_2;\n    if (t > 0) cpu_clock(t);\n    if (cpu.vic.spriteCycles0_2 > 0) cia_clockt(cpu.vic.spriteCycles0_2);\n  }\n#endif\n"
    "#if 1\n  {\n    int t = MAXCYCLESSPRITES0_2 - cpu.vic.spriteCycles0_2;\n    if (t > 0) cpu_clock(t);\n    else { extern int cpu_clockCarry; cpu_clockCarry += t; } // the VIC's cycles come off the 6510's\n    if (cpu.vic.spriteCycles0_2 > 0) cia_clockt(cpu.vic.spriteCycles0_2);\n  }\n#endif\n")

# XSCROLL: the pixels left of the first character show the background, black
# in the modes whose 0 bits are black, and sprites. pico64 showed the border
# colour there in 40 columns, which flickered beside a scrolling text whose
# border had another colour (the intro of Arkanoid's FFG version). Neither
# XSCROLL nor the 38-column border takes cycles of its own.
mcume_replace(
    "  if (xscroll > 0) {\n    uint16_t col = cpu.vic.colors[0];\n\n    if (!cpu.vic.CSEL) {\n      cpu_clock(1);\n      uint16_t sprite;\n      for (int i = 0; i < xscroll; i++) {\n        SPRITEORFIXEDCOLOR();\n      }\n    } else {\n      spl += xscroll;\n      for (unsigned i = 0; i < xscroll; i++) {\n        *p++ = col;\n      }\n\n    }\n  }\n"
    "  mode = (cpu.vic.ECM << 2) | (cpu.vic.BMM << 1) | cpu.vic.MCM;\n  narrowLeft = !cpu.vic.CSEL;\n  if (xscroll > 0) {\n    uint16_t col = (mode == 2 || mode > 4) ? cpu.vic.palette[0] : cpu.vic.colors[1];\n    uint16_t sprite;\n    for (int i = 0; i < xscroll; i++) {\n      SPRITEORFIXEDCOLOR();\n    }\n  }\n")
mcume_replace(
    "  uint16_t xscroll;\n"
    "  uint16_t xscroll;\n  bool narrowLeft;\n")
# The VIC opens the left border at the start of the line, so CSEL counts as
# it is there; only the right border goes by CSEL at the end.
mcume_replace(
    "  if (!cpu.vic.CSEL) {\n    cpu_clock(1);\n    uint16_t col = cpu.vic.colors[0];\n    p = &linebuffer[0]; // tft.getLineBuffer((r - FIRSTDISPLAYLINE));\n#if 0\n    // Sprites im Rand\n    uint16_t sprite;\n    uint16_t * spl;\n    spl = &cpu.vic.spriteLine[24 + xscroll];\n\n    SPRITEORFIXEDCOLOR()\n    SPRITEORFIXEDCOLOR()\n    SPRITEORFIXEDCOLOR()\n    SPRITEORFIXEDCOLOR()\n    SPRITEORFIXEDCOLOR()\n    SPRITEORFIXEDCOLOR()\n    SPRITEORFIXEDCOLOR() //7\n#else\n    //keine Sprites im Rand\n    *p++ = col; *p++ = col; *p++ = col; *p++ = col;\n    *p++ = col; *p++ = col; *p = col;\n\n#endif\n\n"
    "  if (narrowLeft) {\n    for (int i = 0; i < 7; i++) linebuffer[i] = cpu.vic.colors[0];\n  }\n  if (!cpu.vic.CSEL) {\n    uint16_t col = cpu.vic.colors[0];\n")

# Raster lines 40-279 drawn.
mcume_replace(
    "#define FIRSTDISPLAYLINE      (  51 - BORDER )\n#define LASTDISPLAYLINE       ( 250 + BORDER )\n"
    "#define FIRSTDISPLAYLINE      ( 40 )\n#define LASTDISPLAYLINE       ( 279 )\n")

# Border lines go out too.
mcume_replace(
    "\tcpu_clock(2);\n    fastFillLineNoSprites(p, pe + BORDER_RIGHT, cpu.vic.colors[0]);\n    goto noDisplayIncRC ;"
    "\tcpu_clock(2);\n    fastFillLineNoSprites(p, pe + BORDER_RIGHT, cpu.vic.colors[0]);\n    emu_DrawLine16(&linebuffer[0], SCREEN_WIDTH, SCREEN_HEIGHT, (r - FIRSTDISPLAYLINE));\n    goto noDisplayIncRC ;")

# In 38-column mode the right border covers the line's last 9 pixels.
# pico64 aimed past the line (SCREEN_WIDTH - 9 + BORDER_LEFT, from a wider
# line buffer) and left the fill commented out, so a horizontal scroller
# showed the column it was drawing in at the right edge.
mcume_replace(
    "    p = &linebuffer[SCREEN_WIDTH - 9 + BORDER_LEFT];"
    "    p = &linebuffer[SCREEN_WIDTH - 9];")
mcume_replace(
    "    //while (p < pe) {\n    //  *p++ = col;\n    //}"
    "    while (p < pe) {\n      *p++ = col;\n    }")

# VSP (DMA delay): a $D011 write that starts a bad line in the middle of an
# idle line lets VC count only from there to cycle 54, and the whole picture
# below starts that many characters further on. Super Mario Bros. 64 scrolls
# this way; without it only the fine scroll moved, and the picture jumped
# back every eight pixels. The write is on the instruction's last cycle.
mcume_replace(
    "      cpu.vic.badline = (cpu.vic.denLatch && (cpu.vic.rasterLine >= 0x30) && (cpu.vic.rasterLine <= 0xf7) && ( (cpu.vic.rasterLine & 0x07) == (value & 0x07)));\n\n    if (cpu.vic.badline) {\n"
    "      cpu.vic.badline = (cpu.vic.denLatch && (cpu.vic.rasterLine >= 0x30) && (cpu.vic.rasterLine <= 0xf7) && ( (cpu.vic.rasterLine & 0x07) == (value & 0x07)));\n\n    if (cpu.vic.badline) {\n    if (cpu.vic.idle) {\n      int cycle = instructionEnd();\n      if (cycle >= 14 && cycle < 54) vspChars = 54 - cycle;\n    }\n")
mcume_replace(
    "void vic_do(void) {\n"
    "// Characters VC counts in a line whose bad line started late (VSP).\nstatic int8_t vspChars;\n\nvoid vic_do(void) {\n")
mcume_replace(
    "    cpu.vic.idle = 1;\n    cpu.vic.vcbase = vc;\n  }\n  //Ist dies richtig ??"
    "    cpu.vic.idle = 1;\n    cpu.vic.vcbase = (vc + vspChars) & 0x3ff;\n  }\n  vspChars = 0;\n  //Ist dies richtig ??")
# VC wraps within the 1024 bytes of the video matrix and the colour RAM.
mcume_replace(
    "cpu.RAM[cpu.vic.videomatrix + vc + x]; \\\n\t  cpu.vic.lineMemCol[x] = cpu.vic.COLORRAM[vc + x]; \\"
    "cpu.RAM[cpu.vic.videomatrix + ((vc + x) & 0x3ff)]; \\\n\t  cpu.vic.lineMemCol[x] = cpu.vic.COLORRAM[(vc + x) & 0x3ff]; \\")

# A PAL frame has 312 lines, 0-311; pico64 went on to line 312. Super Mario
# Bros. 64 counts, and took the C64 for a PAL-N one, whose lines have 65
# cycles instead of 63.
mcume_replace(
    "if ( cpu.vic.rasterLine >= LINECNT ) {"
    "if ( cpu.vic.rasterLine >= LINECNT - 1 ) {")

# $D011/$D012 are read on the instruction's last cycle, which can already lie
# in the next raster line. The usual way to steady a raster interrupt (CMP
# $D012, then a branch to the next instruction) tells the two apart; reading
# the old line every time left it a cycle off now and then, and with VSP a
# cycle is a character. Lines with a bad line count fewer cycles
# here and keep the old line.
mcume_replace(
    "      ret = (cpu.vic.R[address] & 0x7F) | ((cpu.vic.rasterLine & 0x100) >> 1);"
    "      ret = (cpu.vic.R[address] & 0x7F) | ((rasterLineRead() & 0x100) >> 1);")
mcume_replace(
    "      ret = cpu.vic.rasterLine;"
    "      ret = rasterLineRead();")
mcume_replace(
    "// Characters VC counts in a line whose bad line started late (VSP).\n"
    "// The cycle of the raster line the current instruction ends before.\nstatic inline int instructionEnd(void) {\n  extern int cpu_clockCarry;\n  return cpu.lineCyclesAbs - cpu_clockCarry + cpu.vic.spriteCycles3_7 + cpu.ticks;\n}\n\nstatic int rasterLineRead(void) {\n  int r = cpu.vic.rasterLine;\n  if (instructionEnd() > CYCLESPERRASTERLINE) r = (r >= LINECNT - 1) ? 0 : r + 1;\n  return r;\n}\n\n// Characters VC counts in a line whose bad line started late (VSP).\n")

# The VIC takes the bus for sprite 0 from cycle 55 on (sprite 1: 57), before it
# reads the sprite pointers; an INC begun in cycle 52 stalls there and
# writes only in the next line. The 6510 gets the line's last cycles after the
# sprites then, not before: Lemmings moves the pointers of its landscape made
# of sprites there, and the first of each group changed a line early.
mcume_replace(
    "    } else { \\\n      cpu_clock(1); \\\n    } \\\n  };\n\n#define SPRITEORFIXEDCOLOR"
    "    } else { \\\n      columnClock(x); \\\n    } \\\n  };\n\n// The sprites being shown, the columns of the display the 6510 runs in, and\n// the cycles kept for it until the sprites are read.\nstatic uint8_t spriteActive;\nstatic int cpuColumns = 40;\nstatic int heldCycles;\nstatic int keptCycles; // likewise, over the end of the line\n\n// One function, as BADLINE stands in every display mode and the core is in RAM.\nstatic void __attribute__((noinline)) columnClock(int x) {\n  if (x < cpuColumns) cpu_clock(1);\n  else heldCycles++;\n}\n\n#define SPRITEORFIXEDCOLOR")
mcume_replace(
    "  mode = (cpu.vic.ECM << 2) | (cpu.vic.BMM << 1) | cpu.vic.MCM;\n\n  if ( !cpu.vic.idle)  {\n"
    "  if ( !cpu.vic.idle)  {\n    if (vspChars) vspChars -= 40; // written before the columns: this line counts 40 itself\n")
mcume_replace(
    "//Rechter Rand nach CSEL, im Textbereich\ncpu_clock(2);\n"
    "//Rechter Rand nach CSEL, im Textbereich\nif (cpuColumns < 40) heldCycles += 2;\nelse {\n  cpu_clock(2 + heldCycles);\n  heldCycles = 0;\n}\n")
mcume_replace(
    "int t = MAXCYCLESSPRITES0_2 - cpu.vic.spriteCycles0_2;"
    "int t = MAXCYCLESSPRITES0_2 - cpu.vic.spriteCycles0_2 + heldCycles;\n    heldCycles = 0;\n    if (cpu.vic.denLatch && (spriteActive & 1) && cpu.vic.spriteCycles3_7 >= 10 && r >= 0x2f && r < 0xf7 && ((r + 1) & 7) == cpu.vic.YSCROLL) {\n      keptCycles = 4;\n      t -= 2;\n    }")

# The same in the lines of the upper and lower border, two cycles further on
# here, and in idle lines: Super Mario Bros. 64 reads $D012 in such a line.
mcume_replace(
    "  if (cpu.vic.borderFlag) {\n	cpu_clock(2);\n"
    "  // spriteActive has the sprites that start in this line only at its end.\n  {\n  uint8_t reading = spriteActive;\n  for (int i = 0; i < 2; i++) {\n    if (cpu.vic.R[2 * i + 1] == (r & 0xff)) reading |= cpu.vic.R[0x15] & (1 << i);\n  }\n  cpuColumns = (reading & 1) ? 35 : (reading & 2) ? 37 : 40;\n  }\n  if (cpu.vic.borderFlag) {\n	cpu_clock(2);\n	cpuColumns -= 2;\n")
mcume_replace(
    "		i = (i + 1) & 0x07;\n		if (!i) CYCLES(1);\n"
    "		if (!(++i & 0x07)) {\n			if (cpu.vic.badline) cia_clockt(1);\n			else columnClock((i >> 3) - 1);\n		}\n")

# In a bad line the VIC asks for the bus in cycle 12, three cycles before it
# reads: the 6510 runs in cycles 1-11 and 55-63, 20 of them, not 23.
mcume_replace(
    "   //HBlank:\n   cpu_clock(10);\n"
    "   //HBlank:\n   if (cpu.vic.badline) {\n     if (keptCycles) keptCycles += 3;\n     cpu_clock(keptCycles ? 3 : 6);\n     cia_clockt(3);\n     heldCycles = 2 + keptCycles;\n   } else {\n     cpu_clock(6);\n     cpu_clock(4 + keptCycles);\n   }\n   keptCycles = 0;\n")

# With sprite 0 and sprites 3-7 on, a bad line leaves the 6510 one cycle, so an
# instruction begun in the last two cycles of the line before writes only in the
# line after the bad one. pico64 writes when it begins: keep those cycles, and
# the bad line's own, until the bad line has read its sprite pointers. Two more,
# because pico64 takes an interrupt two cycles earlier than a 6510.
mcume_replace(
    "#if PAL\n   cpu_clock(2);\n#else"
    "#if PAL\n   if (!keptCycles) cpu_clock(2);\n#else")

# The cycles a sprite takes from the 6510: two to read it, and three before
# that in which the VIC asks for the bus, unless it still has it for the
# sprite before (next number: none, the one after: two). pico64 took one
# instead of three. Super Mario Bros. 64 allows for the five of a sprite in
# the line where it scrolls, and the picture jumped.
mcume_replace(
    "            if (!lastSpriteNum) cpu.vic.spriteCycles0_2 += 1;\n            cpu.vic.spriteCycles0_2 += 2;\n"
    "            cpu.vic.spriteCycles0_2 += spriteCost;\n")
mcume_replace(
    "            if (!lastSpriteNum) cpu.vic.spriteCycles3_7 += 1;\n            cpu.vic.spriteCycles3_7 += 2;\n"
    "            cpu.vic.spriteCycles3_7 += spriteCost;\n")
mcume_replace(
    "          //Sprite Cycles\n          if (i < 3) {\n"
    "          //Sprite Cycles\n          int spriteCost = (i - lastSpriteNum) * 2;\n          if (spriteCost > 5) spriteCost = 5;\n          if (i < 3) {\n")
mcume_replace(
    "    short lastSpriteNum = 0;\n"
    "    short lastSpriteNum = -3;\n")

# The cycles of sprites 0-2 pass for the raster line read by $D012, too.
mcume_replace(
    "    if (t > 0) cpu_clock(t);\n    else { extern int cpu_clockCarry; cpu_clockCarry += t; } // the VIC's cycles come off the 6510's\n    if (cpu.vic.spriteCycles0_2 > 0)"
    "    cpu.lineCyclesAbs += cpu.vic.spriteCycles0_2;\n    if (t > 0) cpu_clock(t);\n    else { extern int cpu_clockCarry; cpu_clockCarry += t; cpu.lineCyclesAbs += t; } // the VIC's cycles come off the 6510's\n    if (cpu.vic.spriteCycles0_2 > 0)")

# Sprites run their 21 (or 42) lines from the line their Y started them.
mcume_replace(
    "  uint32_t spriteYCheck = cpu.vic.R[0x15]; //Sprite enabled Register\n"
    "  // The line each sprite started on, for sprites being shown.\n  static uint16_t spriteStart[8];\n  spriteActive &= cpu.vic.R[0x15];\n  uint32_t spriteYCheck = cpu.vic.R[0x15]; //Sprite enabled Register\n")
mcume_replace(
    "        short y = cpu.vic.R[i * 2 + 1];\n\n        if ( (r >= y ) && //y-Position > Sprite-y ?\n             (((r < y + 21) && (~R17 & b )) || // ohne y-expansion\n              ((r < y + 2 * 21 ) && (R17 & b ))) ) //mit y-expansion\n        {\n"
    "        short y = cpu.vic.R[i * 2 + 1];\n        int spriteRow = -1;\n        if (spriteActive & b) {\n          int since = r - spriteStart[i];\n          if (since < 0) since += LINECNT;\n          if (since < ((R17 & b) ? 2 * 21 : 21)) spriteRow = since;\n          else spriteActive &= ~b;\n        }\n        if (spriteRow < 0 && (r & 0xff) == y) {\n          spriteActive |= b;\n          spriteStart[i] = r;\n          spriteRow = 0;\n        }\n\n        if (spriteRow >= 0)\n        {\n")
mcume_replace(
    "          unsigned short lineOfSprite = r - y;\n"
    "          unsigned short lineOfSprite = spriteRow;\n")

# ECM + BMM: address bits 9 and 10 cleared in the C64 address, not the
# pointer.
mcume_replace(
    "  if ((cpu.vic.R[0x11] & 0x60) == 0x60)  cpu.vic.bitmapPtr = (uint8_t*)((uintptr_t)cpu.vic.bitmapPtr & 0xf9ff);"
    "  if ((cpu.vic.R[0x11] & 0x60) == 0x60)  cpu.vic.bitmapPtr = (uint8_t*) &cpu.RAM[(cpu.vic.bank | ((r18 & 0x08) * 0x400)) & 0xf9ff];")

elseif(name STREQUAL "cia2.cpp")

mcume_replace(
    "        ret = (cpu.cia2.R[address] & 0x3f) | READ_CLK_DATA();"
    "        {\n          // Empty bus: CLK (bit 6) and DATA (bit 7) read high unless\n          // the C64 drives them low (output bits 4, 5).\n          uint8_t driven = cpu.cia2.R[0x00] & cpu.cia2.R[0x02];\n          // Bits 0-5: outputs read back, inputs read high (pull-ups).\n          ret = ((cpu.cia2.R[address] | ~cpu.cia2.R[0x02]) & 0x3f) | ((driven & 0x10) ? 0 : 0x40) |\n                ((driven & 0x20) ? 0 : 0x80);\n        }")

elseif(name STREQUAL "pla.cpp")

mcume_replace(
    "uint8_t r_sid(uint32_t address)\t\t{ return 0;}"
    "extern \"C\" uint8_t c64sid_read(uint8_t reg);\nuint8_t r_sid(uint32_t address)\t\t{ return c64sid_read(address & 0x1F);}")

mcume_replace(
    "void w_sid( uint32_t address, uint8_t value )\t{ }"
    "extern \"C\" void c64sid_write(uint8_t reg, uint8_t value);\nvoid w_sid( uint32_t address, uint8_t value )\t{ c64sid_write(address & 0x1F, value); }")

# Cartridge ROM through c64cart's bank pointers.
mcume_replace(
    "#include \"pla.h\"\n"
    "#include \"pla.h\"\n#include \"c64cart.h\"\n")
mcume_replace(
    "{ return cpu.cartrigeLO[address & 0x1fff]; }"
    "{ return c64cart_roml[address & 0x1fff]; }")
mcume_replace(
    "{ return cpu.cartrigeHI[address & 0x1fff]; }"
    "{ return c64cart_romh[address & 0x1fff]; }")

# I/O 1 and I/O 2: c64cart sees reads and writes. A write does not reach the RAM
# underneath, as on a C64: Lemmings keeps packed data there while it switches banks.
mcume_replace(
    "void w_cia2( uint32_t address, uint8_t value )\t{ cia2_write(address, value); }\n"
    "void w_cia2( uint32_t address, uint8_t value )\t{ cia2_write(address, value); }\nuint8_t r_io1(uint32_t address)\t{ c64cart_io1Read(address); return cpu.RAM[address]; }\nvoid w_io1( uint32_t address, uint8_t value )\t{ c64cart_io1Write(address, value); }\nvoid w_io2( uint32_t address, uint8_t value )\t{ if (c64cart_io2Ram) { c64cart_io2Ram[address & 0xFF] = value; return; } c64cart_io2Write(address, value); }\nuint8_t r_io2(uint32_t address)\t{ return c64cart_io2Ram ? c64cart_io2Ram[address & 0xFF] : cpu.RAM[address]; }\n")
mcume_replace(
    "r_cia1, r_cia2, r_ram,  r_ram,"
    "r_cia1, r_cia2, r_io1,  r_io2,")
mcume_replace(
    "r_cia1, r_cia2, r_nul/*?*/,  r_nul/*?*/,"
    "r_cia1, r_cia2, r_io1,  r_io2,")
mcume_replace(
    "w_cia1, w_cia2, w_ram,  w_ram,"
    "w_cia1, w_cia2, w_io1,  w_io2,")

# The 6510 port selects from the maps for the current cartridge lines.
mcume_replace(
    "void w_ramz( uint32_t address, uint8_t value )\t{ \n"
    "// The maps for each value of the 6510 port, for the current GAME and EXROM\n// lines: set by pla_setCartridgeLines, which resetPLA calls. Not\n// initialised, to keep them out of .data.\nstatic const rarray_t *plaReadMaps[8];\nstatic const warray_t *plaWriteMaps[8];\n\nvoid w_ramz( uint32_t address, uint8_t value )\t{ \n")
mcume_replace(
    "\t\tcpu.plamap_r = (rarray_t*)&PLA_READ[value];\n\t\tcpu.plamap_w = (warray_t*)&PLA_WRITE[value];\n"
    "\t\tcpu.plamap_r = (rarray_t*)plaReadMaps[value];\n\t\tcpu.plamap_w = (warray_t*)plaWriteMaps[value];\n")
mcume_replace(
    "void resetPLA(void) {"
    "// GAME and EXROM: 1 inactive, 0 active (pulled low by the cartridge).\n// 8 KB (EXROM): ROML at $8000 with LORAM and HIRAM set. 16 KB (both): ROMH\n// at $A000 with HIRAM, ROML at $8000 with LORAM and HIRAM, all RAM for port\n// values 0, 1 and 4. Ultimax (GAME): ROML, I/O, ROMH, whatever the port.\nextern \"C\" void pla_setCartridgeLines(int game, int exrom) {\n\tcpu._game = game ? 1 : 0;\n\tcpu._exrom = exrom ? 1 : 0;\n\tbool ultimax = cpu._exrom && !cpu._game;\n\tfor (int port = 0; port < 8; port++) {\n\t\tconst rarray_t *map = &PLA_READ[port];\n\t\tif (ultimax) {\n\t\t\tmap = &PLA_READ_CARTRIGE_01[port];\n\t\t} else if (!cpu._exrom && cpu._game) {\n\t\t\tif ((port & 3) == 3) map = &PLA_READ_CARTRIGE_10[port];\n\t\t} else if (!cpu._exrom) {\n\t\t\tif (port & 2) map = &PLA_READ_CARTRIGE_00[port];\n\t\t\telse if (port == 1) map = &PLA_READ[0];\n\t\t}\n\t\tplaReadMaps[port] = map;\n\t\tplaWriteMaps[port] = ultimax ? &PLA_WRITE[7] : &PLA_WRITE[port];\n\t}\n\tuint8_t port = cpu.RAM[1] & 0x07;\n\tcpu.plamap_r = (rarray_t*)plaReadMaps[port];\n\tcpu.plamap_w = (warray_t*)plaWriteMaps[port];\n}\n\nvoid resetPLA(void) {")
mcume_replace(
    "#if 1 //No Cartrige\n    cpu._game = 1;\n\tcpu._exrom = 1;\n#else //TODO...\n    cpu._game = 0;\n\tcpu._exrom = 0;\t\n#endif\t\n"
    "\tpla_setCartridgeLines(1, 1); // none: c64cart_reset attaches one\n")

else()
    message(FATAL_ERROR "patch_mcume: no fixes for ${name}")
endif()

file(WRITE "${MCUME_PATCHED}" "${source}")
