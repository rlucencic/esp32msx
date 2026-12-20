/*
 * rtc_test.c: RP5C01 RTC unit tests (pre-1980 clamp, NTP sync, guest-set
 * preservation across NTP jumps and backward corrections, 12/24-hour mode).
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "msx_internal.h"

void rtc_set_host_clock(time_t (*fn)(void));

static int s_checks, s_failed;
static time_t s_fake_now;

static time_t fake_clock(void) { return s_fake_now; }

static void check(bool ok, const char *name)
{
    s_checks++;
    if (!ok) {
        s_failed++;
        fprintf(stderr, "FAIL: %s\n", name);
    }
}

static uint8_t rd(int bank, int reg)
{
    rtc_index(13);
    rtc_write((uint8_t)(0x08 | (bank & 3)));
    rtc_index((uint8_t)reg);
    return rtc_read() & 0x0F;
}

static void wr(int bank, int reg, uint8_t v)
{
    rtc_index(13);
    rtc_write((uint8_t)(0x08 | (bank & 3)));
    rtc_index((uint8_t)reg);
    rtc_write(v & 0x0F);
}

int main(void)
{
    setenv("TZ", "UTC", 1);
    tzset();

    /* 1. Pre-1980 board time (1970-01-01 00:00:00 UTC) -> clamped to 1980-01-01 */
    s_fake_now = 0;
    rtc_reset();
    rtc_set_host_clock(fake_clock);
    check(rd(0, 12) == 0 && rd(0, 11) == 0, "pre-1980 clamps year to 00 (1980)");
    check(rd(0, 10) == 0 && rd(0, 9) == 1, "pre-1980 clamps month to 01");
    check(rd(0, 8) == 0 && rd(0, 7) == 1, "pre-1980 clamps day to 01");
    check(rd(0, 6) == 2, "1980-01-01 weekday is Tuesday (2)");

    /* 2. First valid network time sync: 2026-12-20 15:30:45 UTC (Sunday = 0) */
    struct tm tm = { .tm_year = 2026 - 1900, .tm_mon = 11, .tm_mday = 20,
                     .tm_hour = 15, .tm_min = 30, .tm_sec = 45 };
    s_fake_now = mktime(&tm);
    check(rd(0, 12) == 4 && rd(0, 11) == 6, "NTP sync year 46 (2026)");
    check(rd(0, 10) == 1 && rd(0, 9) == 2, "NTP sync month 12");
    check(rd(0, 8) == 2 && rd(0, 7) == 0, "NTP sync day 20");
    check(rd(0, 6) == 0, "2026-12-20 weekday is Sunday (0)");
    check(rd(0, 5) == 1 && rd(0, 4) == 5, "24-hour mode reads 15:xx");
    check(rd(0, 3) == 3 && rd(0, 2) == 0, "minutes 30");
    check(rd(0, 1) == 4 && rd(0, 0) == 5, "seconds 45");

    /* 3. Switch to 12-hour mode (block 1 reg 10 bit 0 = 0): 15:xx -> 3 PM (reg5=2, reg4=3) */
    wr(1, 10, 0);
    check(rd(0, 5) == 2 && rd(0, 4) == 3, "12-hour mode reads 3 PM (PM bit=2, hour=3)");
    wr(1, 10, 1); /* back to 24-hour mode */

    /* 4. Guest sets date before NTP sync (host still at 1970) -> preserved across NTP jump */
    s_fake_now = 100;
    rtc_set_host_clock(fake_clock);
    wr(0, 12, 0); wr(0, 11, 8); /* year 08 -> 1988 */
    wr(0, 10, 0); wr(0, 9, 7);  /* month 07 */
    wr(0, 8, 1);  wr(0, 7, 4);  /* day 14 */
    wr(0, 5, 0);  wr(0, 4, 9);  /* hour 09 */
    wr(0, 3, 2);  wr(0, 2, 0);  /* min 20 */
    wr(0, 1, 0);  wr(0, 0, 0);  /* sec 00 */

    /* Huge forward NTP jump (+56 years) */
    s_fake_now = mktime(&tm);
    check(rd(0, 12) == 0 && rd(0, 11) == 8, "guest-set year 1988 preserved across NTP jump");
    check(rd(0, 10) == 0 && rd(0, 9) == 7, "guest-set month 07 preserved across NTP jump");
    check(rd(0, 8) == 1 && rd(0, 7) == 4, "guest-set day 14 preserved across NTP jump");
    check(rd(0, 5) == 0 && rd(0, 4) == 9, "guest-set hour 09 preserved across NTP jump");

    /* Normal 5-second tick advances guest clock */
    s_fake_now += 5;
    check(rd(0, 1) == 0 && rd(0, 0) == 5, "normal +5s tick advances guest seconds to 05");

    /* Backward host clock adjustment does not rewind guest clock */
    s_fake_now -= 30;
    check(rd(0, 1) == 0 && rd(0, 0) == 5, "backward host clock adjustment does not rewind guest");

    printf("rtc_test  %d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
