/**
 * File: c64sid.c
 * Description: The SID as YM2149 registers (see c64sid.h).
 * License: GPL v3
 *
 * Per voice, four times per 20 ms frame (after 78, 156 and 234 raster lines
 * and at the frame's end, so every 5 ms):
 *   - Envelope: ADSR with the SID's attack times, decay and release three
 *     times as long, all linear. A gate switched on and off again within one
 *     quarter still starts the attack, so short drum hits are heard.
 *   - Pitch: SID frequency F gives F * 985248 / 2^24 Hz; the YM (2 MHz)
 *     takes the period 125000 / Hz, which is 2128585 / F.
 *   - Noise: the SID's noise changes at 16 times the voice's frequency, so
 *     the YM noise period is the tone period / 16.
 *   - Volume: envelope level times the master volume ($D418) times the
 *     timbre gain, on the YM's logarithmic scale (about 3 dB per step).
 *   - Timbre gain: a 50 % pulse is the loudest; a pulse of duty d has
 *     2 * sqrt(d * (1 - d)) of its amplitude (its fundamental's share), a
 *     sawtooth about -2 dB, a triangle -6 dB, noise -3 dB, combined
 *     waveforms -8 dB. A voice routed through the filter gets what the
 *     filter passes of its fundamental: low pass and high pass 12 dB per
 *     octave beyond the cutoff, band pass 6 dB, the resonance lifts it by up
 *     to 6 dB within an octave of the cutoff, and no filter mode selected
 *     silences it, as on a SID. Filtered noise also gets no brighter than
 *     the low pass allows, and keeps its share below the cutoff: by its
 *     frequency alone, as for a tone, the wind at the start of The Great
 *     Giana Sisters' stages jumped between silent and full volume.
 */

#include "c64sid.h"

#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>

#include "c64mouse.h"
#include "chandler.h"
#include "constants.h"

static_assert(C64SID_END_OFFSET <= CHANDLER_FRAMEBUFFER_OFFSET,
              "SID registers overlap the terminal framebuffer");

#define WINDOW_WORDS(offset) \
  ((volatile uint16_t *)((uint8_t *)&__rom_in_ram_start__ + (offset)))

#define STEP_MS 5        // one quarter of the frame
#define QUARTER_LINES 78  // raster lines per quarter (312 / 4)
#define GAIN_ONE 256u     // timbre gains are 1/256
#define LEVEL_MAX 0xFFFFFFu  // envelope level, 24 bits
#define YM_PERIOD_FACTOR 2128585u

// SID control register bits.
#define CTRL_GATE 0x01
#define CTRL_TEST 0x08
#define CTRL_TRIANGLE 0x10
#define CTRL_SAWTOOTH 0x20
#define CTRL_PULSE 0x40
#define CTRL_NOISE 0x80
#define CTRL_WAVES 0xF0

// $D418 filter mode bits, $D417 routing.
#define MODE_LOWPASS 0x10
#define MODE_BANDPASS 0x20
#define MODE_HIGHPASS 0x40
#define MODE_VOICE3_OFF 0x80

// Attack times in ms; decay and release take three times as long.
static const uint16_t attackMs[16] = {2,   8,   16,  24,   38,   56,   68,   80,
                                      100, 250, 500, 800, 1000, 3000, 5000, 8000};

typedef enum { ATTACK, DECAY, SUSTAIN, RELEASE } Phase;

typedef struct {
  Phase phase;
  uint32_t level;
  bool gateRose;  // the gate went on since the last frame
} Voice;

static uint8_t regs[32];
static Voice voices[3];
static uint8_t ymVolume[256];  // amplitude 0..255 -> YM volume 0..15
static uint32_t noiseState = 0x7FFFF8u;
static uint16_t pulseGain[64];  // timbre gain by pulse width / 64
static uint8_t sets[C64SID_YM_SETS][C64SID_YM_SET_BYTES];
static unsigned quarter;  // the next set to take
static unsigned lines;    // raster lines since the frame started

void c64sid_init(void) {
  // YM volume v has the amplitude 2^((v - 15) / 2).
  ymVolume[0] = 0;
  for (int amp = 1; amp < 256; amp++) {
    int v = (int)lroundf(15.0f + 2.0f * log2f((float)amp / 255.0f));
    ymVolume[amp] = (uint8_t)(v < 0 ? 0 : (v > 15 ? 15 : v));
  }
  for (int i = 0; i < 64; i++) {
    float duty = ((float)i + 0.5f) / 64.0f;
    pulseGain[i] =
        (uint16_t)lroundf((float)GAIN_ONE * 2.0f * sqrtf(duty * (1.0f - duty)));
  }
  memset(regs, 0, sizeof(regs));
  for (int v = 0; v < 3; v++) {
    voices[v].phase = RELEASE;
    voices[v].level = 0;
    voices[v].gateRose = false;
  }
  quarter = 0;
  lines = 0;
  c64sid_frame();
}

void c64sid_silence(void) {
  volatile uint16_t *dst = WINDOW_WORDS(C64SID_YM_OFFSET);
  for (int k = 0; k < C64SID_YM_SETS; k++, dst += C64SID_YM_SET_BYTES / 2) {
    dst[3] = 0x003F;  // register 6: noise period 0, register 7: all off
    dst[4] = 0x0000;  // volumes A, B
    dst[5] = 0x0000;  // volume C, register 11
  }
}

// Hot (every SID write and every raster line, on core 1): from RAM.
void __not_in_flash_func(c64sid_write)(uint8_t reg, uint8_t value) {
  reg &= 0x1F;
  if (reg == 4 || reg == 11 || reg == 18) {
    Voice *voice = &voices[reg / 7];
    if ((value & CTRL_GATE) && !(regs[reg] & CTRL_GATE)) voice->gateRose = true;
  }
  regs[reg] = value;
}

uint8_t __not_in_flash_func(c64sid_read)(uint8_t reg) {
  switch (reg & 0x1F) {
    case 0x19:  // paddles: the mouse, or none connected
    case 0x1A:
      return c64mouse_readPot((reg & 0x1F) - 0x19);
    case 0x1B: {  // oscillator 3: games use it as a random number source
      uint32_t bit = ((noiseState >> 22) ^ (noiseState >> 17)) & 1u;
      noiseState = ((noiseState << 1) | bit) & 0x7FFFFFu;
      return (uint8_t)(noiseState >> 15);
    }
    case 0x1C:  // envelope 3
      return (uint8_t)(voices[2].level >> 16);
    default:
      return 0;
  }
}

static void stepEnvelope(Voice *voice, uint8_t ctrl, uint8_t ad, uint8_t sr) {
  if (voice->gateRose) {
    voice->gateRose = false;
    voice->phase = ATTACK;  // even if the gate is off again: one step of it
  } else if (!(ctrl & CTRL_GATE)) {
    voice->phase = RELEASE;
  }
  uint32_t attackStep = LEVEL_MAX / attackMs[ad >> 4] * STEP_MS;
  uint32_t decayStep = LEVEL_MAX / (3u * attackMs[ad & 0x0F]) * STEP_MS;
  uint32_t releaseStep = LEVEL_MAX / (3u * attackMs[sr & 0x0F]) * STEP_MS;
  uint32_t sustain = (uint32_t)(sr >> 4) * (LEVEL_MAX / 15u);
  switch (voice->phase) {
    case ATTACK:
      if (LEVEL_MAX - voice->level <= attackStep) {
        voice->level = LEVEL_MAX;
        voice->phase = DECAY;
      } else {
        voice->level += attackStep;
      }
      break;
    case DECAY:
      if (voice->level <= sustain + decayStep) {
        voice->level = sustain;
        voice->phase = SUSTAIN;
      } else {
        voice->level -= decayStep;
      }
      break;
    case SUSTAIN:
      if (voice->level > sustain) voice->level = sustain;  // lowered sustain
      break;
    case RELEASE:
      voice->level = (voice->level > releaseStep) ? voice->level - releaseStep : 0;
      break;
  }
}

// The waveform's share of a 50 % pulse's loudness, 1/256.
static uint32_t waveGain(const uint8_t *r, uint8_t ctrl) {
  switch (ctrl & CTRL_WAVES) {
    case CTRL_PULSE: {
      uint32_t width = r[2] | ((r[3] & 0x0Fu) << 8);
      return width == 0 ? 0 : pulseGain[width >> 6];  // 0: constant level
    }
    case CTRL_SAWTOOTH:
      return 203;  // -2 dB
    case CTRL_TRIANGLE:
      return 128;  // -6 dB
    case CTRL_NOISE:
      return 181;  // -3 dB
    default:
      return 102;  // combined waveforms: -8 dB
  }
}

// a / b for a < b, squared or not, in 1/256.
static uint32_t ratioGain(uint32_t a, uint32_t b, bool squared) {
  uint32_t r = (a << 8) / b;
  return squared ? (r * r) >> 8 : r;
}

// What the filter passes of a fundamental of hz Hz, 1/256 (up to twice that
// with resonance).
static uint32_t filterGain(uint32_t hz, uint32_t cutoffHz) {
  uint8_t mode = regs[0x18];
  uint32_t gain = 0;
  if ((mode & MODE_LOWPASS) != 0) {
    uint32_t g = hz <= cutoffHz ? GAIN_ONE : ratioGain(cutoffHz, hz, true);
    if (g > gain) gain = g;
  }
  if ((mode & MODE_HIGHPASS) != 0) {
    uint32_t g = hz >= cutoffHz ? GAIN_ONE : ratioGain(hz, cutoffHz, true);
    if (g > gain) gain = g;
  }
  if ((mode & MODE_BANDPASS) != 0) {
    uint32_t g = hz <= cutoffHz ? ratioGain(hz, cutoffHz, false)
                                : ratioGain(cutoffHz, hz, false);
    if (g > gain) gain = g;
  }
  if (2 * hz > cutoffHz && hz < 2 * cutoffHz) {
    gain = gain * (GAIN_ONE + 17u * (regs[0x17] >> 4)) / GAIN_ONE;
  }
  return gain;
}

// What the low pass or band pass passes of noise that changes hz times a
// second, 1/256. Noise is no single tone: its power spreads evenly up to
// about hz / 2, and the filter takes the part above the cutoff.
static uint32_t filterNoiseGain(uint32_t hz, uint32_t cutoffHz) {
  if (hz <= 2u * cutoffHz) return GAIN_ONE;
  uint32_t power = ((2u * cutoffHz) << 16) / hz;  // 1/65536
  uint32_t gain = 0;                              // its square root
  for (uint32_t bit = 128; bit != 0; bit >>= 1) {
    if ((gain + bit) * (gain + bit) <= power) gain += bit;
  }
  return gain;
}

// One quarter: advance the envelopes and turn the registers into YM
// registers 0..11.
static void takeSet(uint8_t *ym) {
  memset(ym, 0, C64SID_YM_SET_BYTES);
  uint8_t mixer = 0x3F;  // all tone and noise off (1 = off)
  uint8_t noisePeriod = 0;
  unsigned master = regs[0x18] & 0x0F;
  uint8_t routing = regs[0x17] & 0x07;
  // 6581: about 30 Hz to 12 kHz over the 11-bit cutoff.
  uint32_t cutoffHz = 30u + 6u * (((uint32_t)regs[0x16] << 3) | (regs[0x15] & 7u));

  for (int v = 0; v < 3; v++) {
    const uint8_t *r = &regs[v * 7];
    uint8_t ctrl = r[4];
    bool filtered = (routing & (1u << v)) != 0;
    stepEnvelope(&voices[v], ctrl, r[5], r[6]);

    uint32_t freq = r[0] | (r[1] << 8);
    uint32_t period = freq ? YM_PERIOD_FACTOR / freq : 0;
    if (period > 0x0FFF) period = 0x0FFF;
    if (freq && period == 0) period = 1;
    ym[2 * v] = (uint8_t)period;
    ym[2 * v + 1] = (uint8_t)(period >> 8);

    // Voice 3 off only cuts its unfiltered path.
    bool audible = freq != 0 && !(ctrl & CTRL_TEST) &&
                   !(v == 2 && (regs[0x18] & MODE_VOICE3_OFF) && !filtered);
    uint32_t hz = (freq * 3850u) >> 16;  // F * 985248 / 2^24
    if (hz == 0) hz = 1;
    if (ctrl & CTRL_NOISE) {
      mixer &= (uint8_t)~(0x08u << v);
      uint32_t np = period / 16u;
      if (filtered && (regs[0x18] & MODE_LOWPASS)) {
        // The YM's noise at period np reaches 125000 / np Hz.
        uint32_t darkest = 125000u / (2u * cutoffHz);
        if (np < darkest) np = darkest;
      }
      noisePeriod = (uint8_t)(np < 1 ? 1 : (np > 31 ? 31 : np));
      hz *= 16u;  // the filter sees noise up there
    } else if (ctrl & (CTRL_TRIANGLE | CTRL_SAWTOOTH | CTRL_PULSE)) {
      mixer &= (uint8_t)~(0x01u << v);
    } else {
      audible = false;  // no waveform selected: no output
    }

    uint32_t gain = audible ? waveGain(r, ctrl) : 0;
    if (filtered) {
      bool darkNoise = (ctrl & CTRL_NOISE) &&
                       (regs[0x18] & (MODE_LOWPASS | MODE_BANDPASS));
      gain = gain *
             (darkNoise ? filterNoiseGain(hz, cutoffHz)
                        : filterGain(hz, cutoffHz)) /
             GAIN_ONE;
    }
    uint32_t amp = (voices[v].level >> 16) * master / 15u * gain / GAIN_ONE;
    ym[8 + v] = ymVolume[amp > 255 ? 255 : amp];
  }
  ym[6] = noisePeriod;
  ym[7] = mixer;
}

bool c64sid_transferState(C64StateIo io) {
  return io(regs, sizeof(regs)) && io(voices, sizeof(voices)) &&
         io(&noiseState, sizeof(noiseState)) && io(&quarter, sizeof(quarter)) &&
         io(&lines, sizeof(lines));
}

void __not_in_flash_func(c64sid_line)(void) {
  lines++;
  if (quarter < C64SID_YM_SETS - 1 && lines >= (quarter + 1) * QUARTER_LINES) {
    takeSet(sets[quarter++]);
  }
}

void c64sid_frame(void) {
  while (quarter < C64SID_YM_SETS) takeSet(sets[quarter++]);
  quarter = 0;
  lines = 0;

  volatile uint16_t *dst = WINDOW_WORDS(C64SID_YM_OFFSET);
  const uint8_t *src = &sets[0][0];
  for (int i = 0; i < C64SID_YM_BYTES / 2; i++) {
    dst[i] = (uint16_t)((src[2 * i] << 8) | src[2 * i + 1]);
  }
}
