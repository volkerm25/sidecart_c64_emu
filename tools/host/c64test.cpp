/**
 * File: c64test.cpp
 * Description: Host (Linux PC) test of the C64 core as the firmware builds
 * it: MCUME pico64's 6510, VIC, CIAs and PLA, patched by
 * rp/src/c64/patch_mcume.cmake, with rp/src/c64/c64machine.cpp, c64cia.cpp
 * and c64cart.c. Runs a number of frames as fast as it can and writes
 * pictures of the 240 lines the VIC renders, raster 40-279, which the ST
 * shows at 50 Hz. The SID is silent and there is no drive. Only for development:
 * the ROMs are MCUME's arrays (see build.sh), never part of this repo or
 * the firmware.
 *
 *   tools/host/build.sh
 *   tools/host/c64test [options] [cartridge.crt]
 *     -n frames     frames to run (default 300)
 *     -s frame      write the picture of that frame (repeatable); without
 *                   one, the last frame's
 *     -o prefix     picture names: prefix-<frame>.ppm (default c64test)
 *     -j a-b:keys   joystick 2 from frame a to b: any of u d l r f
 *                   (repeatable), e.g. -j 200-210:f presses fire
 *                   (with -m: f the left button, u the right one)
 *     -m a-b:dx,dy  from frame a on a mouse (c64mouse), which moves by
 *                   dx, dy a frame until b (repeatable), right and down positive
 *     -k a-b:col,row   hold a key in the keyboard matrix from frame a to b
 *     -t a-b        print the events of those frames: every VIC write,
 *                   the CIA2 interrupt and timer controls, and NMIs
 *
 * The cartridge is looked up in $C64TEST_SD/c64 (default sdcard/c64).
 * License: GPL v3
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

extern "C" {
#include "c64cart.h"
#include "c64drive.h"
#include "c64host.h"
#include "c64input.h"
#include "c64mouse.h"
#include "emuapi.h"
#include "ff.h"
}

#include "Teensy64.h"
#include "c64.h"

// ---------------------------------------------------------------------------
// Platform
// ---------------------------------------------------------------------------

extern "C" uint64_t host_micros(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

volatile uint32_t systick_millis_count;  // timerutil.cpp

// The cartridge's flash (c64cart.c's linker symbols).
alignas(4096) uint8_t __c64cart_data_start[1024 * 1024];
uint8_t __c64cart_data_end[1];
alignas(4096) uint8_t __c64cart_descriptor[4096];

static const char *sdRoot(void) {
  const char *root = getenv("C64TEST_SD");
  return root ? root : "sdcard";
}

extern "C" FRESULT f_open(FIL *fp, const char *path, int mode) {
  char host[1024];
  snprintf(host, sizeof(host), "%s%s", sdRoot(), path);
  fp->f = fopen(host, (mode & FA_WRITE) ? "wb" : "rb");
  return fp->f ? FR_OK : FR_NO_FILE;
}
extern "C" FRESULT f_close(FIL *fp) {
  fclose(fp->f);
  return FR_OK;
}
extern "C" FRESULT f_read(FIL *fp, void *buff, UINT btr, UINT *br) {
  *br = (UINT)fread(buff, 1, btr, fp->f);
  return FR_OK;
}
extern "C" FRESULT f_write(FIL *fp, const void *buff, UINT btw, UINT *bw) {
  *bw = (UINT)fwrite(buff, 1, btw, fp->f);
  return FR_OK;
}
extern "C" FRESULT f_lseek(FIL *fp, FSIZE_t ofs) {
  return fseek(fp->f, (long)ofs, SEEK_SET) == 0 ? FR_OK : FR_DISK_ERR;
}
extern "C" FRESULT f_stat(const char *path, FILINFO *fno) {
  char host[1024];
  snprintf(host, sizeof(host), "%s%s", sdRoot(), path);
  struct stat st;
  if (stat(host, &st) != 0) return FR_NO_FILE;
  memset(fno, 0, sizeof(*fno));
  fno->fsize = (FSIZE_t)st.st_size;
  return FR_OK;
}

// ---------------------------------------------------------------------------
// What the core calls
// ---------------------------------------------------------------------------

static uint8_t frame[240][320];
static unsigned long frameNumber;
static bool frameDone;

extern "C" void emu_printf(const char *text) { (void)text; }
extern "C" int emu_FileOpen(const char *p, const char *m) {
  (void)p;
  (void)m;
  return 0;
}
extern "C" int emu_FileRead(void *b, int s, int h) {
  (void)b;
  (void)s;
  (void)h;
  return 0;
}
extern "C" void emu_FileClose(int h) { (void)h; }
extern "C" unsigned int emu_FileSize(const char *p) {
  (void)p;
  return 0;
}
extern "C" void emu_DrawLine16(unsigned short *VBuf, int width, int height,
                               int line) {
  (void)height;
  if (line < 0 || line >= 240) return;
  for (int x = 0; x < width && x < 320; x++) frame[line][x] = VBuf[x] & 0x0f;
}
extern "C" void emu_DrawVsync(void) { frameDone = true; }
extern "C" int emu_GetPad(void) { return 0; }
extern "C" int emu_ReadI2CKeyboard(void) { return 0; }
extern "C" unsigned char emu_ReadI2CKeyboard2(int row) {
  (void)row;
  return 0;
}
extern "C" void emu_KeyboardOnUp(int m, int k) {
  (void)m;
  (void)k;
}
extern "C" void emu_KeyboardOnDown(int m, int k) {
  (void)m;
  (void)k;
}

volatile uint8_t c64input_keyMatrix[8];
volatile uint16_t c64input_pad;
volatile bool c64input_mouseOn;
volatile uint8_t c64input_mouse[2];

extern "C" void c64host_setCore1Where(uint8_t where) { (void)where; }
extern "C" void c64host_loadDone(void) {}
extern "C" const char *c64drive_mountedName(void) { return NULL; }
extern "C" int c64drive_load(const uint8_t *name, int nameLen, int sa,
                             uint16_t loadAddr, bool verify, uint16_t *end,
                             uint8_t *status) {
  (void)name;
  (void)nameLen;
  (void)sa;
  (void)loadAddr;
  (void)verify;
  (void)end;
  (void)status;
  return 5;  // DEVICE NOT PRESENT
}
// As c64sid.c reads: the mouse, a random oscillator 3, no envelope.
extern "C" uint8_t c64sid_read(uint8_t reg) {
  static uint32_t noise = 0x7FFFF8;
  reg &= 0x1F;
  if (reg == 0x19 || reg == 0x1A) return c64mouse_readPot(reg - 0x19);
  if (reg != 0x1B) return 0;
  noise = ((noise << 1) | (((noise >> 22) ^ (noise >> 17)) & 1u)) & 0x7FFFFFu;
  return (uint8_t)(noise >> 15);
}
extern "C" void c64sid_write(uint8_t reg, uint8_t value) {
  (void)reg;
  (void)value;
}

// ---------------------------------------------------------------------------
// Events (C64_EVENT_TRACE, see build.sh)
// ---------------------------------------------------------------------------

static unsigned long traceFrom = 1, traceTo = 0;

static bool tracing(void) {
  return frameNumber >= traceFrom && frameNumber <= traceTo;
}

extern "C" void c64trace_event(uint8_t kind, uint16_t address,
                               uint8_t value) {
  if (!tracing()) return;
  static const char *const names[] = {"?", "VIC", "CIA2", "NMI", "IRQ"};
  printf("frame %lu line %3d cycle %2u  %-4s $%04X = $%02X\n", frameNumber,
         cpu.vic.rasterLine, cpu.lineCycles, names[kind < 5 ? kind : 0],
         address, value);
}
void c64trace_nmi(uint16_t pc) { c64trace_event(3, pc, 0); }

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------

static const uint8_t palette[16][3] = {
    {0x00, 0x00, 0x00}, {0xFF, 0xFF, 0xFF}, {0x88, 0x39, 0x32},
    {0x67, 0xB6, 0xBD}, {0x8B, 0x3F, 0x96}, {0x55, 0xA0, 0x49},
    {0x40, 0x31, 0x8D}, {0xBF, 0xCE, 0x72}, {0x8B, 0x54, 0x29},
    {0x57, 0x42, 0x00}, {0xB8, 0x69, 0x62}, {0x50, 0x50, 0x50},
    {0x78, 0x78, 0x78}, {0x94, 0xE0, 0x89}, {0x78, 0x69, 0xC4},
    {0x9F, 0x9F, 0x9F}};

static void writePicture(const char *prefix, unsigned long number) {
  char name[512];
  snprintf(name, sizeof(name), "%s-%05lu.ppm", prefix, number);
  FILE *f = fopen(name, "wb");
  if (!f) return;
  fprintf(f, "P6\n320 240\n255\n");
  for (int y = 0; y < 240; y++) {
    for (int x = 0; x < 320; x++) fwrite(palette[frame[y][x]], 1, 3, f);
  }
  fclose(f);
  printf("wrote %s\n", name);
}

struct Range {
  unsigned long from, to;
  uint16_t pad;
  int col, row;
};

static bool parseRange(const char *s, Range *r) {
  return sscanf(s, "%lu-%lu", &r->from, &r->to) == 2;
}

int main(int argc, char **argv) {
  unsigned long frames = 300;
  const char *prefix = "c64test";
  const char *crt = NULL;
  unsigned long shots[64];
  int shotCount = 0;
  Range joys[64], keys[64], moves[64];
  int joyCount = 0, keyCount = 0, moveCount = 0;
  for (int i = 1; i < argc; i++) {
    const char *a = argv[i];
    if (!strcmp(a, "-n") && i + 1 < argc) {
      frames = strtoul(argv[++i], NULL, 10);
    } else if (!strcmp(a, "-s") && i + 1 < argc && shotCount < 64) {
      shots[shotCount++] = strtoul(argv[++i], NULL, 10);
    } else if (!strcmp(a, "-o") && i + 1 < argc) {
      prefix = argv[++i];
    } else if (!strcmp(a, "-t") && i + 1 < argc) {
      Range r;
      if (parseRange(argv[++i], &r)) {
        traceFrom = r.from;
        traceTo = r.to;
      }
    } else if (!strcmp(a, "-j") && i + 1 < argc && joyCount < 64) {
      Range r = {};
      const char *s = argv[++i];
      if (!parseRange(s, &r) || !strchr(s, ':')) continue;
      for (const char *k = strchr(s, ':') + 1; *k; k++) {
        if (*k == 'u') r.pad |= MASK_JOY2_UP;
        if (*k == 'd') r.pad |= MASK_JOY2_DOWN;
        if (*k == 'l') r.pad |= MASK_JOY2_LEFT;
        if (*k == 'r') r.pad |= MASK_JOY2_RIGHT;
        if (*k == 'f') r.pad |= MASK_JOY2_BTN;
      }
      joys[joyCount++] = r;
    } else if (!strcmp(a, "-m") && i + 1 < argc && moveCount < 64) {
      Range r = {};
      const char *s = argv[++i];
      if (!parseRange(s, &r) || !strchr(s, ':')) continue;
      sscanf(strchr(s, ':') + 1, "%d,%d", &r.col, &r.row);
      moves[moveCount++] = r;
    } else if (!strcmp(a, "-k") && i + 1 < argc && keyCount < 64) {
      Range r = {};
      const char *s = argv[++i];
      if (!parseRange(s, &r) || !strchr(s, ':')) continue;
      sscanf(strchr(s, ':') + 1, "%d,%d", &r.col, &r.row);
      keys[keyCount++] = r;
    } else {
      crt = a;
    }
  }

  if (crt) {
    static uint8_t scratch[65536];
    const char *error = c64cart_insert(crt, scratch, sizeof(scratch));
    if (error) {
      fprintf(stderr, "%s: %s\n", crt, error);
      return 1;
    }
  }
  c64_Init();
  for (int i = 0; i < 16; i++) cpu.vic.palette[i] = (uint16_t)i;
  for (int i = 0; i < 15; i++) cpu.vic.colors[i] = cpu.vic.R[0x20 + i] & 0x0f;

  uint64_t start = host_micros();
  for (frameNumber = 1; frameNumber <= frames; frameNumber++) {
    uint16_t pad = 0;
    for (int j = 0; j < joyCount; j++) {
      if (frameNumber >= joys[j].from && frameNumber <= joys[j].to) {
        pad |= joys[j].pad;
      }
    }
    c64input_pad = pad;
    for (int m = 0; m < moveCount; m++) {
      if (frameNumber >= moves[m].from) c64input_mouseOn = true;
      if (frameNumber >= moves[m].from && frameNumber <= moves[m].to) {
        c64input_mouse[0] = (uint8_t)(c64input_mouse[0] + moves[m].col);
        c64input_mouse[1] = (uint8_t)(c64input_mouse[1] + moves[m].row);
      }
    }
    for (int c = 0; c < 8; c++) c64input_keyMatrix[c] = 0;
    for (int k = 0; k < keyCount; k++) {
      if (frameNumber >= keys[k].from && frameNumber <= keys[k].to) {
        c64input_keyMatrix[keys[k].col & 7] |= (uint8_t)(1u << (keys[k].row & 7));
      }
    }
    frameDone = false;
    while (!frameDone) c64_Step();
    for (int s = 0; s < shotCount; s++) {
      if (shots[s] == frameNumber) writePicture(prefix, frameNumber);
    }
  }
  if (shotCount == 0) writePicture(prefix, frames);
  double seconds = (double)(host_micros() - start) / 1e6;
  printf("%lu frames in %.2f s (%.0f frames a second); PC $%04X\n", frames,
         seconds, frames / seconds, cpu.pc);
  return 0;
}
