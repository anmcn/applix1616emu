/* WD1772 floppy disk controller and two drives, for the SSDCC at the Z80
 * level (ssdcc_z80.c). Phase 2 of docs/ssdcc-emulation.md, "Proposed: Z80
 * level".
 *
 * Time is the card's Z80 cycle count (8 MHz). The chip's state is worked out
 * lazily: every register access first runs the chip up to the present time,
 * and the firmware polls the status register throughout a command, so DRQ,
 * lost data and the end of a command happen at the right Z80 cycle.
 *
 * The disks are the SSDCC's floppy images (units 0 and 1, flat files of 1 KB
 * blocks, ssdcc_floppy()). The V2.2 ROM puts block b on cylinder b / 10, side
 * (b % 10) / 5, sector (b % 5) + 1, with 1 KB sectors (length code 3), so an
 * image in block order is in cylinder, side, sector order. Each track holds
 * five sectors in blockdev's order (1, 4, 2, 5, 3 on side 0; 3, 1, 4, 2, 5 on
 * side 1); a track past the end of the image is unformatted. The drives turn
 * at 300 rpm, 250 kbit/s (32 us a byte), with index pulses only while a disk
 * is in and the latch's motor bit is on; with no disk the chip sees no index
 * pulses and a read waits for ever, so the firmware's own timeout reports the
 * drive not ready, as on the card.
 *
 * Commands: restore, seek, step, step in, step out (with verify, update and
 * the step rates), read sector, write sector, read address, write track
 * (formatting: the ID and data fields written are parsed back into blocks),
 * read track (ends at the second index pulse with no data) and force
 * interrupt. The multiple-sector flag is not modelled.
 *
 * An image whose name ends in .ds80 holds the format ZRDOS's BIOS uses on an
 * 80-track drive (its format 4) instead: 80 cylinders, two sides, ten 512-byte
 * sectors numbered 1 to 10 on each side (the BIOS skews them in software, and
 * CP/M track t is cylinder t / 2, side t % 2), stored in cylinder, side,
 * sector order. Whether Microbee DS80 disks number side 1 the same way is not
 * known (docs/ssdcc-emulation.md, open item 14). */
#include "emu.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define CYC_MS 8000ull           /* Z80 cycles per millisecond */
#define REV (200 * CYC_MS)       /* one revolution at 300 rpm */
#define BYTE 256ull              /* one byte at 250 kbit/s */
#define TRACK_BYTES 6250
#define IDX_LEN (2 * CYC_MS)     /* index pulse width */
#define NEVER (~0ull)
#define MAXSEC 10
#define DATA_OFF 44              /* ID start to data start: ID, gap 2, sync, data mark */
#define MAXCYL 84

/* Status bits */
#define ST_BUSY 0x01
#define ST_DRQ 0x02   /* type I: index */
#define ST_LOST 0x04  /* type I: track 0 */
#define ST_CRC 0x08
#define ST_RNF 0x10   /* type I: seek error */
#define ST_SPUN 0x20  /* type I: spin-up complete */
#define ST_WP 0x40
#define ST_MO 0x80

enum { S_IDLE, S_SPINUP, S_STEP, S_VERIFY, S_SEARCH, S_READ, S_WRITE, S_WTRACK, S_RTRACK, S_END };

/* Track layouts. off0 is index to the first ID (gap 4a, sync, index mark,
 * gap 1), slot the bytes from one ID to the next. */
static const struct geom {
    int nsec, size, code, first; /* sectors per side, bytes, length code, first ID */
    int off0, slot;
    int lead;                    /* extra transfer before each sector's data (see gds80) */
    u8 order[2][MAXSEC];         /* sector IDs as they pass the head, per side */
} g1616 = {5, 1024, 3, 1, 146, 1200, 0, {{1, 4, 2, 5, 3}, {3, 1, 4, 2, 5}}},
  /* ZRDOS reads one byte more than the sector and drops the first, and writes
   * one byte from before its buffer first; the WD1772 transfers exactly the
   * sector, so its loops would wait for ever. The card evidently gives one
   * extra transfer ahead of the data; it is modelled here as a leading byte,
   * so that images hold the sectors unshifted (open item 15). */
  gds80 = {10, 512, 2, 1, 80, 614, 1, {{1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10}}};
static const u64 step_ms[4] = {6, 12, 2, 3};

static struct {
    u8 cmd, track, sector, data;
    bool busy, drq, type1, lost, rnf, crc, wp, spun, mo;
    int state;
    u64 at;        /* next event */
    u64 deadline;  /* search: record not found at this time */
    u64 mo_off;    /* motor-on output drops at this time */
    int steps, dir;
    u8 buf[TRACK_BYTES];
    int pos, len;
    u64 t0;        /* first byte time of the data being moved */
    int blk;       /* block of a read or write sector, -1 for read address */
    u32 reads, writes;
} f;

static struct { int cyl; bool changed; } drv[2];
static u8 latch;

static int sel(void) { return latch & 0x04 ? 0 : latch & 0x08 ? 1 : -1; }
static int side(void) { return (latch >> 5) & 1; }
static const struct geom *geo(void) { return ssdcc_floppy_ds80(sel()) ? &gds80 : &g1616; }

static int disk(int d, bool *ro, u32 *nblocks)
{
    if (d < 0) return -1;
    return ssdcc_floppy(d, ro, nblocks);
}

/* The drive motor runs while the latch's motor bit or the chip's MO output
 * is on. The V2.2 ROM and Greyham's firmware set the latch bit; ZRDOS never
 * does and relies on MO (docs/ssdcc-emulation.md, open item 13). */
static bool motor(void) { return (latch & 0x10) || f.mo; }

static bool spinning(void)
{
    bool ro;
    u32 nb;
    return motor() && disk(sel(), &ro, &nb) >= 0;
}

static u64 next_index(u64 t) { return spinning() ? (t / REV + 1) * REV : NEVER; }

/* Sector (in units of the layout's sector size) for an ID on the selected
 * drive, or -1. */
static int block_of(int cyl, int sd, int sec)
{
    const struct geom *g = geo();
    bool ro;
    u32 nb;
    if (disk(sel(), &ro, &nb) < 0 || sec < g->first || sec >= g->first + g->nsec) return -1;
    u64 b = ((u64)cyl * 2 + sd) * g->nsec + (u64)(sec - g->first);
    return (b + 1) * g->size <= (u64)nb * 1024 ? (int)b : -1;
}

static bool formatted(int cyl)
{
    const struct geom *g = geo();
    bool ro;
    u32 nb;
    return disk(sel(), &ro, &nb) >= 0 && (u64)cyl * 2 * g->nsec * g->size < (u64)nb * 1024;
}

/* Time of the next ID field at or after t on the selected drive (sector 0 =
 * any), and the sector it holds; NEVER if none comes. */
static u64 next_id(u64 t, int want, int *sec)
{
    int d = sel();
    if (d < 0 || !spinning() || !formatted(drv[d].cyl)) return NEVER;
    const struct geom *g = geo();
    u64 rev = t / REV * REV;
    for (int r = 0; r < 3; r++, rev += REV)
        for (int j = 0; j < g->nsec; j++) {
            u64 at = rev + (g->off0 + (u64)j * g->slot) * BYTE;
            int s = g->order[side()][j];
            if (at >= t && (!want || s == want)) { *sec = s; return at; }
        }
    return NEVER;
}

static void finish(u64 t)
{
    f.busy = false;
    f.state = S_IDLE;
    f.mo_off = t + 9 * REV;
}

/* A type II or III command looks for its ID field: up to five index pulses. */
static void search(u64 t)
{
    int s;
    f.state = S_SEARCH;
    u64 idx = next_index(t);
    f.deadline = idx == NEVER ? NEVER : idx + 4 * REV;
    bool addr = (f.cmd & 0xF0) == 0xC0;
    u64 id = drv[sel() < 0 ? 0 : sel()].cyl == f.track || addr ? next_id(t, addr ? 0 : f.sector, &s) : NEVER;
    if (id != NEVER && id < f.deadline) f.at = id;
    else f.at = f.deadline;
}

/* The ID field at f.at has been found. */
static void found(void)
{
    int d = sel(), cyl = drv[d].cyl, s, sd = side();
    next_id(f.at, (f.cmd & 0xF0) == 0xC0 ? 0 : f.sector, &s);
    bool ro;
    u32 nb;
    int fd = disk(d, &ro, &nb);
    const struct geom *g = geo();
    switch (f.cmd & 0xE0) {
    case 0x80: /* read sector */
        f.blk = block_of(cyl, sd, s);
        f.buf[0] = 0xFB; /* the leading byte, when the layout has one */
        if (pread(fd, f.buf + g->lead, g->size, (off_t)f.blk * g->size) != g->size) memset(f.buf + g->lead, 0, g->size);
        f.reads++;
        f.len = g->size + g->lead;
        f.t0 = f.at + (DATA_OFF - g->lead) * BYTE;
        f.state = S_READ;
        break;
    case 0xA0: /* write sector */
        f.blk = block_of(cyl, sd, s);
        f.len = g->size + g->lead;
        f.t0 = f.at + (DATA_OFF - g->lead) * BYTE;
        f.drq = true; /* first byte wanted two bytes after the ID */
        f.state = S_WRITE;
        break;
    default: /* read address: track, side, sector, length, CRC */
        f.blk = -1;
        f.buf[0] = (u8)cyl, f.buf[1] = (u8)sd, f.buf[2] = (u8)s, f.buf[3] = (u8)g->code, f.buf[4] = f.buf[5] = 0;
        f.len = 6;
        f.t0 = f.at;
        f.state = S_READ;
        break;
    }
    f.pos = 0;
    f.at = f.t0; /* the first byte's time (for a write, the time it is due) */
}

static void start(u64 t)
{
    u8 c = f.cmd;
    if (!(c & 0x80)) { /* type I */
        int r = c >> 4;
        f.steps = r == 0 ? 255 : r == 1 ? (f.data == f.track ? 0 : 255) : 1;
        if (r == 0) f.dir = -1;
        else if (r == 1) f.dir = f.data > f.track ? 1 : -1;
        else if (r == 4 || r == 5) f.dir = 1;
        else if (r >= 6) f.dir = -1;
        f.state = S_STEP;
        f.at = t;
        return;
    }
    if (c & 0x04) t += 30 * CYC_MS; /* E: head settling delay */
    bool ro;
    u32 nb;
    bool write = (c & 0xE0) == 0xA0 || (c & 0xF0) == 0xF0;
    if (write && disk(sel(), &ro, &nb) >= 0 && ro) { f.wp = true; finish(t); return; }
    if ((c & 0xF0) == 0xF0 || (c & 0xF0) == 0xE0) { /* write track, read track: from the next index pulse */
        f.state = (c & 0xF0) == 0xF0 ? S_WTRACK : S_RTRACK;
        f.at = next_index(t);
        f.t0 = f.at;
        f.pos = 0;
        f.len = TRACK_BYTES;
        if (f.state == S_WTRACK) f.drq = true; /* the first byte must be there by the index pulse */
        return;
    }
    search(t);
}

/* Parse a written track: ID fields (A1 A1 A1 FE t s r n, written as F5 F5 F5 FE)
 * each followed by a data field (F5 F5 F5 FB, 128 << n bytes). */
static void format_track(void)
{
    bool ro;
    u32 nb;
    int fd = disk(sel(), &ro, &nb), bad = 0;
    const struct geom *g = geo();
    for (int i = 0; i + 8 < f.len; i++) {
        if (f.buf[i] != 0xFE || i < 1 || f.buf[i - 1] != 0xF5) continue;
        int t = f.buf[i + 1], s = f.buf[i + 2], r = f.buf[i + 3], n = f.buf[i + 4] & 3;
        int j = i + 5;
        while (j + 1 < f.len && !(f.buf[j] == 0xFB && f.buf[j - 1] == 0xF5)) j++;
        int size = 128 << n;
        if (j + 1 + size > f.len) break;
        /* The side byte is checked for the 1616 layout only: what Microbee
         * formatters write there is not known. */
        bool sd_ok = g == &gds80 || s == side();
        int b = n == g->code && t == drv[sel()].cyl && sd_ok ? block_of(t, side(), r) : -1;
        if (b >= 0 && fd >= 0 && pwrite(fd, f.buf + j + 1, g->size, (off_t)b * g->size) == g->size) f.writes++;
        else bad++;
        i = j + size;
    }
    /* blockdev formats one cylinder past an 800-block disk (0 to 80), which
     * the image has no room for: logged only. */
    if (bad && g_log_io)
        emu_log("wd1772: cylinder %d side %d: %d formatted sector(s) do not fit the image (%d bytes, sectors %d-%d)",
                drv[sel()].cyl, side(), bad, g->size, g->first, g->first + g->nsec - 1);
}

/* Run the chip up to time t. */
static void run(u64 t)
{
    if (!f.busy && f.mo && t >= f.mo_off) f.mo = f.spun = false;
    while (f.busy && f.at <= t) {
        switch (f.state) {
        case S_SPINUP:
            f.spun = true;
            start(f.at);
            break;
        case S_STEP: {
            int d = sel();
            int r = f.cmd >> 4;
            if (r == 0 && d >= 0 && drv[d].cyl == 0) { f.track = 0; f.steps = 0; }
            if (r == 1 && f.track == f.data) f.steps = 0;
            if (f.steps <= 0) {
                if (r == 0 && (d < 0 || drv[d].cyl != 0)) { f.rnf = true; finish(f.at); break; }
                if (f.cmd & 0x04) { /* verify: an ID on this cylinder with the track register's number */
                    int s;
                    u64 idx = next_index(f.at);
                    f.deadline = idx == NEVER ? NEVER : idx + 4 * REV;
                    u64 id = d >= 0 && drv[d].cyl == f.track ? next_id(f.at, 0, &s) : NEVER;
                    f.state = S_VERIFY;
                    f.at = id != NEVER && id < f.deadline ? id : f.deadline;
                } else {
                    finish(f.at);
                }
                break;
            }
            if (d >= 0) {
                int c = drv[d].cyl + f.dir;
                drv[d].cyl = c < 0 ? 0 : c > MAXCYL ? MAXCYL : c;
                bool ro;
                u32 nb;
                if (disk(d, &ro, &nb) >= 0) drv[d].changed = false;
            }
            if (r == 1 || (r >= 2 && (f.cmd & 0x10)) || r == 0) f.track += (u8)f.dir;
            f.steps--;
            f.at += step_ms[f.cmd & 3] * CYC_MS;
            break;
        }
        case S_VERIFY:
            if (f.at >= f.deadline) f.rnf = true;
            finish(f.at);
            break;
        case S_SEARCH:
            if (f.at >= f.deadline) { f.rnf = true; finish(f.at); break; }
            found();
            break;
        case S_READ:
            if (f.pos < f.len) { /* the next byte is in the data register; one not read in time is lost */
                if (f.drq) f.lost = true;
                f.data = f.buf[f.pos++];
                f.drq = true;
                f.at = f.t0 + (u64)f.pos * BYTE;
            } else { /* the CRC bytes, then the end */
                if (f.blk < 0) f.sector = f.buf[0]; /* read address puts the track in the sector register */
                f.state = S_END;
                f.at += 2 * BYTE;
            }
            break;
        case S_END:
            finish(f.at);
            break;
        case S_WRITE:
        case S_WTRACK: {
            /* Byte pos goes onto the disk at t0 + pos * BYTE; DRQ asks for it one
             * byte earlier. A byte not given in time is lost (written as zero);
             * the first one ends the command. */
            if (f.drq) {
                if (f.pos == 0) { f.lost = true; f.drq = false; finish(f.at); break; }
                f.lost = true;
                f.buf[f.pos++] = 0;
            }
            if (f.pos < f.len) {
                f.drq = true;
                f.at = f.t0 + (u64)f.pos * BYTE;
                break;
            }
            if (f.state == S_WRITE) {
                bool ro;
                u32 nb;
                int fd = disk(sel(), &ro, &nb);
                const struct geom *g = geo();
                if (f.blk >= 0 && fd >= 0 && pwrite(fd, f.buf + g->lead, g->size, (off_t)f.blk * g->size) == g->size)
                    f.writes++;
            } else {
                format_track();
            }
            f.drq = false;
            f.state = S_END;
            f.at += 2 * BYTE;
            break;
        }
        case S_RTRACK: /* from one index pulse to the next, with no data */
            f.state = S_END;
            f.at += REV;
            break;
        default:
            finish(f.at);
            break;
        }
    }
}

u8 wd_read(int reg, u64 t)
{
    run(t);
    switch (reg & 3) {
    case 0: {
        int d = sel();
        u8 v = (f.busy ? ST_BUSY : 0) | (f.mo ? ST_MO : 0) | (f.crc ? ST_CRC : 0) | (f.rnf ? ST_RNF : 0);
        bool ro;
        u32 nb;
        bool in = disk(d, &ro, &nb) >= 0;
        if (f.type1) {
            if (in && ro) v |= ST_WP;
            if (f.spun) v |= ST_SPUN;
            if (d >= 0 && drv[d].cyl == 0) v |= ST_LOST;           /* track 0 */
            if (spinning() && t % REV < IDX_LEN) v |= ST_DRQ;       /* index */
        } else {
            if (f.wp) v |= ST_WP;
            if (f.lost) v |= ST_LOST;
            if (f.drq) v |= ST_DRQ;
        }
        return v;
    }
    case 1: return f.track;
    case 2: return f.sector;
    default:
        f.drq = false;
        return f.data;
    }
}

void wd_write(int reg, u8 v, u64 t)
{
    run(t);
    switch (reg & 3) {
    case 0:
        if ((v & 0xF0) == 0xD0) { /* force interrupt */
            if (!f.busy) f.type1 = true;
            f.busy = f.drq = false;
            f.state = S_IDLE;
            f.mo_off = t + 9 * REV;
            return;
        }
        if (f.busy) return;
        f.cmd = v;
        f.busy = true;
        f.drq = f.lost = f.rnf = f.crc = f.wp = false;
        f.type1 = !(v & 0x80);
        if (!(v & 0x08) && !f.mo) { /* spin-up: six index pulses */
            f.mo = true;
            f.state = S_SPINUP;
            u64 idx = next_index(t);
            f.at = idx == NEVER ? NEVER : idx + 5 * REV;
            return;
        }
        f.mo = true;
        start(t);
        return;
    case 1: f.track = v; return;
    case 2: f.sector = v; return;
    default:
        f.data = v;
        if (f.drq && (f.state == S_WRITE || f.state == S_WTRACK) && f.pos < f.len) {
            f.buf[f.pos++] = v;
            f.drq = false;
            if (f.pos < f.len) f.at = f.t0 + (u64)f.pos * BYTE - BYTE; /* the next DRQ */
            else f.at = f.t0 + (u64)f.len * BYTE;
        } else if (f.state != S_WRITE && f.state != S_WTRACK) {
            f.drq = false;
        }
        return;
    }
}

/* The card's drive select latch: bits 2 and 3 select drive 0 or 1, bit 4
 * is the drives' motor, bit 5 the side. */
void wd_latch(u8 v, u64 t)
{
    run(t);
    latch = v;
}

/* Latch read bits 1 and 0 for the selected drive: /DISK CHANGE, /READY. */
u8 wd_drive_status(u64 t)
{
    run(t);
    int d = sel();
    bool ro;
    u32 nb;
    bool in = disk(d, &ro, &nb) >= 0;
    u8 v = 0x03;
    if (d >= 0 && drv[d].changed) v &= ~0x02;
    if (in && motor()) v &= ~0x01;
    return v;
}

void wd_disk_changed(int unit)
{
    if (unit >= 0 && unit < 2) drv[unit].changed = true;
}

void wd_reset(void)
{
    u32 r = f.reads, w = f.writes;
    memset(&f, 0, sizeof f);
    f.reads = r, f.writes = w;
    f.type1 = true;
    latch = 0;
}

void wd_report(void)
{
    fprintf(stderr, "wd1772: %u sector reads, %u sector writes\n", f.reads, f.writes);
}
