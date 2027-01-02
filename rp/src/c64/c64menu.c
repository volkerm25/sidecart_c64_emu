/**
 * File: c64menu.c
 * Description: The disk menu over the C64 picture (see c64menu.h).
 * License: GPL v3
 */

#include "c64menu.h"

#include <assert.h>
#include <stdio.h>
#include <malloc.h>
#include <string.h>
#include <strings.h>

#include "pico/rand.h"

#include "c64cart.h"
#include "c64drive.h"
#include "c64host.h"
#include "c64input.h"
#include "c64video.h"
#include "chandler.h"
#include "constants.h"
#include "ff.h"

static_assert(C64MENU_WINDOW_END_OFFSET <= CHANDLER_FRAMEBUFFER_OFFSET,
              "disk menu counter overlaps the terminal framebuffer");

#define WINDOW_WORDS(offset) \
  ((volatile uint16_t *)((uint8_t *)&__rom_in_ram_start__ + (offset)))

// ST scancodes the menu uses.
#define SC_ESC 0x01
#define SC_D 0x20
#define SC_E 0x12
#define SC_Q 0x10
#define SC_R 0x13
#define SC_RETURN 0x1C
#define SC_SPACE 0x39
#define SC_T 0x14
#define SC_F10 0x44
#define SC_UP 0x48
#define SC_LEFT 0x4B
#define SC_RIGHT 0x4D
#define SC_DOWN 0x50
#define SC_ENTER 0x72  // keypad

// Screen layout: 25 rows of 40 characters.
#define ROWS 25
#define COLS 40
#define LIST_FIRST_ROW 3
#define LIST_ROWS 18
#define NAME_SIZE 64

static bool menuOpen;
static int imageCount;
static int selected;   // index of the chosen image
static int pageStart;  // index of the first image on the page
static char names[LIST_ROWS][NAME_SIZE];
static char message[COLS + 1];
// The disk whose programs the list shows instead of the folder's files, or
// ""; and that disk's index, to go back to.
static char programDisk[NAME_SIZE];
static int programDiskIndex;
static uint16_t quitCount;
// The file the running game was started from, "" for none.
static char gameName[C64HOST_NAME_SIZE];
static const char *status;  // for the line over the picture, once

void c64menu_init(void) { WINDOW_WORDS(C64MENU_QUIT_OFFSET)[0] = quitCount; }

void c64menu_publishBootId(void) {
  uint16_t id = (uint16_t)get_rand_32();
  if (id == 0) id = 1;
  WINDOW_WORDS(C64MENU_BOOT_ID_OFFSET)[0] = id;
}

bool c64menu_isOpen(void) { return menuOpen; }

const char *c64menu_takeStatus(void) {
  const char *taken = status;
  status = NULL;
  return taken;
}

static void loadPage(int start) {
  memset(names, 0, sizeof(names));
  if (programDisk[0] != '\0') {
    imageCount = c64drive_listPrograms(programDisk, start, &names[0][0],
                                       NAME_SIZE, LIST_ROWS);
  } else {
    imageCount = c64drive_listImages(start, &names[0][0], NAME_SIZE, LIST_ROWS);
  }
  pageStart = start;
}

static void render(void) {
  static char text[ROWS][COLS + 1];
  const char *rows[ROWS];
  memset(text, 0, sizeof(text));
  const char *disk = c64drive_mountedName();
  // The heap at the right: in use now and the most handed out so far (the
  // menu's list of files is on it while the menu is open).
  struct mallinfo heap = mallinfo();
  char heapText[COLS + 1];
  int heapLen = snprintf(heapText, sizeof(heapText), "heap %lu peak %lu",
                         (unsigned long)heap.uordblks,
                         (unsigned long)heap.arena);
  snprintf(text[0], COLS + 1, "C64 disk menu%-*s%s",
           COLS - 13 - heapLen, c64host_isTurbo() ? " turbo" : "", heapText);
  const char *cartridge = c64cart_insertedName();
  snprintf(text[1], COLS + 1, "Drive 8: %.31s", disk ? disk : "empty");
  if (programDisk[0] != '\0') {
    snprintf(text[2], COLS + 1, "Programs on %.28s", programDisk);
  } else {
    snprintf(text[2], COLS + 1, "Cartridge: %.29s",
             cartridge ? cartridge : "none");
  }
  if (imageCount == 0) {
    snprintf(text[LIST_FIRST_ROW], COLS + 1, "%s",
             programDisk[0] != '\0'
                 ? " No programs on this disk"
                 : " No disks or cartridges in " C64DRIVE_FOLDER);
  }
  for (int i = 0; i < LIST_ROWS && pageStart + i < imageCount; i++) {
    snprintf(text[LIST_FIRST_ROW + i], COLS + 1, " %.38s", names[i]);
  }
  if (imageCount > LIST_ROWS) {
    snprintf(text[21], COLS + 1, " Page %d/%d  (cursor left/right)",
             pageStart / LIST_ROWS + 1, (imageCount + LIST_ROWS - 1) / LIST_ROWS);
  }
  snprintf(text[22], COLS + 1, "%s", message);
  snprintf(text[23], COLS + 1, "%s",
           programDisk[0] != '\0' ? "RETURN insert+run  Esc back to the disks"
                                  : "RETURN insert+run  SPACE insert  D list");
  snprintf(text[24], COLS + 1, "E eject R reset T turbo Q quit F10 back");
  for (int i = 0; i < ROWS; i++) rows[i] = text[i];
  int invertRow = (imageCount > 0) ? LIST_FIRST_ROW + (selected - pageStart) : -1;
  c64video_setText(rows, ROWS, invertRow);
}

static void openMenu(void) {
  c64host_setPaused(true);
  c64sid_silence();
  c64input_setMenuMode(true);
  message[0] = '\0';
  // Start on the mounted image, if it is in the folder.
  const char *disk = c64drive_mountedName();
  programDisk[0] = '\0';
  int index = (disk != NULL) ? c64drive_listIndex(disk) : -1;
  selected = (index > 0) ? index : 0;
  loadPage(selected / LIST_ROWS * LIST_ROWS);
  menuOpen = true;
  render();
}

static void closeMenu(void) {
  menuOpen = false;
  c64video_setText(NULL, 0, -1);
  c64input_setMenuMode(false);
  c64host_setPaused(false);
}

static void choose(int index) {
  if (imageCount == 0) return;
  if (index < 0) index = 0;
  if (index >= imageCount) index = imageCount - 1;
  selected = index;
  int start = selected / LIST_ROWS * LIST_ROWS;
  if (start != pageStart) loadPage(start);
}

// Back from a disk's programs to the folder's files.
static void closePrograms(void) {
  programDisk[0] = '\0';
  selected = programDiskIndex;
  loadPage(selected / LIST_ROWS * LIST_ROWS);
}

static bool insertSelected(void) {
  if (imageCount == 0) return false;
  const char *name = names[selected - pageStart];
  if (!c64drive_mount(name)) {
    snprintf(message, sizeof(message), "Cannot mount %.26s", name);
    return false;
  }
  return true;
}

static bool selectedIsCartridge(void) {
  if (imageCount == 0) return false;
  const char *name = names[selected - pageStart];
  size_t len = strlen(name);
  return len >= 4 && strcasecmp(name + len - 4, ".crt") == 0;
}

// A cartridge goes in with a reset, whichever key chose it. Writing it to
// flash stops the C64 for a few seconds; a failure leaves it reset without
// a cartridge, held while the menu stays open.
static bool insertCartridge(void) {
  const char *name = names[selected - pageStart];
  snprintf(message, sizeof(message), "Writing cartridge to flash...");
  render();
  const char *error = c64host_insertCartridge(name);
  if (error != NULL) {
    gameName[0] = '\0';
    c64host_setPaused(true);
    c64sid_silence();
    snprintf(message, sizeof(message), "%.40s", error);
    return false;
  }
  snprintf(gameName, sizeof(gameName), "%s", name);
  return true;
}

// Show the programs on the chosen disk.
static void openPrograms(void) {
  if (imageCount == 0) return;
  if (selectedIsCartridge()) {
    snprintf(message, sizeof(message), "Not a disk");
    return;
  }
  message[0] = '\0';
  snprintf(programDisk, sizeof(programDisk), "%s", names[selected - pageStart]);
  programDiskIndex = selected;
  selected = 0;
  loadPage(0);
  if (imageCount < 0) {
    snprintf(message, sizeof(message), "Cannot read %.28s", programDisk);
    closePrograms();
  }
}

// A disk and a cartridge exclude each other: starting or inserting the one
// takes the other out, with a reset.
static void removeCartridge(void) {
  if (c64cart_insertedName() == NULL) return;
  c64host_removeCartridge();
  gameName[0] = '\0';
}

// Insert the disk whose programs are shown and start the chosen one.
static bool startProgram(void) {
  if (imageCount == 0) return false;
  if (!c64drive_mount(programDisk) || !c64drive_chooseProgram(selected)) {
    snprintf(message, sizeof(message), "Cannot read %.28s", programDisk);
    return false;
  }
  removeCartridge();
  // The first program is the one RETURN on the disk starts. The others get
  // saved states of their own: the game's name is their file's.
  if (selected == 0) {
    snprintf(gameName, sizeof(gameName), "%s", programDisk);
  } else {
    snprintf(gameName, sizeof(gameName), "%.44s-%.16s", programDisk,
             names[selected - pageStart]);
    for (char *c = gameName; *c != '\0'; c++) {
      if (strchr("\"*/:<>?\\|", *c) != NULL) *c = '_';
    }
    size_t len = strlen(gameName);  // the name is padded in the list
    while (len > 0 && gameName[len - 1] == ' ') gameName[--len] = '\0';
  }
  c64host_requestReset(true);
  return true;
}

static void handleKey(const C64InputKey *key) {
  message[0] = '\0';  // it was about the key before
  switch (key->scancode) {
    case SC_UP:
      choose(selected - 1);
      break;
    case SC_DOWN:
      choose(selected + 1);
      break;
    case SC_LEFT:
      choose(selected - LIST_ROWS);
      break;
    case SC_RIGHT:
      choose(selected + LIST_ROWS);
      break;
    case SC_RETURN:
    case SC_ENTER:
    case SC_SPACE:
      if (programDisk[0] != '\0') {
        if (key->scancode == SC_SPACE) return;
        if (startProgram()) {
          closeMenu();
          return;
        }
        break;
      }
      if (selectedIsCartridge()) {
        if (insertCartridge()) {
          closeMenu();
          return;
        }
        break;
      }
      if (insertSelected()) {
        // RETURN starts a game from the disk; SPACE changes disks, unless
        // no game has a name yet (one typed LOAD by hand). Either takes an
        // inserted cartridge out, with a reset.
        bool run = key->scancode != SC_SPACE;
        removeCartridge();
        if (run || gameName[0] == '\0') {
          snprintf(gameName, sizeof(gameName), "%s",
                   names[selected - pageStart]);
        }
        if (run) c64host_requestReset(true);
        closeMenu();
        return;
      }
      break;
    case SC_D:
      if (programDisk[0] != '\0') return;
      openPrograms();
      break;
    case SC_E:
      if (c64cart_insertedName() == NULL) return;
      c64host_removeCartridge();
      gameName[0] = '\0';
      closeMenu();
      return;
    case SC_R:
      c64host_requestReset(false);
      closeMenu();
      return;
    case SC_T:
      c64host_setTurbo(!c64host_isTurbo());
      status = c64host_isTurbo() ? "Turbo on: the C64 runs faster" : "Turbo off";
      closeMenu();
      return;
    case SC_Q:
      quitCount++;
      WINDOW_WORDS(C64MENU_QUIT_OFFSET)[0] = quitCount;
      closeMenu();
      return;
    case SC_ESC:
      if (programDisk[0] != '\0') {
        message[0] = '\0';
        closePrograms();
        break;
      }
      closeMenu();
      return;
    case SC_F10:
      closeMenu();
      return;
    default:
      return;
  }
  render();
}

static void statePath(char *path, size_t size) {
  snprintf(path, size, C64MENU_STATE_FOLDER "/%s.c64s", gameName);
}

const char *c64menu_saveState(void) {
  if (gameName[0] == '\0') return "Start a game with F10 to save it";
  C64HostStateNames stateNames;
  memset(&stateNames, 0, sizeof(stateNames));
  const char *drive = c64drive_mountedName();
  const char *cart = c64cart_insertedName();
  snprintf(stateNames.game, sizeof(stateNames.game), "%s", gameName);
  snprintf(stateNames.drive, sizeof(stateNames.drive), "%s", drive ? drive : "");
  snprintf(stateNames.cart, sizeof(stateNames.cart), "%s", cart ? cart : "");
  f_mkdir(C64MENU_STATE_FOLDER);  // there already: FR_EXIST
  char path[sizeof(C64MENU_STATE_FOLDER) + C64HOST_NAME_SIZE + 8];
  statePath(path, sizeof(path));
  const char *error = c64host_saveState(path, &stateNames);
  return error ? error : "State saved (Ctrl+F9 loads it)";
}

const char *c64menu_loadState(void) {
  if (gameName[0] == '\0') return "Start the game with F10 first";
  char path[sizeof(C64MENU_STATE_FOLDER) + C64HOST_NAME_SIZE + 8];
  statePath(path, sizeof(path));
  C64HostStateNames stateNames;
  const char *error = c64host_readStateNames(path, &stateNames);
  if (error != NULL) return error;
  const char *cart = c64cart_insertedName();
  if (strcmp(stateNames.cart, cart ? cart : "") != 0) {
    return "Saved with another cartridge";
  }
  // The disk the game had in drive 8 then (the second disk, say).
  const char *drive = c64drive_mountedName();
  if (stateNames.drive[0] != '\0' &&
      (drive == NULL || strcmp(stateNames.drive, drive) != 0)) {
    c64host_setPaused(true);
    bool mounted = c64drive_mount(stateNames.drive);
    c64host_setPaused(false);
    if (!mounted) return "Cannot mount the saved disk";
  }
  error = c64host_loadState(path);
  return error ? error : "State loaded";
}

void c64menu_poll(void) {
  C64InputKey key;
  while (c64input_nextKey(&key)) {
    if (!menuOpen) {
      if (key.scancode == SC_F10) openMenu();
      continue;
    }
    handleKey(&key);
  }
}
