/*
 * The MSX2's RP5C01 clock (ports $B4 index, $B5 data, 4 bits): block 0
 * the time (from the board's clock; setting it keeps an offset), block 1
 * alarm, 12/24 hours and the leap year, blocks 2 and 3 battery-backed RAM
 * where the BIOS keeps its settings (screen, colours, beep). Register 13
 * selects the block, 14 is the test register, 15 resets.
 */
#include <string.h>
#include <time.h>
#include "msx_internal.h"

static struct {
    uint8_t index;
    uint8_t mode;               /* register 13 */
    uint8_t block1[13];
    uint8_t ram[2][13];
    bool guest_set;             /* guest wrote a time register: immune to host NTP jumps */
    time_t guest_time;          /* current guest epoch seconds when guest_set */
    time_t last_host;           /* last observed host time(NULL) */
    time_t (*now_fn)(void);     /* optional host clock hook for tests */
} rtc;

/* 1980-01-01 00:00:00 UTC: earliest year representable by the RP5C01 */
#define RP5C01_MIN_TIME ((time_t)315532800)

static time_t host_now(void)
{
    return rtc.now_fn ? rtc.now_fn() : time(NULL);
}

static time_t current_time(void)
{
    time_t h = host_now();
    if (rtc.guest_set) {
        /* Advance guest time only on normal forward ticks (0..60 s),
         * ignoring large NTP forward jumps or backward corrections. */
        int64_t delta = (int64_t)h - (int64_t)rtc.last_host;
        if (delta > 0 && delta <= 60) {
            rtc.guest_time += (time_t)delta;
        }
        rtc.last_host = h;
        return rtc.guest_time;
    }
    rtc.last_host = h;
    return h < RP5C01_MIN_TIME ? RP5C01_MIN_TIME : h;
}

static void now_tm(struct tm *tm)
{
    time_t t = current_time();
    localtime_r(&t, tm);
}

static uint8_t time_reg(int r)
{
    struct tm tm;
    now_tm(&tm);
    int year = tm.tm_year + 1900 - 1980;
    if (year < 0) {
        year = 0;
    }
    bool h24 = (rtc.block1[10] & 1) != 0;
    int hour = tm.tm_hour;
    int pm = 0;
    if (!h24) {
        pm = hour >= 12 ? 2 : 0;
        hour %= 12;
    }
    switch (r) {
    case 0: return (uint8_t)(tm.tm_sec % 10);
    case 1: return (uint8_t)(tm.tm_sec / 10);
    case 2: return (uint8_t)(tm.tm_min % 10);
    case 3: return (uint8_t)(tm.tm_min / 10);
    case 4: return (uint8_t)(hour % 10);
    case 5: return (uint8_t)((hour / 10) | pm);
    case 6: return (uint8_t)tm.tm_wday;
    case 7: return (uint8_t)(tm.tm_mday % 10);
    case 8: return (uint8_t)(tm.tm_mday / 10);
    case 9: return (uint8_t)((tm.tm_mon + 1) % 10);
    case 10: return (uint8_t)((tm.tm_mon + 1) / 10);
    case 11: return (uint8_t)(year % 10);
    case 12: return (uint8_t)((year / 10) % 10);
    default: return 0;
    }
}

/* The MSX sets a time field: switch to guest-set mode immune to NTP jumps */
static void set_time_reg(int r, uint8_t v)
{
    struct tm tm;
    now_tm(&tm);
    int year = tm.tm_year + 1900 - 1980;
    if (year < 0) {
        year = 0;
    }
    int mon = tm.tm_mon + 1;
    bool h24 = (rtc.block1[10] & 1) != 0;
    switch (r) {
    case 0: tm.tm_sec = tm.tm_sec / 10 * 10 + v; break;
    case 1: tm.tm_sec = tm.tm_sec % 10 + v * 10; break;
    case 2: tm.tm_min = tm.tm_min / 10 * 10 + v; break;
    case 3: tm.tm_min = tm.tm_min % 10 + v * 10; break;
    case 4:
        if (h24) {
            tm.tm_hour = tm.tm_hour / 10 * 10 + v;
        } else {
            int pm = tm.tm_hour >= 12 ? 12 : 0;
            tm.tm_hour = pm + ((tm.tm_hour % 12) / 10) * 10 + v;
        }
        break;
    case 5:
        if (h24) {
            tm.tm_hour = tm.tm_hour % 10 + (v & 3) * 10;
        } else {
            int pm = (v & 2) ? 12 : 0;
            tm.tm_hour = pm + ((tm.tm_hour % 12) % 10) + (v & 1) * 10;
        }
        break;
    case 7: tm.tm_mday = tm.tm_mday / 10 * 10 + v; break;
    case 8: tm.tm_mday = tm.tm_mday % 10 + (v & 3) * 10; break;
    case 9: mon = mon / 10 * 10 + v; break;
    case 10: mon = mon % 10 + (v & 1) * 10; break;
    case 11: year = year / 10 * 10 + v; break;
    case 12: year = year % 10 + v * 10; break;
    default: return;
    }
    if (tm.tm_mday < 1 || mon < 1 || mon > 12 || tm.tm_sec > 59 || tm.tm_min > 59 || tm.tm_hour > 23) {
        return;                             /* in the middle of setting digits */
    }
    tm.tm_mon = mon - 1;
    tm.tm_year = year + 1980 - 1900;
    tm.tm_isdst = -1;
    time_t t = mktime(&tm);
    if (t != (time_t)-1) {
        rtc.guest_set = true;
        rtc.guest_time = t;
        rtc.last_host = host_now();
    }
}

#ifndef ESP_PLATFORM
void rtc_set_host_clock(time_t (*fn)(void))
{
    rtc.now_fn = fn;
    rtc.guest_set = false;
    rtc.last_host = host_now();
}
#endif

/* Block 2 as a European MSX2 leaves the factory: ID $A, no adjust, SCREEN
 * 0, WIDTH 40, COLOR 15,4,4 (without the ID the BIOS writes its own
 * defaults: SCREEN 1, WIDTH 29, COLOR 15,4,7)
 */
static const uint8_t block2_default[13] = { 0xA, 0, 0, 0, 8, 2, 15, 4, 4, 3, 0, 0, 0 };

void rtc_reset(void)
{
    rtc.index = 0;
    rtc.mode = 0x08;
    memset(rtc.block1, 0, sizeof(rtc.block1));
    rtc.block1[10] = 1;                     /* 24 hours */
    if (rtc.ram[0][0] != 0xA) {
        memcpy(rtc.ram[0], block2_default, sizeof(block2_default));
    }
}

void rtc_index(uint8_t v)
{
    rtc.index = v & 15;
}

uint8_t rtc_read(void)
{
    int r = rtc.index;
    if (r == 13) {
        return rtc.mode | 0xF0;
    }
    if (r >= 14) {
        return 0xFF;
    }
    switch (rtc.mode & 3) {
    case 0: return time_reg(r) | 0xF0;
    case 1: return rtc.block1[r] | 0xF0;
    default: return rtc.ram[(rtc.mode & 3) - 2][r] | 0xF0;
    }
}

void rtc_write(uint8_t v)
{
    int r = rtc.index;
    v &= 15;
    if (r == 13) {
        rtc.mode = v;
        return;
    }
    if (r >= 14) {
        return;
    }
    switch (rtc.mode & 3) {
    case 0: set_time_reg(r, v); break;
    case 1: rtc.block1[r] = v; break;
    default: rtc.ram[(rtc.mode & 3) - 2][r] = v; break;
    }
}
