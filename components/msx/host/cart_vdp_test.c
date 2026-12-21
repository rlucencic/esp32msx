/*
 * Host unit test for MSX MegaROM mappers (ASCII 8, Konami SCC) and V9938
 * command blits (HMMV, HMMM, LMMM XOR), vertical scroll (R#23), and sprite
 * overflow (S#0 bit 6).
 */
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include "msx_internal.h"

msx_t msx;
slot_t slots[4][4];
uint8_t msx_unmapped[8192];
uint8_t msx_sink[8192];

void memory_update(void) {}
void msx_host_hook(void) {}
void *msx_alloc(uint32_t bytes) { return calloc(1, bytes); }
void msx_release(void *p) { free(p); }

static int s_checks, s_failed;
static void check(bool ok, const char *name)
{
    s_checks++;
    if (!ok) {
        s_failed++;
        printf("FAIL: %s\n", name);
    }
}

static uint8_t slot1_read(uint16_t a)
{
    slot_t *s = &slots[1][0];
    uint8_t *p = s->rd[a >> 13];
    return p ? p[a & 0x1FFF] : (s->read ? s->read(a) : 0xFF);
}

static void slot1_write(uint16_t a, uint8_t v)
{
    slot_t *s = &slots[1][0];
    if (s->write) {
        s->write(a, v);
    }
}

static bool load_megarom(char *path, int banks, bool konami_scc)
{
    size_t sz = (size_t)banks * 8192u;
    uint8_t *buf = calloc(1, sz);
    if (!buf) return false;
    buf[0] = 'A';
    buf[1] = 'B';
    /* Seed fMSX mapper-detection heuristic with LD (addr),A opcodes (0x32 lo hi) */
    size_t pos = 0x20;
    for (int i = 0; i < 16; i++) {
        uint16_t reg = konami_scc ? (uint16_t)(0x5000 + (i & 3) * 0x2000)
                                  : (uint16_t)(0x6000 + (i & 3) * 0x0800);
        buf[pos++] = 0x32;
        buf[pos++] = (uint8_t)(reg & 0xFF);
        buf[pos++] = (uint8_t)(reg >> 8);
    }
    /* Stamp unique marker byte at offset 0x100 of each 8 KB bank */
    for (int b = 0; b < banks; b++) {
        buf[b * 8192 + 0x100] = (uint8_t)(0xA0 + b);
    }
    int fd = mkstemp(path);
    bool ok = false;
    if (fd >= 0) {
        bool written = write(fd, buf, sz) == (ssize_t)sz;
        close(fd);
        ok = written && msx_cart_insert(0, path);
        unlink(path);
    }
    free(buf);
    return ok;
}

static void vdp_set_reg(uint8_t r, uint8_t v)
{
    vdp_write(1, v);
    vdp_write(1, (uint8_t)(0x80u | r));
}

static void test_megaroms(void)
{
    memset(msx_unmapped, 0xFF, sizeof(msx_unmapped));
    char p_a8[] = "/tmp/msx-ascii8-XXXXXX";
    char p_scc[] = "/tmp/msx-scc-XXXXXX";

    /* 1. ASCII 8 (128 KB = 16 x 8 KB banks) */
    check(load_megarom(p_a8, 16, false), "ASCII 8 MegaROM inserts");
    cart_setup(0, &slots[1][0]);
    cart_reset();
    check(strcmp(msx_cart_type(0), "ASCII 8") == 0, "ASCII 8 mapper auto-detected");
    slot1_write(0x6000, 3);
    slot1_write(0x6800, 5);
    slot1_write(0x7000, 6);
    slot1_write(0x7800, 7);
    check(slot1_read(0x4100) == 0xA3 && slot1_read(0x6100) == 0xA5 &&
          slot1_read(0x8100) == 0xA6 && slot1_read(0xA100) == 0xA7,
          "ASCII 8 switches all four 8 KB windows");
    msx_cart_eject(0);

    /* 2. Konami SCC (128 KB = 16 x 8 KB banks) */
    check(load_megarom(p_scc, 16, true), "Konami SCC MegaROM inserts");
    cart_setup(0, &slots[1][0]);
    cart_reset();
    check(strcmp(msx_cart_type(0), "Konami SCC") == 0, "Konami SCC mapper auto-detected");
    slot1_write(0x5000, 2);
    slot1_write(0x7000, 4);
    slot1_write(0x9000, 9);
    slot1_write(0xB000, 12);
    check(slot1_read(0x4100) == 0xA2 && slot1_read(0x6100) == 0xA4 &&
          slot1_read(0x8100) == 0xA9 && slot1_read(0xA100) == 0xAC,
          "Konami SCC switches all four 8 KB windows");

    /* Map SCC at $9800-$98FF by writing 0x3F to $9000 */
    msx_audio_enable(true);
    audio_init();
    scc_reset();
    slot1_write(0x9000, 0x3F);
    for (int i = 0; i < 32; i++) {
        slot1_write(0x9800 + i, i < 16 ? 0x7e : 0x82);
    }
    slot1_write(0x9880, 0x55);
    slot1_write(0x988A, 15);
    slot1_write(0x988F, 1);
    msx_sound_t sound;
    msx_get_sound(&sound);
    check(slot1_read(0x9800) == 0x7E && slot1_read(0x9880) == 0xFF &&
          sound.scc && sound.scc_freq[0] == 0x55 && sound.scc_on == 1,
          "SCC waveform is readable, frequency is write-only");
    int16_t samples[256 * 2];
    msx.clock += T_PER_SAMPLE * 256;
    audio_frame_end();
    int n = msx_audio_render(samples, 256);
    int low = 0, high = 0;
    for (int i = 0; i < n; i++) {
        if (samples[2 * i] < low) low = samples[2 * i];
        if (samples[2 * i] > high) high = samples[2 * i];
    }
    check(n == 256 && low < 0 && high > 0, "SCC channel 1 renders both halves of a square wave");
    msx_audio_enable(false);
    msx_cart_eject(0);
}

static void test_v9938_commands_and_scroll(void)
{
    msx.cfg.vram = calloc(1, VRAM_SIZE);
    vdp_init(true, true);
    vdp_reset();

    /* Switch V9938 to SCREEN 5 (G4: M5..M1 = 00110 -> R#0 bit 2=1, bit 1=1 -> 0x06; R#1 = 0x60) */
    vdp_set_reg(0, 0x06);
    vdp_set_reg(1, 0x60);
    vdp_set_reg(23, 16); /* vertical scroll = 16 lines */
    check(vdp_reg(23) == 16, "V9938 R#23 vertical scroll register stored");

    /* HMMV (0xC0): fill 8x4 pixels at (0, 0) with color byte 0x55 (pixels 5, 5) */
    vdp_set_reg(36, 0); vdp_set_reg(37, 0);   /* DX = 0 */
    vdp_set_reg(38, 0); vdp_set_reg(39, 0);   /* DY = 0 */
    vdp_set_reg(40, 8); vdp_set_reg(41, 0);   /* NX = 8 */
    vdp_set_reg(42, 4); vdp_set_reg(43, 0);   /* NY = 4 */
    vdp_set_reg(44, 0x55);                    /* CLR = 0x55 */
    vdp_set_reg(45, 0x00);                    /* ARG = +X, +Y */
    vdp_set_reg(46, 0xC0);                    /* HMMV */
    check(vdp_peek(0) == 0x55 && vdp_peek(3) == 0x55 && vdp_peek(3 * 128) == 0x55,
          "V9938 HMMV fills 8x4 block in SCREEN 5 VRAM");

    /* HMMM (0xD0): copy 8x4 pixels from (0, 0) to (16, 8) -> byte offset 8*128 + 8 */
    vdp_set_reg(32, 0); vdp_set_reg(33, 0);   /* SX = 0 */
    vdp_set_reg(34, 0); vdp_set_reg(35, 0);   /* SY = 0 */
    vdp_set_reg(36, 16); vdp_set_reg(37, 0);  /* DX = 16 */
    vdp_set_reg(38, 8); vdp_set_reg(39, 0);   /* DY = 8 */
    vdp_set_reg(40, 8); vdp_set_reg(41, 0);   /* NX = 8 */
    vdp_set_reg(42, 4); vdp_set_reg(43, 0);   /* NY = 4 */
    vdp_set_reg(45, 0x00);
    vdp_set_reg(46, 0xD0);                    /* HMMM */
    check(vdp_peek(8 * 128 + 8) == 0x55 && vdp_peek(11 * 128 + 11) == 0x55,
          "V9938 HMMM copies 8x4 block to (16, 8)");

    /* LMMM (0x93 = LMMM + XOR): XOR (0, 0) [0x55] onto (16, 8) [0x55] -> 0x00 */
    vdp_set_reg(32, 0); vdp_set_reg(33, 0);
    vdp_set_reg(34, 0); vdp_set_reg(35, 0);
    vdp_set_reg(36, 16); vdp_set_reg(37, 0);
    vdp_set_reg(38, 8); vdp_set_reg(39, 0);
    vdp_set_reg(40, 8); vdp_set_reg(41, 0);
    vdp_set_reg(42, 4); vdp_set_reg(43, 0);
    vdp_set_reg(45, 0x00);
    vdp_set_reg(46, 0x93);                    /* LMMM XOR */
    check(vdp_peek(8 * 128 + 8) == 0x00 && vdp_peek(11 * 128 + 11) == 0x00,
          "V9938 LMMM XOR clears overlapping destination pixels");

    /* Scroll a coloured scanline into view. Place nine sprites at Y=15 so
     * the first visible line (source line 16) exceeds mode 2's limit. */
    static uint16_t frame[MSX_SCREEN_WIDTH * MSX_SCREEN_HEIGHT];
    msx.cfg.frame = frame;
    vdp_set_reg(5, 0x7c);
    vdp_set_reg(2, 0x1f);
    memset(msx.cfg.vram + 16 * 128, 0x55, 128);
    for (int i = 0; i < 9; i++) msx.cfg.vram[0x3e00 + 4 * i] = 15;
    msx.cfg.vram[0x3e00 + 4 * 9] = 216;
    int top = (MSX_SCREEN_HEIGHT - 192) / 2;
    for (int line = 0; line <= top + 1; line++) vdp_line(line);
    check(frame[top * MSX_SCREEN_WIDTH + 64] != frame[(top + 1) * MSX_SCREEN_WIDTH + 64],
          "R#23 brings scanline 16 to the top of the display");
    check((vdp_status_reg(0) & 0x5f) == 0x48, "sprite overflow reports the ninth sprite");
    free(msx.cfg.vram);
}

int main(void)
{
    test_megaroms();
    test_v9938_commands_and_scroll();
    printf("cart_vdp_test  %d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
