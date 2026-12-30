/*
 * Sound: the AY-3-8910 (ports $A0-$A2), Konami's SCC (in SCC cartridges)
 * and the key click (PPI port C bit 7); the PSG's I/O ports read the
 * joysticks.
 *
 * As in ../esp32cpc, register writes become events stamped with their time
 * in output samples (the clock / 112: 31,960 Hz); the speaker's task replays
 * them into its own copy of the chips. The AY runs at the clock / 2, its
 * tone and noise counters at a sixteenth of that: 7 ticks per sample. The
 * SCC's five channels step through their 32-byte waveforms every
 * frequency + 1 clocks; channel 5 plays channel 4's waveform.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "msx_internal.h"

#define TICKS_PER_SAMPLE    7
#define EVENT_QUEUE         8192        /* power of two */
#define EV_SCC              0x100       /* + the SCC register ($00-$8F) */
#define EV_CLICK            0x200
#define EV_OPLL             0x300       /* + YM2413 register ($00-$38) */

static const uint8_t reg_mask[16] = {
    0xFF, 0x0F, 0xFF, 0x0F, 0xFF, 0x0F, 0x1F, 0xFF,
    0x1F, 0x1F, 0x1F, 0xFF, 0xFF, 0x0F, 0xFF, 0xFF,
};

/* ---- Emulation side ---- */

typedef struct {
    uint64_t time;                      /* output sample */
    uint16_t reg;
    uint8_t value;
} audio_event_t;

static struct {
    uint8_t reg[16];
    uint8_t sel;
    uint8_t opll_sel;
    uint8_t scc[0x90];                  /* waveforms $00-$7F, frequencies, volumes, enable */
    bool enabled;
    audio_event_t *queue;
    volatile uint32_t head, tail;
    volatile uint64_t now;              /* samples the render side may produce */
    uint32_t dropped;
} ay;

static void push_event(uint16_t reg, uint8_t value, int at)
{
    uint64_t t = msx_now(at) / T_PER_SAMPLE;
    if (t > ay.now) {
        __atomic_store_n(&ay.now, t, __ATOMIC_RELEASE);
    }
    if (!ay.enabled || ay.queue == NULL) {
        return;
    }
    uint32_t head = ay.head;
    if (head - __atomic_load_n(&ay.tail, __ATOMIC_ACQUIRE) >= EVENT_QUEUE) {
        ay.dropped++;
        return;
    }
    audio_event_t *e = &ay.queue[head % EVENT_QUEUE];
    e->time = t;
    e->reg = reg;
    e->value = value;
    __atomic_store_n(&ay.head, head + 1, __ATOMIC_RELEASE);
}

void psg_address(uint8_t v)
{
    ay.sel = v & 0x0F;
}

void psg_write(uint8_t v, int at)
{
    uint8_t r = ay.sel;
    ay.reg[r] = v & reg_mask[r];
    if (r < 14) {
        push_event(r, ay.reg[r], at);
    }
}

/* ---- Cassette (.CAS) 1200-baud FSK playback on PSG R14 bit 7 ---- */

static const uint8_t cas_magic[8] = { 0x1F, 0xA6, 0xDE, 0xBA, 0xCC, 0x13, 0x7D, 0x74 };

static struct {
    uint8_t *data;
    uint32_t size, pos;
    bool motor;
    uint64_t next_t;
    uint32_t half_t;                    /* half-period of current pulse in T-states */
    uint32_t pulses_left;               /* remaining half-cycles of current symbol */
    uint16_t shift;                     /* 11-bit frame: start(0), 8 data LSB-first, 2 stop(1) */
    uint8_t bits_left;
    bool level;
    char path[256];
} cas;

static void cas_next_symbol(void)
{
    if (cas.bits_left > 0) {
        bool bit = (cas.shift & 1) != 0;
        cas.shift >>= 1;
        cas.bits_left--;
        /* 1200 baud @ 3.579545 MHz: bit 0 = 1 cycle of 1200 Hz (2 half-cycles of 1491 T),
         * bit 1 = 2 cycles of 2400 Hz (4 half-cycles of 745 T).
         */
        cas.half_t = bit ? 745u : 1491u;
        cas.pulses_left = bit ? 4u : 2u;
        return;
    }
    if (!cas.data || cas.pos >= cas.size) {
        cas.pulses_left = 0;
        return;
    }
    if ((cas.pos & 7u) == 0 && cas.pos + 8 <= cas.size && memcmp(cas.data + cas.pos, cas_magic, 8) == 0) {
        bool first = (cas.pos == 0);
        cas.pos += 8;
        /* Leader tone: 2400 Hz square wave (~1.5 s first header, ~0.4 s subsequent) */
        cas.half_t = 745u;
        cas.pulses_left = first ? 7200u : 1920u;
        return;
    }
    uint8_t b = cas.data[cas.pos++];
    cas.shift = (uint16_t)((b << 1) | 0x600u); /* start=0, 8 data bits, 2 stop=1 */
    cas.bits_left = 11;
    cas_next_symbol();
}

void cas_motor(bool on, int at)
{
    cas.motor = on;
    if (on && cas.data) {
        cas.next_t = msx_now(at);
    }
}

static bool cas_sample_bit(int at)
{
    if (!cas.motor || !cas.data) {
        return false;
    }
    uint64_t now = msx_now(at);
    while (now >= cas.next_t) {
        if (cas.pulses_left == 0) {
            cas_next_symbol();
            if (cas.pulses_left == 0) {
                return false;
            }
        }
        cas.level = !cas.level;
        cas.pulses_left--;
        cas.next_t += cas.half_t;
    }
    return cas.level;
}

bool msx_cas_insert(const char *path)
{
    msx_cas_eject();
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 8 || sz > 4 * 1024 * 1024) {
        fclose(f);
        return false;
    }
    uint8_t *buf = malloc((size_t)sz);
    if (!buf) {
        fclose(f);
        return false;
    }
    bool ok = fread(buf, 1, (size_t)sz, f) == (size_t)sz && memcmp(buf, cas_magic, 8) == 0;
    fclose(f);
    if (!ok) {
        free(buf);
        return false;
    }
    cas.data = buf;
    cas.size = (uint32_t)sz;
    cas.pos = 0;
    cas.pulses_left = 0;
    cas.bits_left = 0;
    cas.level = false;
    snprintf(cas.path, sizeof(cas.path), "%s", path);
    return true;
}

void msx_cas_eject(void)
{
    free(cas.data);
    cas.data = NULL;
    cas.size = cas.pos = 0;
    cas.pulses_left = 0;
    cas.bits_left = 0;
    cas.path[0] = 0;
}

const char *msx_cas_path(void)
{
    return cas.data ? cas.path : NULL;
}

void msx_cas_rewind(void)
{
    cas.pos = 0;
    cas.pulses_left = 0;
    cas.bits_left = 0;
    cas.level = false;
}

uint8_t psg_read(int at)
{
    if (ay.sel == 14) {
        /* The joystick port register 15 selects; bit 6 the keyboard
         * layout (1: JIS), bit 7 the cassette input
         */
        int port = (ay.reg[15] >> 6) & 1;
        return (uint8_t)(0x40 | (cas_sample_bit(at) ? 0x80 : 0x00) | msx.joy[port]);
    }
    return ay.reg[ay.sel];
}

void psg_reset(void)
{
    for (int r = 0; r < 14; r++) {
        ay.sel = r;
        psg_write(r == 7 ? 0xB8 : 0, 0);
    }
    ay.reg[14] = 0xFF;
    ay.reg[15] = 0x0F;
    ay.sel = 0;
}

void scc_reset(void)
{
    memset(ay.scc, 0, sizeof(ay.scc));
    for (int r = 0x80; r < 0x90; r++) {
        push_event(EV_SCC + r, 0, 0);
    }
}

void opll_reset(void)
{
    ay.opll_sel = 0;
    for (int r = 0x20; r <= 0x28; r++) {
        push_event(EV_OPLL + r, 0, 0);
    }
    push_event(EV_OPLL + 0x0E, 0, 0);
}

void opll_address(uint8_t v)
{
    ay.opll_sel = v & 0x3F;
}

void opll_write(uint8_t v, int at)
{
    if (ay.opll_sel <= 0x38) {
        push_event(EV_OPLL + ay.opll_sel, v, at);
    }
}

/* $9800-$98FF (mirrored up to $9FFF) */
uint8_t scc_read(uint16_t addr)
{
    int r = addr & 0xFF;
    if (r < 0x80) {
        return ay.scc[r];
    }
    if (r >= 0xA0 && r < 0xC0) {
        return ay.scc[0x60 + (r & 0x1F)];   /* channel 5: channel 4's waveform */
    }
    return 0xFF;
}

void scc_write(uint16_t addr, uint8_t v)
{
    int r = addr & 0xFF;
    if (r >= 0xA0) {
        return;
    }
    if (r >= 0x90) {
        r -= 0x10;                          /* $90-$9F mirror $80-$8F */
    }
    ay.scc[r] = v;
    push_event(EV_SCC + r, v, 0);
}

/* For the web page: the registers as the program wrote them */
void msx_get_sound(msx_sound_t *s)
{
    memcpy(s->ay, ay.reg, sizeof(s->ay));
    s->scc = cart_scc();
    for (int c = 0; c < 5; c++) {
        s->scc_freq[c] = ay.scc[0x80 + c * 2] | ((ay.scc[0x81 + c * 2] & 15) << 8);
        s->scc_volume[c] = ay.scc[0x8A + c] & 15;
    }
    s->scc_on = ay.scc[0x8F] & 0x1F;
    s->click = msx.ppi_c & 0x80;
}

void click_write(bool level)
{
    push_event(EV_CLICK, level, 0);
}

void audio_frame_end(void)
{
    uint64_t t = msx.clock / T_PER_SAMPLE;
    if (t > ay.now) {
        __atomic_store_n(&ay.now, t, __ATOMIC_RELEASE);
    }
}

/* ---- Render side ---- */

static struct {
    uint8_t reg[14];
    uint16_t tone_count[3];
    uint8_t tone_out[3];
    uint16_t noise_count;
    uint32_t lfsr;
    uint8_t noise_out;
    uint32_t env_count;
    uint8_t env_pos;
    uint8_t env_attack, env_holding, env_hold_value;
    int8_t wave[4][32];
    uint16_t freq[5];
    uint8_t vol[5];
    uint8_t enable;
    uint32_t phase[5];                  /* 16.16 steps into the waveform */
    uint32_t step[5];
    int16_t click;
    int32_t dc;
    uint64_t pos;
} ren = { .lfsr = 1 };

static const uint16_t ay_level[16] = {
    0, 104, 151, 222, 327, 484, 675, 1103, 1299, 2088, 2917, 3661, 4621, 5802, 6899, 8191,
};

static void scc_step(int ch)
{
    uint32_t f = ren.freq[ch];
    /* Below 9 the SCC is silent */
    ren.step[ch] = f < 9 ? 0 : (uint32_t)(((uint64_t)T_PER_SAMPLE << 16) / (f + 1));
}

/* ---- YM2413 (OPLL / MSX-MUSIC) 2-operator FM synthesizer ---- */

/* Yamaha YM2413 15 built-in ROM instruments (8 bytes each: $00-$07) */
static const uint8_t opll_rom_patch[15][8] = {
    { 0x61, 0x61, 0x1E, 0x17, 0xF0, 0x7F, 0x00, 0x17 }, /* 1: Violin */
    { 0x13, 0x41, 0x1A, 0x0D, 0xD8, 0xF7, 0x23, 0x13 }, /* 2: Guitar */
    { 0x13, 0x01, 0x99, 0x00, 0xF2, 0xC4, 0x11, 0x23 }, /* 3: Piano */
    { 0x31, 0x61, 0x0E, 0x07, 0xA8, 0x64, 0x70, 0x27 }, /* 4: Flute */
    { 0x32, 0x21, 0x1E, 0x06, 0xE0, 0x76, 0x00, 0x28 }, /* 5: Clarinet */
    { 0x31, 0x22, 0x16, 0x05, 0xE0, 0x71, 0x00, 0x18 }, /* 6: Oboe */
    { 0x21, 0x61, 0x1D, 0x07, 0x82, 0x81, 0x10, 0x07 }, /* 7: Trumpet */
    { 0x23, 0x21, 0x2D, 0x14, 0xA2, 0x72, 0x00, 0x07 }, /* 8: Organ */
    { 0x61, 0x61, 0x1B, 0x06, 0x64, 0x65, 0x10, 0x17 }, /* 9: Horn */
    { 0x41, 0x61, 0x0B, 0x18, 0x85, 0xF0, 0x81, 0x07 }, /* 10: Synthesizer */
    { 0x13, 0x01, 0x83, 0x11, 0xFA, 0xE4, 0x10, 0x04 }, /* 11: Harpsichord */
    { 0x17, 0xC1, 0x24, 0x07, 0xF8, 0xF8, 0x22, 0x12 }, /* 12: Vibraphone */
    { 0x61, 0x50, 0x0C, 0x05, 0xC2, 0xF5, 0x20, 0x42 }, /* 13: Synth Bass */
    { 0x01, 0x01, 0x55, 0x03, 0xC9, 0x95, 0x03, 0x02 }, /* 14: Acoustic Bass */
    { 0x61, 0x41, 0x89, 0x03, 0xF1, 0xE4, 0x40, 0x13 }, /* 15: Electric Guitar */
};

static const float opll_mult[16] = {
    0.5f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f,
    8.0f, 9.0f, 10.0f, 10.0f, 12.0f, 12.0f, 15.0f, 15.0f,
};

typedef struct {
    float phase_m, phase_c;
    float env_m, env_c;
    uint8_t state_m, state_c;           /* 0=off, 1=attack, 2=decay, 3=sustain, 4=release */
    float fb_prev;
    bool key_on;
} opll_ch_t;

static struct {
    bool active;
    uint8_t reg[0x40];
    opll_ch_t ch[9];
    uint32_t rng;
    float bd_env, sd_env, hh_env, tom_env, cym_env;
    float bd_phase, tom_phase;
} opll = { .rng = 1 };

static void opll_synth_write(uint8_t r, uint8_t v)
{
    uint8_t old = opll.reg[r];
    opll.reg[r] = v;
    if (r >= 0x10 || r == 0x0E) {
        opll.active = true;
    }
    if (r >= 0x20 && r <= 0x28) {
        int c = r - 0x20;
        bool on = (v & 0x10) != 0;
        if (on && !opll.ch[c].key_on) {
            opll.ch[c].state_m = 1;
            opll.ch[c].state_c = 1;
            opll.ch[c].env_m = 0.0f;
            opll.ch[c].env_c = 0.0f;
            opll.ch[c].phase_m = 0.0f;
            opll.ch[c].phase_c = 0.0f;
        } else if (!on && opll.ch[c].key_on) {
            opll.ch[c].state_m = 4;
            opll.ch[c].state_c = 4;
        }
        opll.ch[c].key_on = on;
    } else if (r == 0x0E && (v & 0x20)) {
        uint8_t trig = v & ~old;
        if (trig & 0x10) { opll.bd_env = 1.0f; opll.bd_phase = 0.0f; }
        if (trig & 0x08) { opll.sd_env = 1.0f; }
        if (trig & 0x04) { opll.tom_env = 1.0f; opll.tom_phase = 0.0f; }
        if (trig & 0x02) { opll.cym_env = 1.0f; }
        if (trig & 0x01) { opll.hh_env = 1.0f; }
    }
}

static inline float opll_rate(uint8_t r4, float base)
{
    if (r4 == 0) {
        return 0.0f;
    }
    return base * (float)(1u << (r4 > 14 ? 14 : r4)) / 16384.0f;
}

static void opll_env_step(uint8_t *state, float *env, uint8_t ar, uint8_t dr, uint8_t sl, uint8_t rr, bool perc)
{
    float sustain = powf(10.0f, -(float)sl * 3.0f / 20.0f);
    switch (*state) {
    case 1: /* attack */
        if (ar == 15) {
            *env = 1.0f;
            *state = 2;
        } else {
            *env += opll_rate(ar, 0.08f);
            if (*env >= 1.0f) {
                *env = 1.0f;
                *state = 2;
            }
        }
        break;
    case 2: /* decay */
        *env -= opll_rate(dr, 0.012f);
        if (*env <= sustain) {
            *env = sustain;
            *state = perc ? 4 : 3;
        }
        break;
    case 3: /* sustain */
        break;
    case 4: /* release */
        *env -= opll_rate(rr ? rr : 5, 0.015f);
        if (*env <= 0.0005f) {
            *env = 0.0f;
            *state = 0;
        }
        break;
    default:
        *env = 0.0f;
        break;
    }
}

static int32_t opll_sample(void)
{
    if (!opll.active) {
        return 0;
    }
    const float TWO_PI = 6.2831853f;
    /* OPLL native Fs = 49715.9 Hz, output Fs = 31960 Hz */
    const float F_SCALE = (49715.9f / (float)MSX_AUDIO_HZ) / 524288.0f;
    bool rhythm = (opll.reg[0x0E] & 0x20) != 0;
    int melodic = rhythm ? 6 : 9;
    float acc = 0.0f;

    for (int c = 0; c < melodic; c++) {
        opll_ch_t *ch = &opll.ch[c];
        if (ch->state_c == 0) {
            continue;
        }
        uint8_t inst = opll.reg[0x30 + c] >> 4;
        uint8_t vol = opll.reg[0x30 + c] & 0x0F;
        const uint8_t *p = inst == 0 ? &opll.reg[0] : opll_rom_patch[inst - 1];

        uint16_t fnum = (uint16_t)(opll.reg[0x10 + c] | ((opll.reg[0x20 + c] & 1) << 8));
        uint8_t blk = (opll.reg[0x20 + c] >> 1) & 7;
        bool sus = (opll.reg[0x20 + c] & 0x20) != 0;
        float base_step = (float)fnum * (float)(1u << blk) * F_SCALE;

        opll_env_step(&ch->state_m, &ch->env_m, p[4] >> 4, p[4] & 15, p[6] >> 4, p[6] & 15, (p[0] & 0x20) == 0);
        opll_env_step(&ch->state_c, &ch->env_c, p[5] >> 4, p[5] & 15, p[7] >> 4,
                      sus ? 5 : (p[7] & 15), (p[1] & 0x20) == 0);

        ch->phase_m += base_step * opll_mult[p[0] & 15];
        if (ch->phase_m >= 1.0f) ch->phase_m -= (int)ch->phase_m;
        ch->phase_c += base_step * opll_mult[p[1] & 15];
        if (ch->phase_c >= 1.0f) ch->phase_c -= (int)ch->phase_c;

        uint8_t fb = p[3] & 7;
        float fb_mod = fb ? ch->fb_prev * (float)(1u << fb) * 0.06f : 0.0f;
        float m_sin = sinf(TWO_PI * ch->phase_m + fb_mod);
        if ((p[3] & 0x08) && m_sin < 0.0f) m_sin = 0.0f; /* half-sine */
        ch->fb_prev = m_sin;

        uint8_t tl = p[2] & 0x3F;
        float mod_gain = ch->env_m * powf(10.0f, -(float)tl * 0.75f / 20.0f) * 3.5f;
        float c_sin = sinf(TWO_PI * ch->phase_c + m_sin * mod_gain);
        if ((p[3] & 0x10) && c_sin < 0.0f) c_sin = 0.0f;

        float car_gain = ch->env_c * powf(10.0f, -(float)vol * 3.0f / 20.0f);
        acc += c_sin * car_gain;
    }

    if (rhythm) {
        opll.rng = opll.rng * 1664525u + 1013904223u;
        float noise = ((int32_t)(opll.rng >> 16) - 32768) / 32768.0f;
        if (opll.bd_env > 0.001f) {
            opll.bd_phase += (55.0f + 120.0f * opll.bd_env) / (float)MSX_AUDIO_HZ;
            if (opll.bd_phase >= 1.0f) opll.bd_phase -= 1.0f;
            acc += sinf(TWO_PI * opll.bd_phase) * opll.bd_env * 1.4f;
            opll.bd_env *= 0.9992f;
        }
        if (opll.sd_env > 0.001f) {
            acc += noise * opll.sd_env * 0.9f;
            opll.sd_env *= 0.9985f;
        }
        if (opll.hh_env > 0.001f) {
            acc += noise * opll.hh_env * 0.55f;
            opll.hh_env *= 0.996f;
        }
        if (opll.tom_env > 0.001f) {
            opll.tom_phase += (140.0f + 80.0f * opll.tom_env) / (float)MSX_AUDIO_HZ;
            if (opll.tom_phase >= 1.0f) opll.tom_phase -= 1.0f;
            acc += sinf(TWO_PI * opll.tom_phase) * opll.tom_env;
            opll.tom_env *= 0.9988f;
        }
        if (opll.cym_env > 0.001f) {
            acc += noise * opll.cym_env * 0.7f;
            opll.cym_env *= 0.9993f;
        }
    }
    return (int32_t)(acc * 2600.0f);
}

static void synth_write(uint16_t reg, uint8_t value)
{
    if (reg < 14) {
        ren.reg[reg] = value;
        if (reg == 13) {
            ren.env_count = 0;
            ren.env_pos = 0;
            ren.env_attack = (value & 0x04) != 0;
            ren.env_holding = 0;
        }
        return;
    }
    if (reg == EV_CLICK) {
        ren.click = value ? 3000 : 0;
        return;
    }
    if (reg >= EV_OPLL) {
        opll_synth_write((uint8_t)(reg - EV_OPLL), value);
        return;
    }
    int r = reg - EV_SCC;
    if (r < 0x80) {
        ren.wave[r >> 5][r & 31] = (int8_t)value;
    } else if (r < 0x8A) {
        int ch = (r - 0x80) >> 1;
        if (r & 1) {
            ren.freq[ch] = (ren.freq[ch] & 0xFF) | ((value & 15) << 8);
        } else {
            ren.freq[ch] = (ren.freq[ch] & 0xF00) | value;
        }
        scc_step(ch);
    } else if (r < 0x8F) {
        ren.vol[r - 0x8A] = value & 15;
    } else {
        ren.enable = value & 0x1F;
    }
}

static inline uint8_t env_level(void)
{
    uint8_t p = ren.env_holding ? ren.env_hold_value : ren.env_attack ? ren.env_pos : 31 - ren.env_pos;
    return p >> 1;
}

static inline void env_advance(uint32_t ticks)
{
    if (ren.env_holding) {
        return;
    }
    uint32_t ep = ren.reg[11] | (ren.reg[12] << 8);
    ep = ep ? ep : 1;
    ren.env_count += ticks;
    while (ren.env_count >= ep && !ren.env_holding) {
        ren.env_count -= ep;
        if (++ren.env_pos > 31) {
            uint8_t shape = ren.reg[13];
            bool cont = shape & 0x08, att = shape & 0x04, alt = shape & 0x02, hold = shape & 0x01;
            ren.env_pos = 0;
            if (!cont) {
                ren.env_holding = 1;
                ren.env_hold_value = 0;
            } else if (hold) {
                ren.env_holding = 1;
                ren.env_hold_value = (alt ^ att) ? 31 : 0;
            } else if (alt) {
                ren.env_attack ^= 1;
            }
        }
    }
}

static inline void noise_advance(uint32_t ticks)
{
    uint32_t np = ren.reg[6] ? ren.reg[6] * 2 : 2;
    ren.noise_count += ticks;
    while (ren.noise_count >= np) {
        ren.noise_count -= np;
        uint32_t bit = (ren.lfsr ^ (ren.lfsr >> 3)) & 1;
        ren.lfsr = (ren.lfsr >> 1) | (bit << 16);
    }
    ren.noise_out = ren.lfsr & 1;
}

static inline uint32_t tone_advance(int ch, uint32_t ticks)
{
    uint32_t period = ren.reg[ch * 2] | (ren.reg[ch * 2 + 1] << 8);
    period = period ? period : 1;
    uint32_t count = ren.tone_count[ch];
    if (count >= period) {
        count = period - 1;
    }
    uint8_t out = ren.tone_out[ch];
    uint32_t high = 0;
    while (ticks) {
        uint32_t to_toggle = period - count;
        if (to_toggle > ticks) {
            high += out ? ticks : 0;
            count += ticks;
            break;
        }
        high += out ? to_toggle : 0;
        ticks -= to_toggle;
        count = 0;
        out ^= 1;
    }
    ren.tone_count[ch] = count;
    ren.tone_out[ch] = out;
    return high;
}

static inline int16_t clip16(int32_t v)
{
    return v < -32768 ? -32768 : v > 32767 ? 32767 : v;
}

static void MSX_HOT render_span(int16_t *dst, int n)
{
    uint8_t mixer = ren.reg[7];
    bool scc = ren.enable != 0;
    for (int i = 0; i < n; i++) {
        env_advance(TICKS_PER_SAMPLE);
        noise_advance(TICKS_PER_SAMPLE);
        uint8_t env = env_level();
        int32_t sum = 0;
        for (int c = 0; c < 3; c++) {
            bool tone_off = (mixer >> c) & 1;
            bool noise_off = (mixer >> (c + 3)) & 1;
            uint32_t high = tone_off ? TICKS_PER_SAMPLE : tone_advance(c, TICKS_PER_SAMPLE);
            if ((noise_off || ren.noise_out) && high) {
                uint8_t vol = ren.reg[8 + c];
                sum += ay_level[(vol & 0x10) ? env : vol & 15] * high / TICKS_PER_SAMPLE;
            }
        }
        if (scc) {
            for (int c = 0; c < 5; c++) {
                ren.phase[c] += ren.step[c];
                if ((ren.enable >> c) & 1) {
                    sum += ren.wave[c < 4 ? c : 3][(ren.phase[c] >> 16) & 31] * ren.vol[c] * 2;
                }
            }
        }
        sum += opll_sample();
        sum += ren.click;
        ren.dc += ((sum << 8) - ren.dc) >> 10;
        int16_t s = clip16(sum - (ren.dc >> 8));
        *dst++ = s;
        *dst++ = s;
    }
}

int MSX_HOT msx_audio_render(int16_t *dst, int frames)
{
    uint64_t limit = __atomic_load_n(&ay.now, __ATOMIC_ACQUIRE);
    if (ren.pos + frames > limit) {
        frames = limit > ren.pos ? limit - ren.pos : 0;
    }
    int done = 0;
    while (done < frames) {
        uint32_t tail = ay.tail;
        uint32_t head = __atomic_load_n(&ay.head, __ATOMIC_ACQUIRE);
        while (tail != head && ay.queue[tail % EVENT_QUEUE].time <= ren.pos) {
            synth_write(ay.queue[tail % EVENT_QUEUE].reg, ay.queue[tail % EVENT_QUEUE].value);
            tail++;
        }
        __atomic_store_n(&ay.tail, tail, __ATOMIC_RELEASE);
        int n = frames - done;
        if (tail != head) {
            uint64_t next = ay.queue[tail % EVENT_QUEUE].time;
            if (next - ren.pos < (uint64_t)n) {
                n = next - ren.pos;
            }
        }
        render_span(dst + done * 2, n);
        ren.pos += n;
        done += n;
    }
    return done;
}

int msx_audio_pending(void)
{
    return __atomic_load_n(&ay.now, __ATOMIC_ACQUIRE) - ren.pos;
}

void msx_audio_enable(bool enable)
{
    ay.enabled = enable;
    if (enable && ay.queue == NULL) {
        ay.queue = msx_alloc(EVENT_QUEUE * sizeof(audio_event_t));
    }
}

void audio_init(void)
{
    if (ay.enabled && ay.queue == NULL) {
        ay.queue = msx_alloc(EVENT_QUEUE * sizeof(audio_event_t));
    }
    ay.head = ay.tail = 0;
    uint64_t now = msx.clock / T_PER_SAMPLE;
    ay.now = now;
    memset(&ren, 0, sizeof(ren));
    ren.lfsr = 1;
    ren.pos = now;
    memset(&opll, 0, sizeof(opll));
    opll.rng = 1;
}
