/*
 * ROM cartridges in slots 1 and 2 (the second while no hard disk puts the
 * Sunrise IDE there): plain ROMs of up to 64 KB, placed by their header,
 * and the MegaROM mappers, guessed from the code as fMSX does (counting
 * LD (nnnn),A to each kind's bank registers) unless one is chosen
 * (msx_cart_mapper(): the setup screen's Mapper row for slot 1):
 *   ASCII 8      8 KB banks at $4000-$BFFF, registers $6000/$6800/$7000/$7800
 *   ASCII 16     16 KB banks at $4000, $8000, registers $6000/$7000
 *   Konami       8 KB banks, $4000 fixed, registers $6000/$8000/$A000
 *   Konami SCC   8 KB banks, registers $5000/$7000/$9000/$B000; bank 3F
 *                written at $9000 shows the SCC at $9800-$98FF
 */
#include <stdlib.h>
#include <string.h>
#include "msx_internal.h"

enum { CART_PLAIN, CART_ASCII8, CART_ASCII16, CART_KONAMI, CART_KONAMI_SCC };

static const char *const type_names[] = { "Plain", "ASCII 8", "ASCII 16", "Konami", "Konami SCC" };

typedef struct {
    char path[192];
    uint8_t *rom;
    uint32_t size;
    uint32_t banks;             /* 8 KB banks (a power of two) */
    int type;
    int base;                   /* plain: first block */
    uint8_t bank[4];            /* blocks 2-5 ($4000-$BFFF) */
    bool scc;                   /* the SCC is mapped (one SCC: both share it) */
    slot_t *slot;
} cart_t;

static cart_t carts[MSX_CARTS];
static int s_mapper[MSX_CARTS];         /* 0: guessed, else the type chosen */

bool cart_present(int n)
{
    return carts[n].rom != NULL;
}

static uint8_t *block(const cart_t *c, int b)
{
    return c->rom + (uint32_t)(b & (c->banks - 1)) * 0x2000;
}

static void banks_update(cart_t *c)
{
    slot_t *s = c->slot;
    if (c->type == CART_ASCII16) {
        for (int i = 0; i < 2; i++) {
            s->rd[2 + i * 2] = block(c, c->bank[i] * 2);
            s->rd[3 + i * 2] = block(c, c->bank[i] * 2 + 1);
        }
    } else {
        for (int i = 0; i < 4; i++) {
            s->rd[2 + i] = block(c, c->bank[i]);
        }
    }
    if (c->type == CART_KONAMI_SCC && c->scc) {
        s->rd[4] = NULL;                    /* $8000-$9FFF: the SCC in it */
    }
    for (int b = 2; b < 6; b++) {
        s->wr[b] = NULL;                    /* bank registers */
    }
    memory_update();
}

static uint8_t mapper_read(cart_t *c, uint16_t a)
{
    if (c->type == CART_KONAMI_SCC && c->scc && a >= 0x9800 && a < 0xA000) {
        return scc_read(a);
    }
    if (a >= 0x4000 && a < 0xC000) {
        int i = (a - 0x4000) >> 13;
        if (c->type == CART_ASCII16) {
            return block(c, c->bank[i >> 1] * 2 + (i & 1))[a & 0x1FFF];
        }
        return block(c, c->bank[i])[a & 0x1FFF];
    }
    return 0xFF;
}

static void mapper_write(cart_t *c, uint16_t a, uint8_t v)
{
    switch (c->type) {
    case CART_ASCII8:
        if (a >= 0x6000 && a < 0x8000) {
            c->bank[(a >> 11) & 3] = v;
            banks_update(c);
        }
        break;
    case CART_ASCII16:
        if (a >= 0x6000 && a < 0x6800) {
            c->bank[0] = v;
            banks_update(c);
        } else if (a >= 0x7000 && a < 0x7800) {
            c->bank[1] = v;
            banks_update(c);
        }
        break;
    case CART_KONAMI:
        if (a >= 0x6000 && a < 0xC000) {
            c->bank[(a - 0x4000) >> 13] = v;
            banks_update(c);
        }
        break;
    case CART_KONAMI_SCC:
        if (c->scc && a >= 0x9800 && a < 0xA000) {
            scc_write(a, v);
            return;
        }
        if ((a & 0x1800) == 0x1000 && a >= 0x5000 && a < 0xC000) {
            int i = (a - 0x4000) >> 13;
            c->bank[i] = v;
            if (i == 2) {
                c->scc = (v & 0x3F) == 0x3F;
            }
            banks_update(c);
        }
        break;
    default:
        break;
    }
}

/* The slots' functions: one pair for each cartridge */
static uint8_t read0(uint16_t a) { return mapper_read(&carts[0], a); }
static uint8_t read1(uint16_t a) { return mapper_read(&carts[1], a); }
static void write0(uint16_t a, uint8_t v) { mapper_write(&carts[0], a, v); }
static void write1(uint16_t a, uint8_t v) { mapper_write(&carts[1], a, v); }

static int guess(const uint8_t *rom, uint32_t size)
{
    int count[5] = { 0 };
    for (uint32_t i = 0; i + 2 < size; i++) {
        if (rom[i] != 0x32) {
            continue;
        }
        switch (rom[i + 1] | (rom[i + 2] << 8)) {
        case 0x5000: case 0x9000: case 0xB000:
            count[CART_KONAMI_SCC]++;
            break;
        case 0x4000: case 0x8000: case 0xA000:
            count[CART_KONAMI]++;
            break;
        case 0x6800: case 0x7800:
            count[CART_ASCII8]++;
            break;
        case 0x6000:
            count[CART_KONAMI]++;
            count[CART_ASCII8]++;
            count[CART_ASCII16]++;
            break;
        case 0x7000:
            count[CART_KONAMI_SCC]++;
            count[CART_ASCII8]++;
            count[CART_ASCII16]++;
            break;
        case 0x77FF:
            count[CART_ASCII16]++;
            break;
        default:
            break;
        }
    }
    static const int order[] = { CART_KONAMI_SCC, CART_KONAMI, CART_ASCII8, CART_ASCII16 };
    int best = CART_ASCII8;
    for (int i = 0; i < 4; i++) {
        if (count[order[i]] > count[best]) {
            best = order[i];
        }
    }
    /* $6000/$7000 alone are ASCII 16's: ASCII 8 also writes $6800/$7800 */
    if (best == CART_ASCII8 && count[CART_ASCII16] >= count[CART_ASCII8]) {
        best = CART_ASCII16;
    }
    return best;
}

void cart_setup(int n, slot_t *s)
{
    cart_t *c = &carts[n];
    c->slot = s;
    s->read = n ? read1 : read0;
    s->write = n ? write1 : write0;
    if (c->type != CART_PLAIN) {
        return;                             /* cart_reset() sets the banks */
    }
    /* Plain: 8 KB twice, 16 KB, 32 KB from the header's page, 48/64 KB from 0 */
    int blocks = (c->size + 0x1FFF) / 0x2000;
    for (int b = 0; b < blocks && c->base + b < 8; b++) {
        s->rd[c->base + b] = c->rom + b * 0x2000;
    }
    if (blocks == 1) {
        s->rd[c->base + 1] = c->rom;
    }
}

void cart_reset(void)
{
    for (int n = 0; n < MSX_CARTS; n++) {
        cart_t *c = &carts[n];
        if (!c->rom || c->type == CART_PLAIN || !c->slot) {
            continue;
        }
        c->scc = false;
        for (int i = 0; i < 4; i++) {
            c->bank[i] = c->type == CART_ASCII8 || c->type == CART_ASCII16 ? 0 : i;
        }
        banks_update(c);
    }
}

/* Plain or a mapper, and a plain ROM's first block, from the image (and
 * the mapper chosen, if one is)
 */
static void decide(int n)
{
    cart_t *c = &carts[n];
    const uint8_t *rom = c->rom;
    uint32_t size = c->size;
    if (s_mapper[n] > CART_PLAIN && s_mapper[n] <= CART_KONAMI_SCC) {
        c->type = s_mapper[n];
    } else if (size <= 65536) {
        c->type = CART_PLAIN;
        uint16_t init = rom[2] | (rom[3] << 8);
        if (size <= 32768) {
            /* "AB" at the start: from $4000, or $8000 if it starts there */
            c->base = (rom[0] == 'A' && rom[1] == 'B' && init >= 0x8000 && init < 0xC000 && size <= 16384) ? 4 : 2;
            if (size > 16384 && !(rom[0] == 'A' && rom[1] == 'B') && rom[0x4000] == 'A' && rom[0x4001] == 'B') {
                c->base = 0;
            }
        } else {
            c->base = (rom[0] == 'A' && rom[1] == 'B') ? 2 : 0;
            if (c->base == 2 && size > 49152) {
                c->base = 0;
            }
        }
    } else {
        c->type = guess(rom, size);
    }
}

bool msx_cart_insert(int n, const char *path)
{
    msx_cart_eject(n);
    cart_t *c = &carts[n];
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return false;
    }
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (size < 8192 || size > 4 * 1024 * 1024) {
        fclose(fp);
        return false;
    }
    uint32_t alloc = 0x2000;
    while (alloc < (uint32_t)size) {
        alloc <<= 1;
    }
    uint8_t *rom = msx_alloc(alloc);
    if (rom == NULL) {
        fclose(fp);
        return false;
    }
    memset(rom, 0xFF, alloc);
    bool ok = fread(rom, 1, size, fp) == (size_t)size;
    fclose(fp);
    if (!ok) {
        msx_release(rom);
        return false;
    }
    c->rom = rom;
    c->size = size;
    c->banks = alloc / 0x2000;
    snprintf(c->path, sizeof(c->path), "%s", path);
    decide(n);
    return true;
}

void msx_cart_eject(int n)
{
    cart_t *c = &carts[n];
    if (c->rom) {
        msx_release(c->rom);
        c->rom = NULL;
    }
    c->path[0] = 0;
    c->slot = NULL;
}

void msx_cart_mapper(int n, int mapper)
{
    s_mapper[n] = mapper >= 0 && mapper <= CART_KONAMI_SCC ? mapper : 0;
    if (carts[n].rom) {
        decide(n);                          /* takes effect at the next start */
    }
}

bool msx_cart_chosen(int n)
{
    return carts[n].rom != NULL && s_mapper[n] > CART_PLAIN;
}

const char *msx_cart_path(int n)
{
    return carts[n].rom ? carts[n].path : NULL;
}

const char *msx_cart_type(int n)
{
    return carts[n].rom ? type_names[carts[n].type] : NULL;
}

/* For the web page: slot 1's MegaROM's bank registers and their size */
int cart_banks(uint8_t *banks)
{
    const cart_t *c = &carts[0];
    memcpy(banks, c->bank, sizeof(c->bank));
    if (c->rom == NULL || c->type == CART_PLAIN) {
        return 0;
    }
    return c->type == CART_ASCII16 ? 16 : 8;
}

bool cart_scc(void)
{
    for (int n = 0; n < MSX_CARTS; n++) {
        if (carts[n].rom != NULL && carts[n].type == CART_KONAMI_SCC) {
            return true;
        }
    }
    return false;
}
