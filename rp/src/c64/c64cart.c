/**
 * File: c64cart.c
 * Description: The C64's expansion port: a cartridge from a CRT file, its
 * ROM in flash (see c64cart.h).
 * License: GPL v3
 *
 * Flash layout: the ROM goes into 8 KB slots from the first flash sector
 * after the code (__c64cart_data_start, so the room depends on the size of
 * the build) up to the descriptor sector (memmap_rp.ld). A cartridge's
 * banks are split into 8 KB halves, ROML and ROMH, and the descriptor maps
 * each half to a slot. Slot 0 stays erased ($FF): every half without a
 * chip, or with a blank one, points there, so only chips with contents
 * take room. A chip smaller than 8 KB is repeated to fill its slot, as the
 * address lines it does not decode would. The descriptor is written last,
 * after the ROM, so a write that did not finish is never mistaken for a
 * cartridge; it records where the slots start, so a build of another size
 * writes the cartridge again.
 */

#include "c64cart.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "c64drive.h"
#include "ff.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "pico/stdlib.h"

// pla.cpp (patched): switch the C64's memory maps to these cartridge line
// levels (0 = active), now and at every write to the 6510 port.
void pla_setCartridgeLines(int game, int exrom);

extern uint8_t __c64cart_data_start[];
extern uint8_t __c64cart_data_end[];
extern uint8_t __c64cart_descriptor[];

#define DESCRIPTOR_SIZE FLASH_SECTOR_SIZE
#define ERASE_CHUNK (64u * 1024u)  // erased with interrupts off, one at a time
#define BANK_SIZE 0x2000u          // one half (ROML or ROMH) and one slot
#define MAX_HALVES 128             // 64 banks of ROML and ROMH
#define BLANK_SLOT 0
#define CRT_HEADER_MIN 0x40
#define CHIP_HEADER_SIZE 0x10
#define CHIP_TYPE_RAM 1
#define DESCRIPTOR_MAGIC 0x32545243u  // "CRT2"

#define DATA_START __c64cart_data_start
#define DATA_SIZE ((uint32_t)(__c64cart_data_end - __c64cart_data_start))

enum {
  TYPE_NORMAL = 0,
  TYPE_OCEAN = 5,
  TYPE_FUNPLAY = 7,
  TYPE_SUPERGAMES = 8,
  TYPE_C64GS = 15,
  TYPE_DINAMIC = 17,
  TYPE_MAGICDESK = 19,
  TYPE_EASYFLASH = 32,
};

// Which half a CRT's chip is: by load address in one 16 KB bank (normal
// cartridges), by bank number in 8 KB banks, or by bank number and load
// address in 16 KB banks (ROML, then ROMH).
typedef enum { LAYOUT_FIXED, LAYOUT_8K, LAYOUT_16K } Layout;

// The inserted cartridge, as stored in the descriptor sector. Zeroed before
// it is filled, so it compares with memcmp.
typedef struct {
  uint32_t magic;
  uint32_t fileSize;  // the CRT file's size and date: unchanged file, same
  uint16_t fileDate;  // ROM in flash
  uint16_t fileTime;
  uint16_t type;      // CRT hardware type
  uint8_t game;       // lines after a reset (1 = inactive)
  uint8_t exrom;
  uint8_t halvesPerBank;  // 2: ROML and ROMH per bank; 1: one 8 KB half
  uint8_t romhHalf;       // ROMH: the bank's second half (1) or its first
  uint16_t bankMask;
  uint32_t dataStart;  // where the slots began when the ROM was written
  uint16_t slotOf[MAX_HALVES];  // each half's slot (BLANK_SLOT: none)
  char name[64];
} Cartridge;

#define DESCRIPTOR_WRITE_SIZE (2 * FLASH_PAGE_SIZE)
static_assert(sizeof(Cartridge) <= DESCRIPTOR_WRITE_SIZE,
              "descriptor too large");

// Set by c64cart_reset before any map reads them. Not initialised, to keep
// them out of .data.
const uint8_t *c64cart_roml;
const uint8_t *c64cart_romh;
uint8_t *c64cart_io2Ram;

// EasyFlash's RAM at $DF00, apart from the C64's RAM under the I/O area,
// which games use for graphics. Cleared when the cartridge is inserted; a
// reset keeps it, as on the hardware.
static uint8_t easyFlashRam[256];

static Cartridge cart;
static bool inserted;
static uint8_t currentBank;    // for the dump
static bool superGamesLocked;  // bit 3 of $DF00 locks it until a reset
static uint8_t lastMode;       // for the dump: the last register value
static char errorText[41];

// ---------------------------------------------------------------------------
// Core 1: banks and lines
// ---------------------------------------------------------------------------

static const uint8_t *halfData(unsigned half) {
  return DATA_START + (uint32_t)cart.slotOf[half] * BANK_SIZE;
}

static void selectBank(unsigned bank) {
  bank &= cart.bankMask;
  currentBank = (uint8_t)bank;
  unsigned first = bank * cart.halvesPerBank;
  c64cart_roml = halfData(first);
  c64cart_romh = halfData(first + cart.romhHalf);
}

void c64cart_getDumpInfo(uint8_t *info) {
  memset(info, 0, 16);
  uint16_t type = inserted ? cart.type : 0xFFFF;
  info[0] = (uint8_t)type;
  info[1] = (uint8_t)(type >> 8);
  if (inserted) info[2] = currentBank;
  info[3] = lastMode;
}

void c64cart_reset(void) {
  lastMode = 0;
  c64cart_io2Ram = NULL;
  if (!inserted) return;  // resetPLA left the lines inactive
  if (cart.type == TYPE_EASYFLASH) c64cart_io2Ram = easyFlashRam;
  superGamesLocked = false;
  selectBank(0);
  pla_setCartridgeLines(cart.game, cart.exrom);
}

bool c64cart_transferState(C64StateIo io) {
  return io(&currentBank, sizeof(currentBank)) &&
         io(&superGamesLocked, sizeof(superGamesLocked)) &&
         io(&lastMode, sizeof(lastMode)) &&
         io(easyFlashRam, sizeof(easyFlashRam));
}

void c64cart_restoreState(void) {
  c64cart_io2Ram =
      (inserted && cart.type == TYPE_EASYFLASH) ? easyFlashRam : NULL;
  if (inserted) selectBank(currentBank);
}

void c64cart_io1Read(uint32_t address) {
  if (!inserted) return;
  switch (cart.type) {
    case TYPE_DINAMIC:  // reading $DE00 + n selects bank n
      selectBank(address & 0x0F);
      break;
    case TYPE_C64GS:  // reading selects bank 0
      selectBank(0);
      break;
    default:
      break;
  }
}

// EasyFlash $DE02: bit 2 M, bit 1 X (EXROM active), bit 0 G (GAME active,
// with M set). With M clear the boot jumper drives GAME: active, so X clear
// is Ultimax (the mode after a reset) and X set 16 KB. Bit 7 is the LED.
static void setEasyFlashMode(uint8_t value) {
  bool exromActive = (value & 0x02) != 0;
  bool gameActive = (value & 0x04) ? (value & 0x01) != 0 : true;
  pla_setCartridgeLines(gameActive ? 0 : 1, exromActive ? 0 : 1);
}

void c64cart_io1Write(uint32_t address, uint8_t value) {
  if (!inserted) return;
  if (cart.type != TYPE_EASYFLASH) lastMode = value;  // EasyFlash: $DE02 only
  switch (cart.type) {
    case TYPE_OCEAN:
      selectBank(value & 0x3F);
      break;
    case TYPE_FUNPLAY:  // bank bits 5-3 and 0; $86 switches the ROM off
      if (value == 0x86) {
        pla_setCartridgeLines(1, 1);
      } else {
        selectBank(((value >> 3) & 0x07) | ((value & 0x01) << 3));
        pla_setCartridgeLines(1, 0);
      }
      break;
    case TYPE_C64GS:  // writing $DE00 + n selects bank n
      selectBank(address & 0x3F);
      break;
    case TYPE_MAGICDESK:  // bit 7 switches the ROM off
      selectBank(value & 0x3F);
      pla_setCartridgeLines(1, (value & 0x80) ? 1 : 0);
      break;
    case TYPE_EASYFLASH:
      if ((address & 0x02) == 0) {  // $DE00: bank
        selectBank(value & 0x3F);
      } else {  // $DE02: mode
        lastMode = value;
        setEasyFlashMode(value);
      }
      break;
    default:
      break;
  }
}

void c64cart_io2Write(uint32_t address, uint8_t value) {
  (void)address;
  if (!inserted || cart.type != TYPE_SUPERGAMES || superGamesLocked) return;
  lastMode = value;
  // Bits 1-0 bank, bit 2 switches the ROM off, bit 3 locks the register.
  selectBank(value & 0x03);
  if (value & 0x04) {
    pla_setCartridgeLines(1, 1);
  } else {
    pla_setCartridgeLines(0, 0);
  }
  superGamesLocked = (value & 0x08) != 0;
}

// ---------------------------------------------------------------------------
// Core 0: insert and remove
// ---------------------------------------------------------------------------

void c64cart_remove(void) { inserted = false; }

const char *c64cart_insertedName(void) { return inserted ? cart.name : NULL; }

static uint32_t be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | p[3];
}

static uint16_t be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }

// The layout and the lines after a reset for a hardware type.
static bool setUpType(Cartridge *c, Layout *layout) {
  switch (c->type) {
    case TYPE_NORMAL:  // lines as the CRT header gives them
      *layout = LAYOUT_FIXED;
      c->halvesPerBank = 2;
      c->romhHalf = 1;
      return true;
    case TYPE_OCEAN:  // ROMH shows the ROML bank; lines set after the scan
      *layout = LAYOUT_8K;
      c->halvesPerBank = 1;
      c->romhHalf = 0;
      return true;
    case TYPE_FUNPLAY:
    case TYPE_C64GS:
    case TYPE_DINAMIC:
    case TYPE_MAGICDESK:  // 8 KB at $8000
      *layout = LAYOUT_8K;
      c->halvesPerBank = 1;
      c->romhHalf = 0;
      c->game = 1;
      c->exrom = 0;
      return true;
    case TYPE_EASYFLASH:  // ROML and ROMH banks; starts in Ultimax mode
      *layout = LAYOUT_16K;
      c->halvesPerBank = 2;
      c->romhHalf = 1;
      c->game = 0;
      c->exrom = 1;
      return true;
    case TYPE_SUPERGAMES:  // 16 KB at $8000
      *layout = LAYOUT_16K;
      c->halvesPerBank = 2;
      c->romhHalf = 1;
      c->game = 0;
      c->exrom = 0;
      return true;
    default:
      return false;
  }
}

// The first half a ROM chip fills, and how many (a 16 KB chip at $8000
// fills ROML and ROMH).
static bool chipHalves(Layout layout, unsigned bank, unsigned address,
                       unsigned size, unsigned *half, unsigned *halves) {
  if (size < FLASH_PAGE_SIZE || size > 2 * BANK_SIZE || (size & (size - 1))) {
    return false;
  }
  bool high = address == 0xA000 || address == 0xE000 || address == 0xF000;
  if (!high && address != 0x8000) return false;
  if (high && size > BANK_SIZE) return false;
  if (address == 0xF000 && size > 0x1000) return false;
  *half = 0;
  switch (layout) {
    case LAYOUT_FIXED:
      if (bank != 0) return false;
      *half = high ? 1 : 0;
      break;
    case LAYOUT_8K:
      if (size > BANK_SIZE) return false;
      *half = bank;
      break;
    case LAYOUT_16K:
      *half = bank * 2 + (high ? 1 : 0);
      break;
  }
  *halves = (size > BANK_SIZE) ? 2 : 1;
  return *half + *halves <= MAX_HALVES;
}

static uint32_t flashOffset(const uint8_t *address) {
  return (uint32_t)(uintptr_t)address - XIP_BASE;
}

// Core 1 is stopped; nothing on core 0 may run from flash meanwhile.
static void flashErase(const uint8_t *address, uint32_t size) {
  uint32_t irq = save_and_disable_interrupts();
  flash_range_erase(flashOffset(address), size);
  restore_interrupts(irq);
}

static void flashProgram(const uint8_t *address, const uint8_t *data,
                         uint32_t size) {
  uint32_t irq = save_and_disable_interrupts();
  flash_range_program(flashOffset(address), data, size);
  restore_interrupts(irq);
}

static bool isBlank(const uint8_t *data, unsigned size) {
  for (unsigned i = 0; i < size; i++) {
    if (data[i] != 0xFF) return false;
  }
  return true;
}

// Visit the CRT's ROM chips, reading each into scratch, and give each one
// with contents its slots, in file order, from slot 1 on: c->slotOf and
// *slots (the slots taken, BLANK_SLOT included) come out the same on every
// pass. With program true, write the chips to flash as well. Blank chips
// ($FF, as erased flash reads) take no slot: EasyFlash CRTs are often
// padded to 1 MB with them.
static const char *walkChips(FIL *file, FSIZE_t start, FSIZE_t fileSize,
                             Layout layout, bool program, uint8_t *scratch,
                             Cartridge *c, unsigned *maxBank,
                             unsigned *slots) {
  uint8_t chip[CHIP_HEADER_SIZE];
  unsigned chips = 0;
  unsigned slotCount = (unsigned)(DATA_SIZE / BANK_SIZE);
  memset(c->slotOf, 0, sizeof(c->slotOf));  // BLANK_SLOT
  *slots = BLANK_SLOT + 1;
  *maxBank = 0;
  FSIZE_t pos = start;
  while (pos + CHIP_HEADER_SIZE <= fileSize) {
    UINT got = 0;
    if (f_lseek(file, pos) != FR_OK ||
        f_read(file, chip, CHIP_HEADER_SIZE, &got) != FR_OK ||
        got != CHIP_HEADER_SIZE) {
      return "Cannot read the CRT file";
    }
    if (memcmp(chip, "CHIP", 4) != 0) return "Bad CHIP packet in CRT";
    uint32_t packetSize = be32(&chip[4]);
    unsigned type = be16(&chip[8]);
    unsigned bank = be16(&chip[10]);
    unsigned address = be16(&chip[12]);
    unsigned size = be16(&chip[14]);
    if (packetSize < CHIP_HEADER_SIZE + size ||
        pos + packetSize > fileSize) {
      return "Bad CHIP packet in CRT";
    }
    if (type != CHIP_TYPE_RAM) {
      unsigned half;
      unsigned halves;
      if (!chipHalves(layout, bank, address, size, &half, &halves)) {
        return "Unsupported ROM layout or size";
      }
      if (f_read(file, scratch, size, &got) != FR_OK || got != size) {
        return "Cannot read the CRT file";
      }
      if (bank > *maxBank) *maxBank = bank;
      chips++;
      if (!isBlank(scratch, size)) {
        if (*slots + halves > slotCount) {
          snprintf(errorText, sizeof(errorText), "Cartridge too large (%u KB free)",
                   (unsigned)((slotCount - 1) * BANK_SIZE / 1024));
          return errorText;
        }
        for (unsigned i = 0; i < halves; i++) {
          c->slotOf[half + i] = (uint16_t)(*slots + i);
        }
        if (program) {
          uint32_t fill = halves * BANK_SIZE;
          for (uint32_t at = size; at < fill; at += size) {
            memcpy(scratch + at, scratch, size);
          }
          flashProgram(DATA_START + *slots * BANK_SIZE, scratch, fill);
        }
        *slots += halves;
      }
    }
    pos += packetSize;
  }
  return chips ? NULL : "No ROM in the CRT file";
}

static const char *loadCartridge(FIL *file, const FILINFO *info,
                                 const char *name, uint8_t *scratch) {
  uint8_t *header = scratch;
  UINT got = 0;
  if (f_read(file, header, CRT_HEADER_MIN, &got) != FR_OK ||
      got != CRT_HEADER_MIN || memcmp(header, "C64 CARTRIDGE   ", 16) != 0) {
    return "Not a CRT file";
  }
  uint32_t headerSize = be32(&header[0x10]);
  if (headerSize < CRT_HEADER_MIN) headerSize = CRT_HEADER_MIN;

  Cartridge c;
  memset(&c, 0, sizeof(c));
  c.magic = DESCRIPTOR_MAGIC;
  c.fileSize = (uint32_t)info->fsize;
  c.fileDate = info->fdate;
  c.fileTime = info->ftime;
  c.type = be16(&header[0x16]);
  c.exrom = header[0x18] ? 1 : 0;
  c.game = header[0x19] ? 1 : 0;
  snprintf(c.name, sizeof(c.name), "%s", name);
  Layout layout;
  if (!setUpType(&c, &layout)) {
    snprintf(errorText, sizeof(errorText), "CRT type %u not supported",
             (unsigned)c.type);
    return errorText;
  }

  c.dataStart = (uint32_t)(uintptr_t)DATA_START;
  unsigned maxBank;
  unsigned slots;
  const char *error = walkChips(file, headerSize, info->fsize, layout, false,
                                scratch, &c, &maxBank, &slots);
  if (error) return error;
  unsigned banks = 1;
  while (banks <= maxBank) banks <<= 1;
  c.bankMask = (uint16_t)(banks - 1);
  if (c.type == TYPE_OCEAN) {
    // 512 KB Ocean cartridges run in 8 KB mode, the others in 16 KB mode.
    c.game = (banks == 64) ? 1 : 0;
    c.exrom = 0;
  }

  if (memcmp(__c64cart_descriptor, &c, sizeof(c)) != 0) {
    flashErase(__c64cart_descriptor, DESCRIPTOR_SIZE);
    uint32_t used = slots * BANK_SIZE;
    for (uint32_t at = 0; at < used; at += ERASE_CHUNK) {
      uint32_t chunk = used - at < ERASE_CHUNK ? used - at : ERASE_CHUNK;
      flashErase(DATA_START + at, chunk);
    }
    error = walkChips(file, headerSize, info->fsize, layout, true, scratch,
                      &c, &maxBank, &slots);
    if (error) return error;
    memset(scratch, 0xFF, DESCRIPTOR_WRITE_SIZE);
    memcpy(scratch, &c, sizeof(c));
    flashProgram(__c64cart_descriptor, scratch, DESCRIPTOR_WRITE_SIZE);
    if (memcmp(__c64cart_descriptor, &c, sizeof(c)) != 0) {
      return "Flash write failed";
    }
  }
  cart = c;
  return NULL;
}

const char *c64cart_insert(const char *name, uint8_t *scratch,
                           size_t scratchSize) {
  inserted = false;
  if (scratchSize < 2 * BANK_SIZE) return "No buffer for the CRT file";
  char path[300];
  snprintf(path, sizeof(path), "%s/%s", C64DRIVE_FOLDER, name);
  FILINFO info;
  FIL file;
  if (f_stat(path, &info) != FR_OK || f_open(&file, path, FA_READ) != FR_OK) {
    return "Cannot open the CRT file";
  }
  const char *error = loadCartridge(&file, &info, name, scratch);
  f_close(&file);
  if (error) return error;
  memset(easyFlashRam, 0, sizeof(easyFlashRam));
  inserted = true;
  return NULL;
}
