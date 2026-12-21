/* Dallas DS1216E SmartWatch/ROM: a clock chip in a socket under the low ROM
 * (U26L, the odd byte lane), as many 1616 owners fitted it. The chip sees
 * the ROM's address lines, so CPU A1 is its A0 (the data bit written) and
 * CPU A3 is its A2 (low = write, high = read); every ROM read cycle that
 * selects U26L is a chip access. See docs/emulator-design.md, "SmartWatch".
 *
 * Protocol (DS1216 data sheet): while idle, each write is compared with a
 * fixed 64-bit key; a wrong bit aborts the sequence and a read restarts it.
 * After the 64th bit the next 64 accesses read or write the eight clock
 * registers, bit 0 of register 0 first. The ROM is switched off during
 * those 64 accesses and the chip drives D0. The software for it is on disk
 * a070 (swget reads the chip into the system clock, swset writes it). */
#include "emu.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static const u8 key[8] = { 0xC5, 0x3A, 0xA3, 0x5C, 0xC5, 0x3A, 0xA3, 0x5C };

bool g_smartwatch; /* fitted (--smartwatch) */
static bool data_mode; /* the 64 accesses after the key */
static int count;      /* bits of the key matched, or register bits moved */
static u8 reg[8];      /* registers being read out or written in */

/* The clock: seconds of local time (counted as if it were UTC, so there are
 * no time zone or daylight saving steps) at CPU cycle origin, plus whatever
 * has run since. 12 hour mode and the oscillator-off bit are kept as set. */
static time_t origin_secs;
static u64 origin_cycle;
static bool hour12, stopped;
static u8 dow_bits; /* register 4 apart from the day of the week */

static u8 bcd(int v) { return (u8)(((v / 10) << 4) | (v % 10)); }
static int unbcd(u8 v) { return (v >> 4) * 10 + (v & 15); }

static void clock_now(time_t *secs, int *hundredths)
{
    u64 run = stopped ? 0 : emu_now() - origin_cycle;
    *secs = origin_secs + (time_t)(run / CPU_HZ);
    *hundredths = (int)(run % CPU_HZ * 100 / CPU_HZ);
}

/* Latch the time into the registers when a read-out starts. */
static void latch(void)
{
    time_t secs;
    int hs;
    struct tm tm;

    clock_now(&secs, &hs);
    gmtime_r(&secs, &tm);
    reg[0] = bcd(hs);
    reg[1] = bcd(tm.tm_sec);
    reg[2] = bcd(tm.tm_min);
    if (hour12) {
        int h = tm.tm_hour % 12;
        reg[3] = 0x80 | (tm.tm_hour >= 12 ? 0x20 : 0) | bcd(h ? h : 12);
    } else
        reg[3] = bcd(tm.tm_hour);
    reg[4] = dow_bits | (u8)(tm.tm_wday + 1); /* day 1 to 7, 1 = Sunday */
    reg[5] = bcd(tm.tm_mday);
    reg[6] = bcd(tm.tm_mon + 1);
    reg[7] = bcd(tm.tm_year % 100);
}

/* The 64th bit of a write: set the clock from the registers. */
static void load(void)
{
    struct tm tm;
    int hour, year = unbcd(reg[7]);

    memset(&tm, 0, sizeof tm);
    hour12 = reg[3] & 0x80;
    if (hour12)
        hour = unbcd(reg[3] & 0x1F) % 12 + ((reg[3] & 0x20) ? 12 : 0);
    else
        hour = unbcd(reg[3] & 0x3F);
    tm.tm_year = year < 80 ? year + 100 : year; /* the chip keeps two digits */
    tm.tm_mon = unbcd(reg[6] & 0x1F) - 1;
    tm.tm_mday = unbcd(reg[5] & 0x3F);
    tm.tm_hour = hour;
    tm.tm_min = unbcd(reg[2] & 0x7F);
    tm.tm_sec = unbcd(reg[1] & 0x7F);
    origin_secs = timegm(&tm);
    origin_cycle = emu_now() - (u64)unbcd(reg[0]) * CPU_HZ / 100;
    dow_bits = reg[4] & 0x30; /* reset-disable and oscillator-off */
    stopped = reg[4] & 0x20;
    emu_log("smartwatch: set to %04d-%02d-%02d %02d:%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
            tm.tm_hour, tm.tm_min, tm.tm_sec);
}

bool smartwatch_fit(const char *when)
{
    struct tm tm;

    memset(&tm, 0, sizeof tm);
    if (when) {
        if (sscanf(when, "%d-%d-%d %d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min,
                   &tm.tm_sec) != 6 || tm.tm_year < 1980 || tm.tm_year > 2079)
            return false;
        tm.tm_year -= 1900;
        tm.tm_mon -= 1;
    } else {
        time_t t = time(NULL);
        localtime_r(&t, &tm);
    }
    origin_secs = timegm(&tm);
    origin_cycle = 0;
    g_smartwatch = true;
    return true;
}

int smartwatch_access(u32 a)
{
    bool read = a & 8; /* chip A2 */
    int bit = (a >> 1) & 1; /* chip A0 */

    if (!data_mode) {
        if (read)
            count = 0;
        else if (bit == ((key[count >> 3] >> (count & 7)) & 1)) {
            if (++count == 64) {
                data_mode = true;
                count = 0;
                latch();
            }
        } else
            count = 0;
        return -1; /* the ROM answers */
    }
    if (read)
        bit = (reg[count >> 3] >> (count & 7)) & 1;
    else if (bit)
        reg[count >> 3] |= (u8)(1u << (count & 7));
    else
        reg[count >> 3] &= (u8)~(1u << (count & 7));
    if (++count == 64) {
        data_mode = false;
        count = 0;
        if (!read)
            load();
    }
    return bit; /* the chip drives D0; the rest of the byte reads as 0 */
}
