/**
 * File: emul.c
 * Author: Diego Parrilla Santamaría
 * Date: February 2025, February 2026
 * Copyright: 2025-2026 - GOODDATA LABS
 * Description: Template code for the core emulation
 */

#include "emul.h"

#include <malloc.h>
#include <stdint.h>
#include <stdlib.h>

// inclusw in the C file to avoid multiple definitions
#include "aconfig.h"
#include "c64drive.h"
#include "c64host.h"
#include "c64input.h"
#include "c64menu.h"
#include "c64roms.h"
#include "c64video.h"
#include "chandler.h"
#include "commemul.h"
#include "constants.h"
#include "debug.h"
#include "devdownload.h"  // Debug-only test download, driven over SWD
#include "devhooks.h"     // Debug-only SWD mailbox; include in this file only
#include "display.h"
#include "ff.h"
#include "gconfig.h"
#include "memfunc.h"
#include "network.h"
#include "hardware/clocks.h"
#include "pico/stdlib.h"
#include "reset.h"
#include "romemul.h"
#include "sdcard.h"
#include "select.h"
#include "target_firmware.h"  // Include the target firmware binary
#include "term.h"

#define SLEEP_LOOP_MS 100

// How long a sentinel command the ST must act on before this side moves on
// is held. The ST reads the sentinel once per pass of its menu loop (measured
// on an ST: within 42 ms); the hold is well over that.
#define SENTINEL_HOLD_MS 500

enum {
  APP_MODE_SETUP = 255  // Setup
};

// Command handlers
static void cmdMenu(const char *arg);
static void cmdClear(const char *arg);
static void cmdExit(const char *arg);
static void cmdFirmware(const char *arg);
static void cmdHelp(const char *arg);
static void cmdBooster(const char *arg);
static void cmdSettings(const char *arg);
static void cmdPrint(const char *arg);
static void cmdSave(const char *arg);
static void cmdErase(const char *arg);
static void cmdGet(const char *arg);
static void cmdPutInt(const char *arg);
static void cmdPutBool(const char *arg);
static void cmdPutString(const char *arg);
static void cmdC64(const char *arg);
static void cmdDisk(const char *arg);
static void emul_factoryReset(void);

// Command table
static const Command commands[] = {
    {"m", cmdMenu},
    {"h", cmdHelp},
    {"e", cmdExit},
    {"f", cmdFirmware},
    {"c", cmdC64},
    {"d", cmdDisk},
    {"x", cmdBooster},
    {"?", cmdHelp},
    {"s", cmdSettings},
    {"settings", cmdSettings},
    {"print", cmdPrint},
    {"save", cmdSave},
    {"erase", cmdErase},
    {"get", cmdGet},
    {"put_int", cmdPutInt},
    {"put_bool", cmdPutBool},
    {"put_str", cmdPutString},
};

// Number of commands in the table
static const size_t numCommands = sizeof(commands) / sizeof(commands[0]);

// Keep active loop or exit
static bool keepActive = true;
static bool menuScreenActive = false;
static absolute_time_t menuRefreshTime;

// Polling tick used as the network poll callback so command handling stays
// alive during multi-second WiFi operations.
#if defined(_DEBUG) && (_DEBUG != 0)
// Heap held on request by `swd.py app heap_hold`, to test running out of it.
typedef struct DevhooksHeldBlock {
  struct DevhooksHeldBlock *next;
} DevhooksHeldBlock;
static DevhooksHeldBlock *devhooksHeldHeap = NULL;

// App commands sent over SWD by tools/dev/swd.py (see emul.h).
static uint32_t emul_devhooksApp(uint16_t commandId, const uint16_t *payload,
                                 uint16_t payloadSize) {
  switch (commandId) {
    case DEVHOOKS_APP_HEAP_HOLD: {
      uint32_t kb = (payloadSize >= 2u) ? payload[0] : 0u;
      if (kb == 0u) {
        while (devhooksHeldHeap != NULL) {
          DevhooksHeldBlock *next = devhooksHeldHeap->next;
          free(devhooksHeldHeap);
          devhooksHeldHeap = next;
        }
        DPRINTF("devhooks: heap hold released\n");
        return 1;
      }
      DevhooksHeldBlock *block = malloc(sizeof(DevhooksHeldBlock) + kb * 1024u);
      if (block != NULL) {
        block->next = devhooksHeldHeap;
        devhooksHeldHeap = block;
      }
      DPRINTF("devhooks: holding %lu KB more heap: %s\n", (unsigned long)kb,
              (block != NULL) ? "ok" : "refused");
      return (block != NULL) ? 1u : 0u;
    }
    case DEVHOOKS_APP_DOWNLOAD:
      return devdownload_start();
    default:
      return 0;
  }
}
#endif

// Keep answering the ST for ms milliseconds, so a command in flight is not
// left without its answer while a sentinel command waits to be seen.
static void emul_serviceFor(uint32_t ms) {
  absolute_time_t until = make_timeout_time_ms(ms);
  while (absolute_time_diff_us(get_absolute_time(), until) > 0) {
    chandler_loop();
  }
}

static void __not_in_flash_func(emul_pollTick)(void) {
  chandler_loop();
  c64drive_poll();
  term_loop();
  select_poll();
}

#define MENU_REFRESH_TIME_MS 1000

// The diagnostic overlay on the C64 picture (keypad '(' on the ST), redrawn
// five times a second: frame count and 6510 state, the bytes at the PC, the
// slowest frame, the LOADs served, the interrupt state, and frames a second
// with core 1's load. Drawn from here, it shows even when core 1 has
// stopped; then the frame count stands still.
#define OVERLAY_REFRESH_MS 200

// Keypad ')' dumps the C64 to the SD card, Shift+F9 saves the game's state
// and Ctrl+F9 loads it; a line over the picture says how that went.
#define DUMP_PATH C64DRIVE_FOLDER "/c64dump.bin"
#define STATUS_MESSAGE_MS 2000
static char statusMessage[41];
static absolute_time_t statusMessageUntil;

static void emul_showStatus(const char *text) {
  snprintf(statusMessage, sizeof(statusMessage), "%.40s", text);
  statusMessageUntil = make_timeout_time_ms(STATUS_MESSAGE_MS);
}

static void emul_serviceRequests(void) {
  if (c64input_dumpRequested) {
    c64input_dumpRequested = false;
    bool ok = c64host_writeDump(DUMP_PATH);
    emul_showStatus(ok ? "Dump saved: " DUMP_PATH : "Dump FAILED: " DUMP_PATH);
  }
  if (c64input_saveRequested) {
    c64input_saveRequested = false;
    if (!c64menu_isOpen()) emul_showStatus(c64menu_saveState());
  }
  if (c64input_loadRequested) {
    c64input_loadRequested = false;
    if (!c64menu_isOpen()) emul_showStatus(c64menu_loadState());
  }
  const char *menuStatus = c64menu_takeStatus();
  if (menuStatus != NULL) emul_showStatus(menuStatus);
  const char *inputStatus = c64input_takeStatus();
  if (inputStatus != NULL) emul_showStatus(inputStatus);
}

#if defined(C64_PROFILE) && (C64_PROFILE != 0)
// Core 1's time per frame in ms: the 6510, the CIAs, the VIC with the SID
// (what is left), and the hand-over of the lines to core 0. A function of
// its own: inside emul_updateOverlay its constants end up out of reach.
static void __attribute__((noinline))
overlayTimesRow(const C64HostStats *st, char *row, size_t size) {
  uint32_t rest = st->busyWindowUs - st->cpuWindowUs - st->ciaWindowUs -
                  st->videoWindowUs;
  const uint32_t tenthMs = 100u * C64HOST_WINDOW_FRAMES;
  uint32_t t[4] = {st->cpuWindowUs / tenthMs, st->ciaWindowUs / tenthMs,
                   rest / tenthMs, st->videoWindowUs / tenthMs};
  snprintf(row, size, "MS 6510 %lu.%lu CIA %lu.%lu VIC %lu.%lu OUT %lu.%lu",
           (unsigned long)(t[0] / 10), (unsigned long)(t[0] % 10),
           (unsigned long)(t[1] / 10), (unsigned long)(t[1] % 10),
           (unsigned long)(t[2] / 10), (unsigned long)(t[2] % 10),
           (unsigned long)(t[3] / 10), (unsigned long)(t[3] % 10));
}
#endif

// The ST copies the picture from the top once it has changed screens, and the
// C64's next frame is written over it meanwhile. Started this long after the
// ST, the new frame's lines stay behind the ST's copy, and ahead of its next
// one.
#define ST_TO_FRAME_US 13000
#define ST_PICTURE_US 20000           // about: 19,979 or 20,005 by its crystal
#define ST_FOLLOW_MAX_US 150          // at most, a frame: 0.75 % of the speed
#define ST_MARK_TIMEOUT_US 200000

// Keep the C64's frames at that distance from the ST's pictures, by making
// them a little shorter or longer. Without the ST's marks (60 Hz, or the
// viewer not running) the C64 has its own rate.
static void __noinline emul_followStPicture(void) {
  static uint32_t lastMarkUs;
  uint32_t markUs;
  if (!chandler_consumeStFrame(&markUs)) {
    if (time_us_32() - lastMarkUs > ST_MARK_TIMEOUT_US) {
      c64host_frameUs = C64HOST_FRAME_US;
    }
    return;
  }
  lastMarkUs = markUs;
  // How much too late the next frame starts, from half a picture too early
  // to half a picture too late.
  int32_t late = (int32_t)(c64host_nextFrameUs - markUs) - ST_TO_FRAME_US;
  late %= ST_PICTURE_US;
  if (late > ST_PICTURE_US / 2) late -= ST_PICTURE_US;
  if (late < -ST_PICTURE_US / 2) late += ST_PICTURE_US;
  int32_t step = late / 8;
  if (step > ST_FOLLOW_MAX_US) step = ST_FOLLOW_MAX_US;
  if (step < -ST_FOLLOW_MAX_US) step = -ST_FOLLOW_MAX_US;
  c64host_frameUs = (uint32_t)(C64HOST_FRAME_US - step);
}

static void emul_updateOverlay(void) {
  static bool shown = false;
  static absolute_time_t next;
  bool message =
      statusMessage[0] != '\0' &&
      absolute_time_diff_us(get_absolute_time(), statusMessageUntil) > 0;
  if (!message) statusMessage[0] = '\0';
  if ((!c64input_overlayOn && !message) || c64menu_isOpen()) {
    if (shown) {
      if (!c64menu_isOpen()) c64video_setText(NULL, 0, -1);
      shown = false;
    }
    return;
  }
  if (shown && absolute_time_diff_us(get_absolute_time(), next) > 0) return;
  next = make_timeout_time_ms(OVERLAY_REFRESH_MS);
  C64HostStats st;
  c64host_getStats(&st);
  unsigned loads;
  int lastLoad;
  c64drive_getLoadStats(&loads, &lastLoad);
  char row0[41];
  char row1[41];
  char row2[41];
  char row3[41];
  snprintf(row0, sizeof(row0), "F%08lu PC%04X A%02X X%02X Y%02X S%02X",
           (unsigned long)st.frames, st.pc, st.a, st.x, st.y, st.sp);
  snprintf(row1, sizeof(row1), "OP %02X %02X %02X WORST%6luUS LOAD%u R%d",
           st.code[0], st.code[1], st.code[2], (unsigned long)st.worstFrameUs,
           loads, lastLoad);
  // I: 6510 IRQs masked; V: VIC flags/mask; C: CIA1 flags/mask; T: CIA1
  // timer A control; R: raster line / raster IRQ line.
  snprintf(row2, sizeof(row2), "I%d V%02X/%02X C%02X/%02X T%02X R%03u/%03u",
           st.irqDisabled ? 1 : 0, st.vicIrq, st.vicMask, st.ciaIrq,
           st.ciaMask, st.ciaCra, st.rasterLine, st.rasterIrqLine);
  // Frames a second and core 1's load over the last window, as the setup
  // menu's C shows them; that menu cannot be reached in turbo, since SELECT
  // restarts the app.
  uint32_t fps10 = st.lastWindowUs
                       ? (uint32_t)(C64HOST_WINDOW_FRAMES * 10000000ULL /
                                    st.lastWindowUs)
                       : 0;
  uint32_t load = st.lastWindowUs ? (uint32_t)((uint64_t)st.busyWindowUs *
                                               100 / st.lastWindowUs)
                                  : 0;
  snprintf(row3, sizeof(row3), "FPS %lu.%lu CPU %lu%%%s",
           (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10),
           (unsigned long)load, c64host_isTurbo() ? " TURBO" : "");
#if defined(C64_PROFILE) && (C64_PROFILE != 0)
  char row4[41];
  overlayTimesRow(&st, row4, sizeof(row4));
  const char *const rows[] = {row0, row1, row2, row3, row4, statusMessage};
#else
  const char *const rows[] = {row0, row1, row2, row3, statusMessage};
#endif
  const int count = (int)(sizeof(rows) / sizeof(rows[0])) - 1;
  if (!c64input_overlayOn) {
    c64video_setText(&rows[count], 1, -1);  // just the message
  } else {
    c64video_setText(rows, message ? count + 1 : count, -1);
  }
  shown = true;
}

// Should we reset the device, or jump to the booster app?
// By default, we reset the device.
static bool resetDeviceAtBoot = true;

static void showTitle() {
  // The running clock and voltage, so it is obvious which build is on the
  // device while the clock is being qualified.
  char title[TERM_SCREEN_SIZE_X + 8];
  snprintf(title, sizeof(title), "\x1B" "E" "C64 - %s - %lu MHz %s\n",
           RELEASE_VERSION, (unsigned long)(clock_get_hz(clk_sys) / 1000000),
           VOLTAGE_VALUES[RP2040_VOLTAGE]);
  term_printString(title);
}

// What the ST told this RP at its boot: its hello, then its machine (the _MCH
// cookie, shared variable 0) and its TOS (shared variable 1).
static void atariLine(char *line, size_t size) {
  if (!chandler_stPresent()) {
    snprintf(line, size, "Atari     : no hello yet (reset the ST)");
    return;
  }
  uint32_t machine = 0;
  uint32_t versions = 0;
  GET_SHARED_VAR(CHANDLER_HARDWARE_TYPE, &machine,
                 (uint32_t)&__rom_in_ram_start__,
                 CHANDLER_SHARED_VARIABLES_OFFSET);
  GET_SHARED_VAR(CHANDLER_SVERSION, &versions, (uint32_t)&__rom_in_ram_start__,
                 CHANDLER_SHARED_VARIABLES_OFFSET);
  const char *name = NULL;
  switch (machine) {
    case 0x00000000:
      name = "ST";
      break;
    case 0x00010000:
      name = "STE";
      break;
    case 0x00010001:
      name = "ST Book";
      break;
    case 0x00010010:
      name = "Mega STE";
      break;
    case 0x00020000:
      name = "TT";
      break;
    case 0x00030000:
      name = "Falcon";
      break;
    default:
      break;
  }
  uint32_t tos = versions >> 16;
  if (name != NULL) {
    snprintf(line, size, "Atari     : %s, TOS %lx.%02lx", name,
             (unsigned long)(tos >> 8), (unsigned long)(tos & 0xFF));
  } else {
    snprintf(line, size, "Atari     : _MCH %08lx, TOS %lx.%02lx",
             (unsigned long)machine, (unsigned long)(tos >> 8),
             (unsigned long)(tos & 0xFF));
  }
}
static char atariLineShown[TERM_SCREEN_SIZE_X] = {0};

// Whether the C64 runs: false without usable ROMs (c64roms_status says why).
static bool c64Running = false;

// [F]irmware before the ST's hello resets the ST and launches when it has
// published its machine and TOS, if that happens within this time.
#define LAUNCH_AFTER_BOOT_MS 15000
static bool launchAfterBoot = false;
static absolute_time_t launchAfterBootUntil;

static void menu(void) {
  menuScreenActive = true;
  showTitle();
  // At most 24 rows: a menu that scrolls moves the SELECT and SD card lines
  // away from the rows term_refreshMenuLiveInfo rewrites, so they show
  // twice. A line of all 40 columns takes two rows (the cursor wraps, then
  // the newline).
  term_printString("\n");
  term_printString("[S]ettings | [F]irmware | [C]64 status\n");
  term_printString("[E]xit desktop | [X] Booster | [D]isk\n");
  term_printString("\n");
  atariLine(atariLineShown, sizeof(atariLineShown));
  term_printString(atariLineShown);
  term_printString("\n");
  char romLine[TERM_SCREEN_SIZE_X + 2];
  snprintf(romLine, sizeof(romLine), "C64 ROMs  : %s\n", c64roms_status());
  term_printString(romLine);

  // SELECT and the SD card
  term_printDeviceInfo();

  term_printString("\n");
  term_printString("Select an option: ");
  term_markMenuPromptCursor();
  menuRefreshTime = make_timeout_time_ms(MENU_REFRESH_TIME_MS);
}

// Command handlers
void cmdMenu(const char *arg) { menu(); }

// The C64 speed test: raw speed of the emulator core on core 1, and its text
// screen, to show that it booted. Enter 'c' again to refresh, 'm' for the menu.
void cmdC64(const char *arg) {
  (void)arg;
  menuScreenActive = false;
  C64HostStats st;
  c64host_getStats(&st);
  char line[TERM_SCREEN_SIZE_X + 8];
  showTitle();
  if (!st.running) {
    term_printString("C64 core not running.\n");
    return;
  }
  // fps x10 over the last window of C64HOST_WINDOW_FRAMES frames.
  uint32_t fps10 = st.lastWindowUs
                       ? (uint32_t)(C64HOST_WINDOW_FRAMES * 10000000ULL /
                                    st.lastWindowUs)
                       : 0;
  snprintf(line, sizeof(line), "ROMs %s, %lu frames\n",
           st.romsInRam ? "RAM" : "flash", (unsigned long)st.frames);
  term_printString(line);
  const char *disk = c64drive_mountedName();
  snprintf(line, sizeof(line), "Drive 8: %.30s\n", disk ? disk : "empty");
  term_printString(line);
  // Where the 6510 is (RAM at PC; under ROM the CPU sees the ROM instead).
  snprintf(line, sizeof(line),
           "PC %04X A%02X X%02X Y%02X S%02X  %02X %02X %02X\n", st.pc, st.a,
           st.x, st.y, st.sp, st.code[0], st.code[1], st.code[2]);
  term_printString(line);
  // Core 1's load: the share of the window it emulated (in turbo too), and
  // the longest frame so far against the 19,950 us a frame may take.
  uint32_t busyPerFrame = st.busyWindowUs / C64HOST_WINDOW_FRAMES;
  snprintf(line, sizeof(line), "fps %lu.%lu  load %lu%%  worst %lu%%\n",
           (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10),
           (unsigned long)(st.lastWindowUs ? (uint64_t)st.busyWindowUs * 100 /
                                                st.lastWindowUs
                                          : 0),
           (unsigned long)(st.worstFrameUs * 100 / C64HOST_FRAME_US));
  term_printString(line);
  snprintf(line, sizeof(line), "busy %lu us/f (worst %lu), video %lu\n",
           (unsigned long)busyPerFrame, (unsigned long)st.worstFrameUs,
           (unsigned long)(st.videoWindowUs / C64HOST_WINDOW_FRAMES));
  term_printString(line);
  // The heap: what is allocated now, the most sbrk has handed out so far
  // (malloc never gives it back), and all there is up to the capture ring.
  extern char __end__, __StackLimit;
  struct mallinfo heap = mallinfo();
  snprintf(line, sizeof(line), "heap %lu peak %lu of %lu\n",
           (unsigned long)heap.uordblks, (unsigned long)heap.arena,
           (unsigned long)(&__StackLimit - &__end__));
  term_printString(line);
  // The upper part of the C64 screen, where READY. appears after the boot.
  for (int row = 0; row < 12; row++) {
    char text[41];
    c64host_getScreenRow(row, text);
    text[39] = '\0';  // keep the terminal from wrapping
    snprintf(line, sizeof(line), "%s\n", text);
    term_printString(line);
  }
  term_printString("[C] refresh  [M] menu\n");
}

// Drive 8: "d" lists the disk images (.d64, .d81) in C64DRIVE_FOLDER, "d <n>" mounts the
// n-th of them.
#define DISK_LIST_MAX 16

void cmdDisk(const char *arg) {
  menuScreenActive = false;
  char name[64];
  char line[TERM_SCREEN_SIZE_X + 8];
  showTitle();
  if (arg != NULL && arg[0] != '\0') {
    int number = atoi(arg);
    if (number >= 1 && c64drive_findImage(number - 1, name, sizeof(name)) &&
        c64drive_mount(name)) {
      snprintf(line, sizeof(line), "Drive 8: %.30s\n", name);
    } else {
      snprintf(line, sizeof(line), "Cannot mount image %d.\n", number);
    }
    term_printString(line);
    term_printString("[D] list  [M] menu\n");
    return;
  }
  const char *disk = c64drive_mountedName();
  snprintf(line, sizeof(line), "Drive 8: %.30s\n\n", disk ? disk : "empty");
  term_printString(line);
  int count = 0;
  while (count < DISK_LIST_MAX &&
         c64drive_findImage(count, name, sizeof(name))) {
    snprintf(line, sizeof(line), "%2d %.36s\n", count + 1, name);
    term_printString(line);
    count++;
  }
  if (count == 0) {
    term_printString("No disk images in " C64DRIVE_FOLDER ".\n");
  }
  term_printString("\nD <number> mounts  [M] menu\n");
}

void cmdHelp(const char *arg) {
  menuScreenActive = false;
  // term_printString("\x1B" "E" "Available commands:\n");
  term_printString("Available commands:\n");
  term_printString(" General:\n");
  term_printString("  clear   - Clear the terminal screen\n");
  term_printString("  exit    - Exit the terminal\n");
  term_printString("  f       - Launch user firmware on the Atari ST\n");
  term_printString("  help    - Show available commands\n");
}

void cmdClear(const char *arg) {
  menuScreenActive = false;
  term_clearScreen();
}

void cmdExit(const char *arg) {
  menuScreenActive = false;
  term_printString("Exiting terminal...\n");
  // Send continue to desktop command
  SEND_COMMAND_TO_DISPLAY(DISPLAY_COMMAND_CONTINUE);
}

void cmdFirmware(const char *arg) {
  if (!c64Running) {
    term_printString("\nNo C64 ROMs. Copy basic.bin, kernal.bin\n"
                     "and chargen.bin to " C64ROMS_FOLDER "\n"
                     "and press SELECT to restart.\n");
    return;
  }
  if (!chandler_stPresent()) {
    // The user firmware relies on what the ST publishes at boot (the machine
    // type, for a Mega STE's cache), and this RP has not heard it since its
    // own restart: the menu on the ST is still drawn by an earlier boot's
    // loop. Reset the ST; the main loop launches once it has published.
    term_printString("\nResetting the Atari ST, the C64\n"
                     "starts after its boot...\n");
    launchAfterBoot = true;
    launchAfterBootUntil = make_timeout_time_ms(LAUNCH_AFTER_BOOT_MS);
    SEND_COMMAND_TO_DISPLAY(DISPLAY_COMMAND_RESET);
    emul_serviceFor(SENTINEL_HOLD_MS);
    // A level, not a queue: clear it, or the booted ST resets again.
    SEND_COMMAND_TO_DISPLAY(DISPLAY_COMMAND_NOP);
    return;
  }
  menuScreenActive = false;
  term_printString("Launching user firmware on the Atari ST...\n");
  // Write CMD_START into the cartridge sentinel slot. The m68k's
  // check_commands macro polls the slot every vsync; on CMD_START it
  // beq's into rom_function, which jmp's to USERFW (target/atarist/src/
  // userfw.s). The default userfw demo prints
  // "Example firmware load..." via Cconws and returns.
  SEND_COMMAND_TO_DISPLAY(DISPLAY_COMMAND_START);
}

void cmdBooster(const char *arg) {
  menuScreenActive = false;
  term_printString("Launching Booster app...\n");
  term_printString("The computer will boot shortly...\n\n");
  term_printString("If it doesn't boot, power it on and off.\n");
  resetDeviceAtBoot = false;  // Jump to the booster app
  keepActive = false;         // Exit the active loop
}

// SELECT held 10 s: erase the global settings and restart. Core 1 must not
// run from flash while the settings sector is erased.
static void emul_factoryReset(void) {
  c64host_stop();
  reset_deviceAndEraseFlash();
}

void cmdSettings(const char *arg) {
  menuScreenActive = false;
  term_cmdSettings(arg);
}

void cmdPrint(const char *arg) {
  menuScreenActive = false;
  term_cmdPrint(arg);
}

void cmdSave(const char *arg) {
  menuScreenActive = false;
  c64host_stop();  // flash write: core 1 must not run from flash
  term_cmdSave(arg);
}

void cmdErase(const char *arg) {
  menuScreenActive = false;
  c64host_stop();  // flash write: core 1 must not run from flash
  term_cmdErase(arg);
}

void cmdGet(const char *arg) {
  menuScreenActive = false;
  term_cmdGet(arg);
}

void cmdPutInt(const char *arg) {
  menuScreenActive = false;
  term_cmdPutInt(arg);
}

void cmdPutBool(const char *arg) {
  menuScreenActive = false;
  term_cmdPutBool(arg);
}

void cmdPutString(const char *arg) {
  menuScreenActive = false;
  term_cmdPutString(arg);
}

// This section contains the functions that are called from the main loop

static bool getKeepActive() { return keepActive; }

static bool getResetDevice() { return resetDeviceAtBoot; }

static void preinit() {
  // Initialize the terminal
  term_init();

  // Clear the screen
  term_clearScreen();

  // Show the title
  showTitle();
  term_printString("\n\n");
  term_printString("Starting... please wait...\n");

  display_refresh();
}

void failure(const char *message) {
  // Initialize the terminal
  term_init();

  // Clear the screen
  term_clearScreen();

  // Show the title
  showTitle();
  term_printString("\n\n");
  term_printString(message);

  display_refresh();
}

static void init(void) {
  // Set the command table
  term_setCommands(commands, numCommands);

  // Clear the screen
  term_clearScreen();

  // Display the menu
  menu();

  // Example 1: Move the cursor up one line.
  // VT52 sequence: ESC A (moves cursor up)
  // The escape sequence "\x1BA" will move the cursor up one line.
  // term_printString("\x1B" "A");
  // After moving up, print text that overwrites part of the previous line.
  // term_printString("Line 2 (modified by ESC A)\n");

  // Example 2: Move the cursor right one character.
  // VT52 sequence: ESC C (moves cursor right)
  // term_printString("\x1B" "C");
  // term_printString(" <-- Moved right with ESC C\n");

  // Example 3: Direct cursor addressing.
  // VT52 direct addressing uses ESC Y <row> <col>, where:
  //   row_char = row + 0x20, col_char = col + 0x20.
  // For instance, to move the cursor to row 0, column 10:
  //   row: 0 -> 0x20 (' ')
  //   col: 10 -> 0x20 + 10 = 0x2A ('*')
  // term_printString("\x1B" "Y" "\x20" "\x2A");
  // term_printString("Text at row 0, column 10 via ESC Y\n");

  // term_printString("\x1B" "Y" "\x2A" "\x20");

  display_refresh();
}

void emul_start() {
  // The anatomy of an app or microfirmware is as follows:
  // - The driver code running in the remote device (the computer)
  // - the driver code running in the host device (the rp2040/rp2350)
  //
  // The driver code running in the remote device is responsible for:
  // 1. Perform the emulation of the device (ex: a ROM cartridge)
  // 2. Handle the communication with the host device
  // 3. Handle the configuration of the driver (ex: the ROM file to load)
  // 4. Handle the communication with the user (ex: the terminal)
  //
  // The driver code running in the host device is responsible for:
  // 1. Handle the communication with the remote device
  // 2. Handle the configuration of the driver (ex: the ROM file to load)
  // 3. Handle the communication with the user (ex: the terminal)
  //
  // Hence, we effectively have two drivers running in two different devices
  // with different architectures and capabilities.
  //
  // Please read the documentation to learn to use the communication protocol
  // between the two devices in the tprotocol.h file.
  //

  // 1. Check if the host device must be initialized to perform the emulation
  //    of the device, or start in setup/configuration mode
  SettingsConfigEntry *appMode =
      settings_find_entry(aconfig_getContext(), ACONFIG_PARAM_MODE);
  int appModeValue = APP_MODE_SETUP;  // Setup menu
  if (appMode == NULL) {
    DPRINTF(
        "APP_MODE_SETUP not found in the configuration. Using default value\n");
  } else {
    appModeValue = atoi(appMode->value);
    DPRINTF("Start emulation in mode: %i\n", appModeValue);
  }

  // 2. Initialiaze the normal operation of the app, unless the configuration
  // option says to start the config app Or a SELECT button is (or was) pressed
  // to start the configuration section of the app

  // In this example, the flow will always start the configuration app first
  // The ROM Emulator app for example will check here if the start directly
  // in emulation mode is needed or not

  // 3. If we are here, it means the app is not in emulation mode, but in
  // setup/configuration mode

  // As a rule of thumb, the remote device (the computer) driver code must
  // be copied to the RAM of the host device where the emulation will take
  // place.
  // The code is stored as an array in the target_firmware.h file
  //
  // Copy the terminal firmware to RAM
  COPY_FIRMWARE_TO_RAM((uint16_t *)target_firmware, target_firmware_length);
#if defined(_DEBUG) && (_DEBUG != 0)
  // The ST must see exactly the generated image.
  if (memcmp((const void *)&__rom_in_ram_start__, target_firmware,
             (size_t)target_firmware_length * sizeof(uint16_t)) != 0) {
    DPRINTF("ERROR: cartridge image in RAM does not match target_firmware\n");
  } else {
    DPRINTF("Cartridge image in RAM verified (%u words)\n",
            (unsigned)target_firmware_length);
  }
  // Nothing from a previous run may survive past the end of the image.
  {
    const uint8_t *window = (const uint8_t *)&__rom_in_ram_start__;
    size_t used = (size_t)target_firmware_length * sizeof(uint16_t);
    size_t leftovers = 0;
    for (size_t i = used; i < ROM_SIZE_BYTES * ROM_BANKS; i++) {
      if (window[i] != 0) leftovers++;
    }
    DPRINTF("Cartridge window after the image: %u non-zero bytes\n",
            (unsigned)leftovers);
  }
#endif

  // A new boot number, before the ST can read the window: a C64 viewer left
  // running on the ST sees it change and resets the ST into the menu.
  c64menu_publishBootId();

  // Initialize the cartridge ROM4 read engine. ROM4 reads are served entirely
  // by chained DMAs feeding the PIO TX FIFO — no CPU/IRQ involvement.
  // Without this engine the cartridge image is unreadable from the m68k,
  // so a failure here is fatal: panic instead of stumbling on with a half-
  // configured PIO/DMA setup.
  if (init_romemul(false) < 0) {
    panic("init_romemul failed: PIO/DMA claim or program load returned <0");
  }

  // Bring up the ROM3 command capture (PIO + DMA ring on GPIO 26) and the
  // command handler that polls the ring, parses the protocol, and dispatches
  // each command to the registered callbacks. commemul is similarly load-
  // bearing — without it the m68k can issue commands but the RP never sees
  // them, so any non-OK return is fatal.
  if (commemul_init() < 0) {
    panic("commemul_init failed: PIO/DMA claim or program load returned <0");
  }
  chandler_init();
  chandler_addCB(term_command_cb);
  c64input_init();

  // After this point, the remote computer can execute the code

  // 4. During the setup/configuration mode, the driver code must interact
  // with the user to configure the device. To simplify the process, the
  // terminal emulator is used to interact with the user.
  // The terminal emulator is a simple text-based interface that allows the
  // user to configure the device using text commands.
  // If you want to use a custom app in the remote computer, you can do it.
  // But it's easier to debug and code in the rp2040

  // Initialize the display
  display_setupU8g2();

  // Configure the SELECT button before anything slow (the SD card, the
  // network), so a press is seen from here on; its edge interrupt catches one
  // made while a wait cannot poll. A short press restarts the RP. A press held
  // for SELECT_LONG_RESET is a factory reset: the global settings are erased
  // and the RP restarts into Booster, which then clears every app's settings.
  select_configure();
  select_setResetCallback(reset_device);
  select_setLongResetCallback(emul_factoryReset);

  // 5. Init the sd card
  // Most of the apps or microfirmwares will need to read and write files
  // to the SD card. The SD card is used to store the ROM, floppies, even
  // full hard disk files, configuration files, and other data.
  // The SD card is initialized here. If the SD card is not present, the
  // app continues and reports SD status in the terminal menu.
  // Each app or microfirmware must have a folder in the SD card where the
  // files are stored. The folder name is defined in the configuration.
  // If there is no folder in the micro SD card, the app will create it.

  // Static, not on the stack: FatFs keeps a pointer to it while the card is
  // mounted, and it would take a quarter of core 0's stack.
  static FATFS fsys;
  SettingsConfigEntry *folder =
      settings_find_entry(aconfig_getContext(), ACONFIG_PARAM_FOLDER);
  char *folderName = C64DRIVE_FOLDER;
  if (folder == NULL) {
    DPRINTF("FOLDER not found in the configuration. Using default value\n");
  } else {
    DPRINTF("FOLDER: %s\n", folder->value);
    folderName = folder->value;
  }
  int sdcardErr = sdcard_initFilesystem(&fsys, folderName);
  if (sdcardErr != SDCARD_INIT_OK) {
    DPRINTF("SD card unavailable (error %i). Continuing without SD.\n",
            sdcardErr);
  } else {
    DPRINTF("SD card found & initialized\n");
    // The disk images and the ROMs live here whatever FOLDER says, so a new
    // card gets both folders on the first start.
    sdcard_ensureFolder(C64DRIVE_FOLDER);
    sdcard_ensureFolder(C64ROMS_FOLDER);
  }

  // Initialize the display again (in case the terminal emulator changed it)
  display_setupU8g2();

  // Pre-init the stuff
  // In this example it only prints the please wait message, but can be used as
  // a place to put other code that needs to be run before the network is
  // initialized
  preinit();

  // 6. Init the network, if needed
  // It's always a good idea to wait for the network to be ready
  // Get the WiFi mode from the settings
  // If you are developing code that does not use the network, you can
  // comment this section
  // It's important to note that the network parameters are taken from the
  // global configuration of the Booster app. The network parameters are
  // ready only for the microfirmware apps.
  SettingsConfigEntry *wifiMode =
      settings_find_entry(gconfig_getContext(), PARAM_WIFI_MODE);
  wifi_mode_t wifiModeValue = WIFI_MODE_STA;
#if defined(C64_NO_WIFI) && (C64_NO_WIFI != 0)
  // The C64 emulator leaves Wi-Fi off: no RAM for lwIP's buffers, and no
  // network traffic competing with the emulator for the flash cache.
  wifiMode = NULL;
#endif
  if (wifiMode == NULL) {
    DPRINTF("No WiFi mode found in the settings. No initializing.\n");
  } else {
    wifiModeValue = (wifi_mode_t)atoi(wifiMode->value);
    if (wifiModeValue != WIFI_MODE_AP) {
      DPRINTF("WiFi mode is STA\n");
      wifiModeValue = WIFI_MODE_STA;
      int err = network_wifiInit(wifiModeValue);
      if (err != 0) {
        DPRINTF("Error initializing the network: %i. No initializing.\n", err);
      } else {
        // Drain commands and run the terminal loop during WiFi polling so
        // commands sent during the (potentially multi-second) connect don't
        // pile up in the ROM3 ring.
        network_setPollingCallback(emul_pollTick);
        // Connect to the WiFi network
        int maxAttempts = 3;  // or any other number defined elsewhere
        int attempt = 0;
        err = NETWORK_WIFI_STA_CONN_ERR_TIMEOUT;

        while ((attempt < maxAttempts) &&
               (err == NETWORK_WIFI_STA_CONN_ERR_TIMEOUT)) {
          err = network_wifiStaConnect();
          attempt++;

          if ((err > 0) && (err < NETWORK_WIFI_STA_CONN_ERR_TIMEOUT)) {
            DPRINTF("Error connecting to the WiFi network: %i\n", err);
          }
        }

        if (err == NETWORK_WIFI_STA_CONN_ERR_TIMEOUT) {
          DPRINTF("Timeout connecting to the WiFi network after %d attempts\n",
                  maxAttempts);
          // Optionally, return an error code here.
        }
        network_setPollingCallback(NULL);
      }
    } else {
      DPRINTF("WiFi mode is AP. No initializing.\n");
    }
  }

  // Start the C64 core on core 1, if the SD card or the flash has its ROMs.
  // Before the menu, which shows what the ROM loader found.
  c64Running = c64host_start();

  // 7. Now complete the terminal emulator initialization
  // The terminal emulator is used to interact with the user to configure the
  // device.
  init();

  // Blink on
#ifdef BLINK_H
  blink_on();
#endif

  // 8. Start the main loop
  // The main loop is the core of the app. It is responsible for running the
  // app, handling the user input, and performing the tasks of the app.
  // The main loop runs until the user decides to exit.
  // For testing purposes, this app only shows commands to manage the settings
  // Debug builds only: serve the SWD mailbox of tools/dev/swd.py
  devhooks_setAppHandler(emul_devhooksApp);

  c64menu_init();

  DPRINTF("Start the app loop here\n");
  absolute_time_t nextNetworkPoll = get_absolute_time();
  while (getKeepActive()) {
    devhooks_poll();
    devdownload_poll();
    select_poll();
    // Drain the ROM3 command ring and dispatch to the registered callbacks on
    // every pass: the ST spins on its answer, so the loop never waits.
    chandler_loop();
    // A LOAD from drive 8 waits on core 1 until this serves it.
    c64drive_poll();
    c64menu_poll();
    emul_followStPicture();
    emul_serviceRequests();
    emul_updateOverlay();
    if (chandler_consumeStBoot()) {
      // A new ST session: nothing typed before the reset carries over, and
      // the ST gets a freshly drawn menu.
      term_clearInputBuffer();
      if (menuScreenActive) {
        menu();
        display_refresh();
      }
    }
    if (chandler_consumeSharedVarSet() && menuScreenActive) {
      if (launchAfterBoot) {
        launchAfterBoot = false;
        if (absolute_time_diff_us(get_absolute_time(), launchAfterBootUntil) >
            0) {
          cmdFirmware(NULL);
          display_refresh();
          continue;
        }
      }
      // The ST publishes its machine and TOS just after its hello.
      char line[TERM_SCREEN_SIZE_X];
      atariLine(line, sizeof(line));
      if (strcmp(line, atariLineShown) != 0) {
        menu();
        display_refresh();
      }
    }
#if PICO_CYW43_ARCH_POLL
    // Wi-Fi every 10 ms, which is plenty for lwIP's timers and leaves the
    // loop to the command ring. Polling on every pass also works: a HardFault
    // inside cyw43_arch_poll() once blamed on it was the debug probe's tooling
    // writing into this firmware's RAM (fixed in tools/dev/swd.py).
    if (absolute_time_diff_us(nextNetworkPoll, get_absolute_time()) >= 0) {
      network_safePoll();
      nextNetworkPoll = make_timeout_time_ms(10);
    }
#endif

    // Run the terminal foreground (consume the published command, render
    // output, etc.).
    term_loop();

    if (menuScreenActive) {
      char *input = term_getInputBuffer();
      bool hasPendingInput = (input != NULL) && (input[0] != '\0');
      if (!hasPendingInput &&
          (absolute_time_diff_us(get_absolute_time(), menuRefreshTime) <= 0)) {
        term_refreshMenuLiveInfo();
        menuRefreshTime = make_timeout_time_ms(MENU_REFRESH_TIME_MS);
      }
    }
  }

  // 9. Send RESET computer command
  // Ok, so we are done with the setup but we want to reset the computer to
  // reboot in the same microfirmware app or start the booster app

  emul_serviceFor(SLEEP_LOOP_MS);
  // We must reset the computer. Hold the command long enough for the ST's
  // menu loop to see it, and keep answering: a keystroke in flight would
  // otherwise keep the ST in its send, retrying, until the hold was over.
  SEND_COMMAND_TO_DISPLAY(DISPLAY_COMMAND_RESET);
  emul_serviceFor(SENTINEL_HOLD_MS);
  if (getResetDevice()) {
    // Reset the device
    reset_device();
  } else {
    // Core 1 must not run from flash during the write, nor survive the jump.
    c64host_stop();
    // Before jumping to the booster app, let's clean the settings
    // Set emulation mode to 255 (setup menu)
    settings_put_integer(aconfig_getContext(), ACONFIG_PARAM_MODE,
                         APP_MODE_SETUP);
    settings_save(aconfig_getContext(), true);

    // Jump to the booster app
    DPRINTF("Jumping to the booster app...\n");
    reset_jump_to_booster();
  }
}
