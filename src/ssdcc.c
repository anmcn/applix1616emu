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
 *   +2  INTZ      write: interrupt the Z80 (ignored); read: clear EIRQ1
 *   +8  RXRDY     bit 7 set when a byte from the card is waiting
 *   +10 TXRDY     bit 7 set when the card can take a byte (always, here)
 *   +12 COMMAND   bit 7 set if the Z80 sent a command (never, here)
 *   +16 CMND      write: start a command
 * The card answers immediately, so the driver's timeouts never run out.
 *
 * EIRQ1, the card's interrupt to the 68000, is raised when command $0D has
 * set the interrupt flag and a block read or write finishes, as Minix expects.
 * It reaches the CPU only when --ssdcc-irq gives the INT LEVEL strap.
 *
 * A whole-drive image on SCSI ID 0 (--scsi 0=FILE, the memory board's disk)
 * also serves /h0 and /h1 when they have no image of their own: the card maps
 * units 2 and 3 through the drive's partition table, as the real card does
 * with the disk on the shared SCSI cable (docs/ssdcc-hard-disk.md).
 *
 * Images can be changed while running (control socket). A floppy change takes
 * effect at once; the OS notices it by itself. A SCSI disk change is held until
 * the next cold reset, because the OS sizes and reads a fixed disk only when it
 * starts. See docs/emulator-design.md, "SSDCC disk controller". */
#include "emu.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BLK 1024
#define NUNITS 4
#define MAXBLOCKS 65536u /* block numbers are 16 bits on the wire and in the root block */
#define VERSION 0x22     /* SSDCC ROM V2.2: >= 0x20, so the OS probes /h0 and /h1 */

/* Commands (ksrc/include/ssdd.h) */
enum {
    DCC_BLKREAD = 1, DCC_BLKWRITE = 2, DCC_ERRMES = 3, DCC_FLUSH = 6,
    DCC_GETDDROMVER = 10, DCC_SENDSSROMVER = 11, DCC_SETSTEP = 12, DCC_SETINT = 13, DCC_GETINT = 14,
    DCC_NEWDISK = 64, DCC_RES0 = 65, DCC_RES2 = 67,
};

/* Status codes are this emulator's own; the OS only shows the text that
 * DCC_ERRMES returns for them. The texts are the SSDCC V2.2 ROM's. */
/* The ROM puts the drive number into the /RDY and SCSI texts, so each unit has its own code.
 * /h0 and /h1 are separate images here, reported as SCSI IDs 0 and 1. */
enum { E_OK, E_NOREADY0, E_NOTFOUND, E_WPROT, E_UNIT, E_SCSI0, E_NOREADY1, E_SCSI1 };
static const char *const errtext[] = {
    [E_OK] = "No error",
    [E_NOREADY0] = "No /RDY signal from /F0",
    [E_NOREADY1] = "No /RDY signal from /F1",
    [E_NOTFOUND] = "Record not found",
    [E_WPROT] = "Write Protected",
    [E_UNIT] = "Unit No. requested is too big",
    [E_SCSI0] = "SCSI ID 0 is not responding",
    [E_SCSI1] = "SCSI ID 1 is not responding",
};

struct image {
    int fd; /* -1 = no image */
    bool ro;
    u32 nblocks;
    char *path;
    off_t base; /* byte offset of block 0: a partition of a whole-drive image */
};

static struct unit {
    struct image img;
    bool pending;          /* SCSI unit: a change waits for the next cold reset */
    bool from_drive;       /* SCSI unit: follows the partition table of the SCSI drive */
    struct image next;     /* the change (fd -1 = eject) */
    u32 reads, writes;
} units[NUNITS] = {[0 ... NUNITS - 1] = {.img.fd = -1, .next.fd = -1}};
static bool present;

/* EIRQ1 (docs/ssdcc-emulation.md, "Interrupts"). The V2.2 firmware raises it
 * before the status byte of each block read or write while the flag set by
 * $0D is non-zero. Reading SCLRINT clears it, and so does the interrupt
 * acknowledge: Minix never reads SCLRINT, so the line must drop by itself, as
 * a pulse from the V2.0 firmware Minix asks for would. */
static int irq_level;  /* INT LEVEL strap; 0 = not linked */
static u8 intflags[2]; /* from $0D, one bit per unit; only zero or non-zero matters */
static bool irq_pending;
static u64 irq_at;
#define IRQ_DELAY 4000 /* CPU cycles from the last command byte to EIRQ1 */

/* Bytes waiting for the 68000 */
static u8 outq[BLK + 8];
static int outlen, outpos;
static u8 last_out = 0xFF;

/* Command being received */
static int cmd;  /* 0 = idle */
static int argn; /* bytes received for it */
static u8 args[4];
static u8 wbuf[BLK];

static const char *const unitname[NUNITS] = {"fd0", "fd1", "hd0", "hd1"};

int ssdcc_unit_number(const char *name)
{
    for (int i = 0; i < NUNITS; i++)
        if (!strcmp(name, unitname[i])) return i;
    return -1;
}

static void image_close(struct image *im)
{
    if (im->fd >= 0) close(im->fd);
    free(im->path);
    *im = (struct image){.fd = -1};
}

/* Open an image file. Fails with a message in err; *im is untouched then. */
/* The ROM's bitmap buffers for /h0 and /h1 cover 40 MB and 16 MB (OS defect D5,
 * docs/ssdcc-hard-disk.md); a larger partition overwrites what follows. */
static void hd_size_warning(int unit, const struct image *im)
{
    static const u32 limit[NUNITS] = {0, 0, 40960, 16384};
    if (unit >= 2 && im->fd >= 0 && im->nblocks > limit[unit])
        fprintf(stderr,
                "warning: %s has %u blocks; the ROM's bitmap buffer for /h%d covers %u. Give blockdev at most %u\n",
                im->path, im->nblocks, unit - 2, limit[unit], limit[unit]);
}

/* A whole-drive image starts with a partition table whose first entry is sector 2,
 * not a root block; as a flat /h0 or /h1 image it would read as garbage. */
static void drive_image_warning(int unit, const struct image *im)
{
    u8 t[4];
    if (unit < 2 || im->fd < 0 || pread(im->fd, t, 4, 0) != 4) return;
    if ((t[0] | t[1] << 8 | (t[2] & 0x1F) << 16) == 2)
        fprintf(stderr, "warning: %s looks like a whole-drive image (partition table in sector 0); "
                        "attach it with --scsi 0=%s instead\n", im->path, im->path);
}

static bool image_open(struct image *im, const char *path, char *err, size_t errlen)
{
    bool ro = false;
    int fd = open(path, O_RDWR);
    if (fd < 0 && (errno == EACCES || errno == EROFS)) {
        fd = open(path, O_RDONLY);
        ro = true;
    }
    if (fd < 0) { snprintf(err, errlen, "%s: %s", path, strerror(errno)); return false; }
    struct stat st;
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size < BLK) {
        snprintf(err, errlen, "%s: not a disk image (a regular file of at least 1 KB)", path);
        close(fd);
        return false;
    }
    u64 n = (u64)st.st_size / BLK;
    if (n > MAXBLOCKS) {
        fprintf(stderr, "warning: %s has %llu blocks; 1616/OS can reach only the first %u (64 MB)\n", path,
                (unsigned long long)n, MAXBLOCKS);
        n = MAXBLOCKS;
    }
    *im = (struct image){.fd = fd, .ro = ro, .nblocks = (u32)n, .path = strdup(path)};
    return true;
}

static void image_describe(const struct image *im, char *buf, size_t len)
{
    if (im->fd < 0) snprintf(buf, len, "empty");
    else snprintf(buf, len, "%s, %u blocks, %s", im->path, im->nblocks, im->ro ? "read only" : "read-write");
}

bool ssdcc_present(void) { return present; }

/* Start-up: "empty" fits the card with nothing in that unit. */
bool ssdcc_attach(int unit, const char *path)
{
    struct unit *u = &units[unit];
    present = true;
    if (!strcmp(path, "empty")) {
        image_close(&u->img);
        return true;
    }
    char err[300], d[300];
    struct image im;
    if (!image_open(&im, path, err, sizeof err)) { fprintf(stderr, "%s\n", err); return false; }
    image_close(&u->img);
    u->img = im;
    hd_size_warning(unit, &im);
    drive_image_warning(unit, &im);
    image_describe(&im, d, sizeof d);
    fprintf(stderr, "ssdcc %s: %s\n", unitname[unit], d);
    return true;
}

bool ssdcc_busy(void) { return cmd != 0; }

/* Runtime change. path NULL = eject. Returns false with a reason in msg. */
bool ssdcc_change(int unit, const char *path, char *msg, size_t len)
{
    if (!present) {
        snprintf(msg, len, "no SSDCC card fitted (start with an image or \"empty\" for a unit, e.g. --fd0 empty)");
        return false;
    }
    struct unit *u = &units[unit];
    struct image im = {.fd = -1};
    if (path && !image_open(&im, path, msg, len)) return false;
    char d[300];
    hd_size_warning(unit, &im);
    image_describe(&im, d, sizeof d);
    if (unit < 2) {
        image_close(&u->img);
        u->img = im;
        snprintf(msg, len, "%s: %s", unitname[unit], d);
    } else {
        if (u->pending) image_close(&u->next);
        u->next = im;
        u->pending = true;
        snprintf(msg, len, "%s: %s at the next cold reset (\"reset cold\")", unitname[unit], d);
    }
    fprintf(stderr, "ssdcc %s\n", msg);
    return true;
}

/* Partition n of the drive table in t (1 KB, from sector 0 of SCSI ID 0): the
 * target, first sector and size in sectors. The start is in bits 0-20 of entry
 * n (low byte first) and the target mask in its top byte; scsiutil writes LUN + 1
 * there, which for LUN 0 is the same mask, 1 = ID 0. The size comes from
 * hdconfig's size field when its checksum is good, else it runs to the next
 * larger start (the memory board driver's rule), else to the end of the drive. */
static bool table_entry(const u8 *t, int n, int *id, u32 *start, u32 *size, u32 drive_sects)
{
    u32 raw[16];
    for (int i = 0; i < 16; i++)
        raw[i] = t[4 * i] | t[4 * i + 1] << 8 | t[4 * i + 2] << 16 | (u32)t[4 * i + 3] << 24;
    if ((raw[n] >> 21) & 7) return false; /* LUN other than 0: not modelled */
    u8 mask = (u8)(raw[n] >> 24);
    *id = mask ? __builtin_ctz(mask) : 0;
    *start = raw[n] & 0x1FFFFF;
    u8 sum = 0;
    for (int i = 0; i < 1023; i++) sum += t[i];
    const u8 *s = t + 256 + 12 * n;
    u32 hsize = (u32)s[0] << 24 | s[1] << 16 | s[2] << 8 | s[3];
    u32 next = n + 1 < 16 ? raw[n + 1] & 0x1FFFFF : 0;
    if (sum == t[1023] && hsize) *size = hsize;
    else if (next > *start) *size = next - *start;
    else if (n + 1 < 16 && next == *start) *size = 0;
    else *size = *start < drive_sects ? drive_sects - *start : 0;
    return *size > 0 && *start > 0;
}

/* Point unit n (2 or 3) at partition n - 2 of the SCSI drive, or leave it empty. */
static void map_unit(int n)
{
    struct unit *u = &units[n];
    image_close(&u->img);
    bool ro0;
    u32 sects0;
    const char *path0;
    int fd0 = ncr_drive_fd(0, &ro0, &sects0, &path0);
    u8 t[BLK];
    if (fd0 < 0 || pread(fd0, t, BLK, 0) != BLK) return;
    int id;
    u32 start, size;
    if (!table_entry(t, n - 2, &id, &start, &size, sects0)) return;
    bool ro;
    u32 sects;
    const char *path;
    int fd = ncr_drive_fd(id, &ro, &sects, &path);
    if (fd < 0 || start >= sects) return;
    if (size > sects - start) size = sects - start;
    u32 nb = size / 2;
    if (nb > MAXBLOCKS) nb = MAXBLOCKS;
    char name[300];
    snprintf(name, sizeof name, "%s partition %d (SCSI ID %d)", path, n - 2, id);
    u->img = (struct image){.fd = dup(fd), .ro = ro, .nblocks = nb, .path = strdup(name),
                            .base = (off_t)start * 512};
}

static void map_drive(bool log)
{
    for (int i = 2; i < NUNITS; i++) {
        if (!units[i].from_drive) continue;
        map_unit(i);
        if (!log) continue;
        char d[300];
        image_describe(&units[i].img, d, sizeof d);
        hd_size_warning(i, &units[i].img);
        fprintf(stderr, "ssdcc %s: %s\n", unitname[i], d);
    }
}

/* /h0 (and /h1) without an image of their own follow the drive on SCSI ID 0. */
void ssdcc_use_drive(bool hd0, bool hd1)
{
    present = true;
    units[2].from_drive = hd0;
    units[3].from_drive = hd1;
    map_drive(true);
}

void ssdcc_cold_reset(void)
{
    map_drive(false); /* the table may have changed (scsiutil -p, hdconfig) */
    for (int i = 0; i < NUNITS; i++) {
        struct unit *u = &units[i];
        if (!u->pending) continue;
        u->from_drive = false;
        image_close(&u->img);
        u->img = u->next;
        u->next = (struct image){.fd = -1};
        u->pending = false;
        char d[300];
        image_describe(&u->img, d, sizeof d);
        fprintf(stderr, "ssdcc %s: %s\n", unitname[i], d);
    }
}

/* One line per unit, for the control socket. */
void ssdcc_status(char *buf, size_t len)
{
    size_t n = 0;
    if (!present) { snprintf(buf, len, "ssdcc: not fitted\n"); return; }
    for (int i = 0; i < NUNITS && n < len; i++) {
        const struct unit *u = &units[i];
        char d[300], p[320] = "";
        image_describe(&u->img, d, sizeof d);
        if (u->pending) {
            char nd[300];
            image_describe(&u->next, nd, sizeof nd);
            snprintf(p, sizeof p, " (next cold reset: %s)", nd);
        }
        n += (size_t)snprintf(buf + n, len - n, "%s: %s; %u reads, %u writes%s\n", unitname[i], d, u->reads,
                              u->writes, p);
    }
}

static void out_reset(void) { outlen = outpos = 0; }
static void out_byte(u8 b) { if (outlen < (int)sizeof outq) outq[outlen++] = b; }

/* The firmware raises EIRQ1 just before it sends a block command's status byte. */
static void raise_irq(void)
{
    if (!(intflags[0] | intflags[1])) return;
    irq_pending = true;
    irq_at = emu_now() + IRQ_DELAY;
}

void ssdcc_set_irq_level(int level) { irq_level = level; }

int ssdcc_irq(void) { return irq_level && irq_pending && emu_now() >= irq_at ? irq_level : 0; }

void ssdcc_int_ack(int level)
{
    if (level == irq_level && ssdcc_irq()) irq_pending = false;
}

static int check_unit(int n, u32 block)
{
    if (n >= NUNITS) return E_UNIT;
    if (units[n].img.fd < 0) {
        static const int noimg[] = {E_NOREADY0, E_NOREADY1, E_SCSI0, E_SCSI1};
        return noimg[n];
    }
    if (block >= units[n].img.nblocks) return E_NOTFOUND;
    return E_OK;
}

static void do_read(int n, u32 block)
{
    int ec = check_unit(n, block);
    u8 buf[BLK];
    if (ec == E_OK && pread(units[n].img.fd, buf, BLK, units[n].img.base + (off_t)block * BLK) != BLK)
        ec = E_NOTFOUND;
    if (g_log_io) emu_log("SSDCC read unit %d block %u -> %d", n, block, ec);
    raise_irq();
    out_byte((u8)ec);
    if (ec == E_OK) {
        for (int i = 0; i < BLK; i++) out_byte(buf[i]);
        units[n].reads++;
    }
}

static void do_write(int n, u32 block)
{
    int ec = check_unit(n, block);
    if (ec == E_OK && units[n].img.ro) ec = E_WPROT;
    if (ec == E_OK && pwrite(units[n].img.fd, wbuf, BLK, units[n].img.base + (off_t)block * BLK) != BLK)
        ec = E_WPROT;
    if (g_log_io) emu_log("SSDCC write unit %d block %u -> %d", n, block, ec);
    if (ec == E_OK) units[n].writes++;
    raise_irq();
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
    case DCC_GETINT: out_byte(intflags[0]); out_byte(intflags[1]); cmd = 0; break;
    case DCC_BLKREAD: case DCC_BLKWRITE: case DCC_ERRMES: case DCC_FLUSH:
    case DCC_SENDSSROMVER: case DCC_SETSTEP: case DCC_NEWDISK: case DCC_SETINT:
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
    case DCC_SETINT:
        intflags[argn++] = v;
        if (argn == 2) {
            if (g_log_io) emu_log("SSDCC interrupt flags %02x%02x", intflags[0], intflags[1]);
            cmd = 0;
        }
        break;
    case DCC_NEWDISK: /* the card re-reads the partition table */
        map_drive(false);
        cmd = 0;
        break;
    case DCC_FLUSH: case DCC_SENDSSROMVER:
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
    case 0x03: /* SCLRINT */
        irq_pending = false;
        irq_update();
        return 0x00;
    default: return 0x00; /* COMMAND: the Z80 never sends commands here */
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
    intflags[0] = intflags[1] = 0;
    irq_pending = false;
    out_reset();
}

void ssdcc_report(void)
{
    if (!present) return;
    u32 r = 0, w = 0;
    for (int i = 0; i < NUNITS; i++) { r += units[i].reads; w += units[i].writes; }
    fprintf(stderr, "ssdcc: %u block reads, %u block writes\n", r, w);
}
