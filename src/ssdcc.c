/* SSDCC disk controller card, emulated at the command level.
 *
 * The real card has a Z80, a floppy controller and a SCSI port; the 68000
 * talks to it through a pair of byte latches at $FFFFC1 (odd lane). This
 * module skips the Z80 and answers the command protocol used by the 1616/OS
 * driver (ksrc/ssrom/ssdddvr.c) directly from image files:
 *   units 0 and 1: floppies /f0 and /f1; units 2 and 3: SCSI disks /h0, /h1.
 * Each image is a flat file of 1 KB logical blocks.
 *
 * Registers, offsets from $FFFFC1:
 *   +0  DATA      read: next byte from the card; write: byte to the card
 *   +2  INTZ      write: interrupt the Z80 (ignored); read: clear 68K int
 *   +8  RXRDY     bit 7 set when a byte from the card is waiting
 *   +10 TXRDY     bit 7 set when the card can take a byte (always, here)
 *   +12 COMMAND   bit 7 set if the Z80 sent a command (never, here)
 *   +16 CMND      write: start a command
 * The card answers immediately, so the driver's timeouts never run out.
 * See docs/emulator-design.md, "SSDCC disk controller". */
#include "emu.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BLK 1024
#define NUNITS 4
#define VERSION 0x22 /* SSDCC ROM V2.2: >= 0x20, so the OS probes /h0 and /h1 */

/* Commands (ksrc/include/ssdd.h) */
enum {
    DCC_BLKREAD = 1, DCC_BLKWRITE = 2, DCC_ERRMES = 3, DCC_FLUSH = 6,
    DCC_GETDDROMVER = 10, DCC_SENDSSROMVER = 11, DCC_SETSTEP = 12,
    DCC_NEWDISK = 64, DCC_RES0 = 65, DCC_RES2 = 67,
};

/* Status codes are this emulator's own; the OS only shows the text that
 * DCC_ERRMES returns for them. The texts are the SSDCC V2.2 ROM's. */
enum { E_OK, E_NOREADY, E_NOTFOUND, E_WPROT, E_UNIT, E_SCSI };
static const char *const errtext[] = {
    [E_OK] = "No error",
    [E_NOREADY] = "No /RDY signal from /F",
    [E_NOTFOUND] = "Record not found",
    [E_WPROT] = "Write Protected",
    [E_UNIT] = "Unit No. requested is too big",
    [E_SCSI] = "SCSI ID 0 is not responding",
};

static struct unit {
    int fd;
    bool ro;
    u32 nblocks;
    const char *path;
} units[NUNITS] = {{.fd = -1}, {.fd = -1}, {.fd = -1}, {.fd = -1}};
static bool present;

/* Bytes waiting for the 68000 */
static u8 outq[BLK + 8];
static int outlen, outpos;
static u8 last_out = 0xFF;

/* Command being received */
static int cmd;       /* 0 = idle */
static int argn;      /* bytes received for it */
static u8 args[4];
static u8 wbuf[BLK];
static u32 nreads, nwrites;

bool ssdcc_present(void) { return present; }

bool ssdcc_attach(int unit, const char *path)
{
    struct unit *u = &units[unit];
    u->fd = open(path, O_RDWR);
    u->ro = false;
    if (u->fd < 0 && (errno == EACCES || errno == EROFS)) {
        u->fd = open(path, O_RDONLY);
        u->ro = true;
    }
    if (u->fd < 0) { fprintf(stderr, "%s: %s\n", path, strerror(errno)); return false; }
    struct stat st;
    if (fstat(u->fd, &st) < 0 || st.st_size < BLK) {
        fprintf(stderr, "%s: not a disk image (under 1 KB)\n", path);
        close(u->fd);
        u->fd = -1;
        return false;
    }
    u->nblocks = (u32)(st.st_size / BLK);
    u->path = path;
    present = true;
    fprintf(stderr, "ssdcc unit %d (%s%d): %s, %u blocks%s\n", unit, unit < 2 ? "/f" : "/h",
            unit & 1, path, u->nblocks, u->ro ? ", read only" : "");
    return true;
}

static void out_reset(void) { outlen = outpos = 0; }
static void out_byte(u8 b) { if (outlen < (int)sizeof outq) outq[outlen++] = b; }

static int check_unit(int n, u32 block)
{
    if (n >= NUNITS) return E_UNIT;
    if (units[n].fd < 0) return n < 2 ? E_NOREADY : E_SCSI;
    if (block >= units[n].nblocks) return E_NOTFOUND;
    return E_OK;
}

static void do_read(int n, u32 block)
{
    int ec = check_unit(n, block);
    u8 buf[BLK];
    if (ec == E_OK && pread(units[n].fd, buf, BLK, (off_t)block * BLK) != BLK) ec = E_NOTFOUND;
    if (g_log_io) emu_log("SSDCC read unit %d block %u -> %d", n, block, ec);
    out_byte((u8)ec);
    if (ec == E_OK) {
        for (int i = 0; i < BLK; i++) out_byte(buf[i]);
        nreads++;
    }
}

static void do_write(int n, u32 block)
{
    int ec = check_unit(n, block);
    if (ec == E_OK && units[n].ro) ec = E_WPROT;
    if (ec == E_OK && pwrite(units[n].fd, wbuf, BLK, (off_t)block * BLK) != BLK) ec = E_WPROT;
    if (g_log_io) emu_log("SSDCC write unit %d block %u -> %d", n, block, ec);
    if (ec == E_OK) nwrites++;
    out_byte((u8)ec);
}

static void do_errmes(u8 ec)
{
    const char *s = ec < sizeof errtext / sizeof errtext[0] ? errtext[ec] : "Invalid error number";
    for (; *s; s++) out_byte((u8)*s);
    out_byte(0);
}

/* A new command. Commands with no argument bytes finish here. */
static void command(u8 c)
{
    out_reset();
    cmd = c;
    argn = 0;
    switch (c) {
    case DCC_GETDDROMVER: out_byte(VERSION); cmd = 0; break;
    case DCC_BLKREAD: case DCC_BLKWRITE: case DCC_ERRMES: case DCC_FLUSH:
    case DCC_SENDSSROMVER: case DCC_SETSTEP: case DCC_NEWDISK:
        break;
    default:
        /* Reset levels need nothing. Z80 memory access, format and the SCSI
         * extras are not emulated: their argument bytes are ignored. */
        if (g_log_io && !(c >= DCC_RES0 && c <= DCC_RES2)) emu_log("SSDCC command %d not emulated", c);
        cmd = 0;
        break;
    }
}

static void data_in(u8 v)
{
    switch (cmd) {
    case DCC_BLKREAD:
        args[argn++] = v;
        if (argn == 3) { do_read(args[0], (u32)args[1] << 8 | args[2]); cmd = 0; }
        break;
    case DCC_BLKWRITE:
        if (argn < 3) args[argn] = v;
        else wbuf[argn - 3] = v;
        if (++argn == 3 + BLK) { do_write(args[0], (u32)args[1] << 8 | args[2]); cmd = 0; }
        break;
    case DCC_ERRMES: do_errmes(v); cmd = 0; break;
    case DCC_SETSTEP:
        if (++argn == 2) cmd = 0;
        break;
    case DCC_FLUSH: case DCC_NEWDISK: case DCC_SENDSSROMVER:
        cmd = 0;
        break;
    default: break; /* stray byte */
    }
}

/* Offsets within the card's 32-byte window ($FFFFC0-$FFFFDF), odd lane only. */
u8 ssdcc_read(u32 a)
{
    if (!(a & 1)) return 0xFF;
    switch (a & 0x1F) {
    case 0x01:
        if (outpos < outlen) last_out = outq[outpos++];
        return last_out;
    case 0x09: return outpos < outlen ? 0x80 : 0x00;
    case 0x0B: return 0x80;
    default: return 0x00; /* CLRINT, COMMAND: no Z80 interrupts are raised */
    }
}

void ssdcc_write(u32 a, u8 v)
{
    if (!(a & 1)) return;
    switch (a & 0x1F) {
    case 0x01: data_in(v); break;
    case 0x11: command(v); break;
    default: break; /* INTZ */
    }
}

void ssdcc_reset(void)
{
    cmd = 0;
    out_reset();
}

void ssdcc_report(void)
{
    if (present) fprintf(stderr, "ssdcc: %u block reads, %u block writes\n", nreads, nwrites);
}
