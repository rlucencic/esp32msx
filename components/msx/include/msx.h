#pragma once

/*
 * MSX1 and MSX2, platform independent: the Z80 (esp32emu's core, with the
 * MSX's wait state on every M1 cycle), the slots, the PPI and keyboard,
 * the AY-3-8910, the TMS9918A (MSX1) or V9938 (MSX2) with its commands,
 * the memory mapper and the RP5C01 clock (MSX2), a WD2793 floppy interface
 * (Philips style, at $7FF8-$7FFF of the disk ROM), a Sunrise IDE hard disk
 * interface (Nextor) and ROM cartridges with their mappers and the SCC.
 *
 * The slots:
 *   0     BIOS + BASIC (32 KB)
 *   1     the cartridge
 *   2     Sunrise IDE with Nextor (page 1), when there's a hard disk
 *   3-0   RAM (MSX1: 64 KB; MSX2: a memory mapper)
 *   3-1   MSX2 SUB-ROM (page 0)
 *   3-2   disk ROM (page 1), with the floppy controller
 */
#include <stdbool.h>
#include <stdint.h>

/* The picture: the 512 hires pixels of a line (256-pixel modes drawn
 * twice) with 32 of border each side, 240 lines (192 or 212 shown, the
 * rest border)
 */
#define MSX_SCREEN_WIDTH    576
#define MSX_SCREEN_HEIGHT   240
#define MSX_CLOCK_HZ        3579545
#define MSX_AUDIO_HZ        31960       /* the clock / 112 */

#define MSX_FLOPPIES        2

typedef enum {
    MSX_MODEL_MSX1,
    MSX_MODEL_MSX2,
    MSX_MODEL_COUNT
} msx_model_t;

typedef struct {
    msx_model_t model;
    uint32_t ram_kb;            /* MSX2: the mapper's size (128 ... 4096); MSX1: 64 */
    bool hz50;                  /* 50 Hz video (TMS9929A; the V9938's NT bit held set), else 60 Hz */
    bool v9958;                 /* MSX2+ V9958 VDP (ID 2, YJK/YAE, R#25-R#27 hscroll) */
    const uint8_t *bios;        /* 32 KB */
    const uint8_t *sub_rom;     /* MSX2: 16 KB */
    const uint8_t *disk_rom;    /* 16 KB, or NULL: no floppy drives */
    const uint8_t *nextor;      /* the Sunrise IDE's 128 KB flash, or NULL */
    uint8_t *ram;               /* ram_kb KB, PSRAM */
    uint8_t *vram;              /* 128 KB */
    uint16_t *frame;            /* MSX_SCREEN_WIDTH * MSX_SCREEN_HEIGHT, RGB565 */
    void *(*alloc)(uint32_t bytes);     /* for disk images and cartridges (PSRAM) */
    void (*release)(void *p);
} msx_config_t;

bool msx_init(const msx_config_t *cfg);
void msx_reset(void);               /* power off and on */
void msx_run_frame(void);
int msx_screen_hz(void);            /* 50 or 60, as the VDP is set */
uint32_t msx_screen_signature(void);
const uint16_t *msx_line(int y);    /* a picture row */

/* Keys: row * 8 + column of the MSX keyboard matrix (international) */
enum {
    MSX_KEY_SHIFT = 6 * 8 + 0, MSX_KEY_CTRL, MSX_KEY_GRAPH, MSX_KEY_CAPS, MSX_KEY_CODE,
    MSX_KEY_F1, MSX_KEY_F2, MSX_KEY_F3,
    MSX_KEY_F4 = 7 * 8 + 0, MSX_KEY_F5, MSX_KEY_ESC, MSX_KEY_TAB, MSX_KEY_STOP, MSX_KEY_BS,
    MSX_KEY_SELECT, MSX_KEY_RETURN,
    MSX_KEY_SPACE = 8 * 8 + 0, MSX_KEY_HOME, MSX_KEY_INS, MSX_KEY_DEL, MSX_KEY_LEFT, MSX_KEY_UP,
    MSX_KEY_DOWN, MSX_KEY_RIGHT,
    MSX_KEY_COUNT = 11 * 8
};
void msx_key(int key, bool down);
/* The matrix key and whether it needs SHIFT for an ASCII character; -1 if none */
int msx_ascii_key(char c, bool *shift);
/* Type text: one key every few frames ('\n' is RETURN), after what's still
 * being typed (1024 characters waiting at most: the rest left out)
 */
void msx_type(const char *text);
/* Whether a key of typed text is still to come or still down */
bool msx_typing(void);

/* Joystick port 1 or 2: bits 0 up, 1 down, 2 left, 3 right, 4 trigger A, 5 trigger B */
void msx_joystick(int port, uint8_t bits);

/* Floppy drives A: and B: (.dsk: 360 or 720 KB raw sectors) */
bool msx_floppy_insert(int drive, const char *path);
void msx_floppy_eject(int drive);
const char *msx_floppy_path(int drive);
bool msx_floppy_write_protected(int drive);
bool msx_floppy_flush(void);        /* written sectors back into the files */
bool msx_floppy_create(const char *path, uint32_t bytes);   /* a formatted blank disk */

/* The hard disk (a raw image of 512-byte sectors, partitioned for Nextor):
 * takes effect at the next start
 */
bool msx_hd_insert(const char *path);
void msx_hd_eject(void);
const char *msx_hd_path(void);
bool msx_hd_flush(void);
bool msx_hd_create(const char *path, uint32_t bytes);       /* MBR + one FAT16 partition */

/* A disk's free space and size in bytes as its FAT counts them (the data
 * area; the hard disk's FAT partitions added up), read from the image now:
 * not while msx_run_frame() runs on another task. False when empty or not
 * FAT.
 */
bool msx_floppy_space(int drive, uint64_t *free_bytes, uint64_t *size);
bool msx_hd_space(uint64_t *free_bytes, uint64_t *size);

/* The cartridges (.rom): n 0 in slot 1, 1 in slot 2 (while no hard disk
 * puts the Sunrise IDE there). Each takes effect at the next start.
 */
#define MSX_CARTS               2

bool msx_cart_insert(int n, const char *path);
void msx_cart_eject(int n);
const char *msx_cart_path(int n);
const char *msx_cart_type(int n);   /* "ASCII 16", ... */
/* The mapper: 0 guessed from the code (plain up to 64 KB), 1 ASCII 8,
 * 2 ASCII 16, 3 Konami, 4 Konami SCC (any size then). At the next start. */
void msx_cart_mapper(int n, int mapper);
bool msx_cart_chosen(int n);        /* its mapper was chosen, not guessed */

/* Sound: 16-bit stereo at MSX_AUDIO_HZ, rendered on another task */
void msx_audio_enable(bool enable);
int msx_audio_render(int16_t *dst, int frames);
int msx_audio_pending(void);

typedef struct {
    uint32_t frames;
    uint16_t pc;
    uint8_t slots;              /* PPI port A */
    uint8_t vdp_mode;
    int floppy_track[MSX_FLOPPIES];
    uint32_t floppy_reads[MSX_FLOPPIES], floppy_writes[MSX_FLOPPIES];
    bool floppy_busy[MSX_FLOPPIES];
    uint32_t hd_reads, hd_writes;
    bool hd_busy;
    /* For the web page (copies, read while the emulation runs): */
    uint8_t im;                 /* the Z80's interrupt mode */
    bool ei;                    /* ... its interrupts enabled (IFF1) */
    uint8_t subslots[4];        /* the secondary slot registers ($FFFF of each slot) */
    uint8_t expanded;           /* bit n: slot n is expanded */
    uint8_t empty;              /* bit n: nothing in page n's slot */
    uint8_t mapper[4];          /* MSX2: the mapper's segment in each page */
    uint16_t segments;          /* ... its 16 KB segments */
    uint8_t ppi_c;              /* PPI port C: keyboard row, CAPS lamp (bit 6, 0: on), click */
    uint8_t cart_bank_kb;       /* a MegaROM's banks: 8 or 16 KB; 0 none */
    uint8_t cart_banks[4];      /* ... at $4000, $6000, $8000, $A000 (16 KB: $4000, $8000) */
} msx_status_t;
void msx_get_status(msx_status_t *s);

/* For the web page: the video chip's registers and palette now */
typedef struct {
    bool v9938;
    uint8_t mode;               /* M1-M5 as the console's "VDP mode" */
    uint8_t reg[24];            /* R#0-R#23 */
    uint32_t palette[16];       /* 0xRRGGBB */
    int lines;                  /* a frame's: 262 (60 Hz) or 313 (50 Hz) */
} msx_video_t;
void msx_get_video(msx_video_t *v);

/* For the web page: the sound chips' registers now */
typedef struct {
    uint8_t ay[14];             /* the AY-3-8910's registers 0-13 */
    bool scc;                   /* an SCC cartridge is in */
    uint16_t scc_freq[5];       /* its channels' periods (12 bits) */
    uint8_t scc_volume[5];
    uint8_t scc_on;             /* bits 0-4: channels on */
    bool click;                 /* the key click's level */
} msx_sound_t;
void msx_get_sound(msx_sound_t *s);

/* Cassette (.CAS) 1200-baud FSK playback on PSG R14 bit 7, controlled by PPI C4 motor */
bool msx_cas_insert(const char *path);
void msx_cas_eject(void);
const char *msx_cas_path(void);
void msx_cas_rewind(void);
