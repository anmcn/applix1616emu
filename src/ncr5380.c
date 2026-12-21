/* Memory board SCSI: the NCR5380 at $FFDE00 and the disks on its bus.
 *
 * The 1616/OS driver for this port is the scsidvr MRD (memory board support
 * disks; source scsidvr.c and ksrc/ssrom/scsi.c, haulio.as). It selects a
 * target without arbitration, sends six-byte commands, moves command and data
 * bytes with the 5380 in DMA mode, and handshakes the status and message bytes
 * by hand (REQ/ACK through the initiator command register).
 *
 * Address map (memory board manual scsi.doc, section 2.1), even bytes only:
 *   $FFDE00-$FFDE3F  5380 registers 0-7, eight bytes apart
 *   $FFDF00-$FFDF7F  the same with the wait state generator: an access waits
 *                    (the SCSI PAL holds /DTACK) until the 5380 asserts DRQ
 *   $FFDF80-$FFDFFF  ditto, and the access asserts /EOP to end the DMA transfer
 * The driver uses $FFDF00 (output) and $FFDF30 (input) and their EOP images.
 * The PAL asserts DACK in the wait window, so the 5380 treats any access there
 * as DMA data whatever the register bits; this model does the same. A disk
 * image is always ready, so a wait ends at once; an access with no DRQ pending
 * would wait for ever on the real board until the 1616's bus timeout, so it is
 * a bus error here (haulio() installs a handler for exactly that).
 *
 * The targets answer at once, so the driver's timeouts never run out. Each one
 * is a whole-drive image of 512-byte sectors, written in place; the MRD reads
 * its partition table from the first sectors itself. See
 * docs/emulator-design.md, "Memory board SCSI". */
#include "emu.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BASE 0xFFDE00u
#define SECT 512
#define NIDS 8

/* Initiator command register */
#define ICR_RST 0x80
#define ICR_AIP 0x40
#define ICR_ACK 0x10
#define ICR_BSY 0x08
#define ICR_SEL 0x04
#define ICR_ATN 0x02
#define ICR_DB 0x01
/* Mode register */
#define MR_DMA 0x02
#define MR_ARB 0x01
/* Bus phases as the target command register encodes them: MSG 4, C/D 2, I/O 1 */
enum { PH_DATAOUT = 0, PH_DATAIN = 1, PH_COMMAND = 2, PH_STATUS = 3, PH_MSGOUT = 6, PH_MSGIN = 7 };
#define PH_IO 1
/* Sense keys */
enum { SK_NONE = 0, SK_ILLEGAL = 5, SK_PROTECT = 7 };

struct target {
    int fd;
    bool ro;
    u32 nsect;
    char *path;
    u32 reads, writes;
    u8 sense_key, asc;
};

static bool present;
static struct target tg[NIDS];

/* 5380 registers */
static u8 odr, icr, mr, tcr, ipdata;
static enum { DMA_NONE, DMA_SEND, DMA_RECV } dma;
static bool end_dma;

/* SCSI bus, as driven by the selected target */
static int cur = -1;      /* target holding BSY, or -1: bus free */
static bool selecting;    /* BSY answered, SEL still asserted */
static bool req;
static int phase;
static u8 bus_in;         /* the byte the target drives in an input phase */
static bool ack_pending;  /* PIO: ACK asserted, byte taken; advance when ACK drops */
static u8 ack_byte;

/* The command being run */
static u8 cdb[12];
static int cdb_len, cdb_need;
static u8 buf[SECT];
static int buf_pos, buf_len;
static u32 lba, left;     /* sectors still to move after the one in buf */
static enum { X_NONE, X_READ, X_WRITE, X_DISCARD } xfer;
static u8 status_byte;
static u64 dma_bytes, bas_polls; /* --log-io: shows whether the wait state path ran */

static void bus_free(void)
{
    cur = -1;
    selecting = req = ack_pending = false;
    phase = PH_DATAOUT;
    xfer = X_NONE;
}

void ncr_reset(void)
{
    odr = icr = mr = tcr = ipdata = 0;
    dma = DMA_NONE;
    end_dma = false;
    bus_free();
}

void ncr_set_present(bool fitted) { present = fitted; }
bool ncr_present(void) { return present; }

/* ---- target ---- */

static void enter(int ph)
{
    phase = ph;
    req = true;
    if (ph == PH_DATAIN) bus_in = buf[buf_pos];
    else if (ph == PH_STATUS) bus_in = status_byte;
    else if (ph == PH_MSGIN) bus_in = 0; /* COMMAND COMPLETE */
}

static void finish(u8 st)
{
    status_byte = st;
    xfer = X_NONE;
    enter(PH_STATUS);
}

static void check(struct target *t, u8 key, u8 asc)
{
    t->sense_key = key;
    t->asc = asc;
    finish(2); /* CHECK CONDITION */
}

static bool load_sector(struct target *t)
{
    if (pread(t->fd, buf, SECT, (off_t)lba * SECT) != SECT) memset(buf, 0, SECT);
    t->reads++;
    lba++;
    buf_pos = 0;
    buf_len = SECT;
    return true;
}

static void data_in(int n)
{
    buf_pos = 0;
    buf_len = n;
    if (n == 0) finish(0);
    else enter(PH_DATAIN);
}

static void put32(u8 *p, u32 v)
{
    p[0] = (u8)(v >> 24);
    p[1] = (u8)(v >> 16);
    p[2] = (u8)(v >> 8);
    p[3] = (u8)v;
}

static void execute(void)
{
    struct target *t = &tg[cur];
    u8 op = cdb[0];
    int lun = cdb[1] >> 5;
    u32 a, n;
    if (g_log_io) emu_log("SCSI %d: command %02x %02x %02x %02x %02x %02x", cur, cdb[0], cdb[1], cdb[2], cdb[3],
                          cdb[4], cdb[5]);
    if (lun != 0 && op != 0x03 && op != 0x12) { check(t, SK_ILLEGAL, 0x25); return; } /* LUN not supported */
    switch (op) {
    case 0x00: case 0x01: case 0x04: case 0x0B: case 0x16: case 0x17: case 0x1B: case 0x1E: case 0x2B:
    case 0x2F: /* test unit ready, rezero, format, seek, reserve, release, start/stop, lock, seek(10), verify */
        t->sense_key = SK_NONE;
        t->asc = 0;
        finish(0);
        return;
    case 0x03: /* request sense: 4-byte (SCSI-1) form when the length is 0, else extended */
        memset(buf, 0, 18);
        if (cdb[4] == 0) {
            buf[0] = t->sense_key ? 0x70 : 0; /* error class 7 if anything is pending */
            n = 4;
        } else {
            buf[0] = 0x70;
            buf[2] = t->sense_key;
            buf[7] = 10;
            buf[12] = t->asc;
            n = cdb[4] < 18 ? cdb[4] : 18;
        }
        t->sense_key = SK_NONE;
        t->asc = 0;
        data_in((int)n);
        return;
    case 0x12: /* inquiry */
        memset(buf, 0, 36);
        buf[0] = lun ? 0x7F : 0x00; /* direct access; no device on other LUNs */
        buf[2] = 1;                 /* SCSI-1 */
        buf[4] = 31;
        memcpy(buf + 8, "EMU1616 DISK IMAGE      1.0 ", 28);
        n = cdb[4] ? cdb[4] : 36;
        data_in((int)(n < 36 ? n : 36));
        return;
    case 0x1A: /* mode sense(6): header and one block descriptor */
        memset(buf, 0, 12);
        buf[0] = 11;
        buf[2] = t->ro ? 0x80 : 0;
        buf[3] = 8;
        put32(buf + 4, t->nsect & 0xFFFFFF);
        put32(buf + 8, SECT);
        n = cdb[4] ? cdb[4] : 12;
        data_in((int)(n < 12 ? n : 12));
        return;
    case 0x25: /* read capacity */
        put32(buf, t->nsect - 1);
        put32(buf + 4, SECT);
        data_in(8);
        return;
    case 0x15: /* mode select(6): take the parameters and ignore them */
        if (cdb[4] == 0) { finish(0); return; }
        xfer = X_DISCARD;
        buf_pos = 0;
        buf_len = cdb[4];
        left = 0;
        enter(PH_DATAOUT);
        return;
    case 0x08: case 0x0A: /* read(6), write(6) */
        a = ((u32)(cdb[1] & 0x1F) << 16) | (cdb[2] << 8) | cdb[3];
        n = cdb[4] ? cdb[4] : 256;
        break;
    case 0x28: case 0x2A: /* read(10), write(10) */
        a = ((u32)cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];
        n = (cdb[7] << 8) | cdb[8];
        if (n == 0) { finish(0); return; }
        break;
    default:
        check(t, SK_ILLEGAL, 0x20); /* invalid command operation code */
        return;
    }
    if (a >= t->nsect || n > t->nsect - a) { check(t, SK_ILLEGAL, 0x21); return; } /* LBA out of range */
    bool rd = (op == 0x08 || op == 0x28);
    if (!rd && t->ro) { check(t, SK_PROTECT, 0x27); return; }
    lba = a;
    left = n - 1;
    if (rd) {
        xfer = X_READ;
        load_sector(t);
        enter(PH_DATAIN);
    } else {
        xfer = X_WRITE;
        buf_pos = 0;
        buf_len = SECT;
        enter(PH_DATAOUT);
    }
}

static int cdb_length(u8 op)
{
    switch (op >> 5) {
    case 0: return 6;
    case 1: case 2: return 10;
    case 5: return 12;
    default: return 6;
    }
}

/* One byte has crossed the bus (v is the byte, in an output phase): the
 * target moves on, asserting REQ for the next byte or phase, or freeing the bus. */
static void step(u8 v)
{
    struct target *t = &tg[cur];
    req = false;
    switch (phase) {
    case PH_MSGOUT: /* IDENTIFY or anything else: carry on to the command */
        cdb_len = 0;
        enter((icr & ICR_ATN) ? PH_MSGOUT : PH_COMMAND);
        break;
    case PH_COMMAND:
        cdb[cdb_len++] = v;
        if (cdb_len == 1) cdb_need = cdb_length(v);
        if (cdb_len >= cdb_need) execute();
        else enter(PH_COMMAND);
        break;
    case PH_DATAOUT:
        buf[buf_pos++] = v;
        if (buf_pos < buf_len) { enter(PH_DATAOUT); break; }
        if (xfer == X_WRITE) {
            if (pwrite(t->fd, buf, SECT, (off_t)lba * SECT) != SECT) { check(t, 3, 0x0C); break; } /* write error */
            t->writes++;
            lba++;
        }
        if (xfer == X_WRITE && left) {
            left--;
            buf_pos = 0;
            enter(PH_DATAOUT);
        } else {
            finish(0);
        }
        break;
    case PH_DATAIN:
        if (++buf_pos < buf_len) { enter(PH_DATAIN); break; }
        if (xfer == X_READ && left) {
            left--;
            load_sector(t);
            enter(PH_DATAIN);
        } else {
            finish(0);
        }
        break;
    case PH_STATUS:
        enter(PH_MSGIN);
        break;
    default: /* MSGIN: command complete, the target lets go of the bus */
        bus_free();
        break;
    }
}

/* ---- 5380 ---- */

static bool bsy(void) { return cur >= 0 || (icr & ICR_BSY); }
static bool phase_match(void) { return cur >= 0 && !selecting && (phase & 7) == (tcr & 7); }

static bool drq(void)
{
    if (!(mr & MR_DMA) || dma == DMA_NONE || end_dma || !req || !phase_match()) return false;
    return dma == DMA_SEND ? !(phase & PH_IO) : (phase & PH_IO);
}

static void write_icr(u8 v)
{
    u8 old = icr;
    icr = v & 0x9F;
    if (icr & ICR_RST) { /* SCSI bus reset: every target lets go */
        bus_free();
        dma = DMA_NONE;
        return;
    }
    /* Selection: SEL with the target's ID bit on the data bus, bus free */
    if ((icr & ICR_SEL) && !(old & ICR_SEL) && cur < 0 && (icr & ICR_DB)) {
        int bits = __builtin_popcount(odr);
        for (int id = 0; id < NIDS; id++) {
            if (!(odr & (1u << id)) || tg[id].fd < 0) continue;
            if (id == 6 && bits > 1) continue; /* the 1616's own ID */
            cur = id;
            selecting = true;
            req = false;
            if (g_log_io) emu_log("SCSI %d: selected", id);
            break;
        }
    }
    if (selecting && !(icr & ICR_SEL)) { /* SEL released: the information phases start */
        selecting = false;
        cdb_len = 0;
        enter((icr & ICR_ATN) ? PH_MSGOUT : PH_COMMAND);
    }
    if (cur < 0 || selecting) return;
    /* Programmed I/O handshake: ACK takes the byte, dropping ACK moves on */
    if ((icr & ICR_ACK) && !(old & ICR_ACK) && req) {
        ack_byte = (phase & PH_IO) ? bus_in : odr;
        req = false;
        ack_pending = true;
    } else if (!(icr & ICR_ACK) && (old & ICR_ACK) && ack_pending) {
        ack_pending = false;
        req = true; /* step() expects the byte still on offer */
        step(ack_byte);
    }
}

static u8 read_reg(int r)
{
    switch (r) {
    case 0: /* current SCSI data */
        if (cur >= 0 && !selecting && (phase & PH_IO)) return bus_in;
        return (icr & ICR_DB) ? odr : 0;
    case 1: return (u8)(icr | ((mr & MR_ARB) && cur < 0 ? ICR_AIP : 0));
    case 2: return mr;
    case 3: return tcr & 0x0F;
    case 4: { /* current SCSI bus status */
        u8 v = 0;
        if (icr & ICR_RST) v |= 0x80;
        if (bsy()) v |= 0x40;
        if (req && cur >= 0 && !selecting) v |= 0x20;
        if (cur >= 0 && !selecting) v |= (u8)((phase & 4 ? 0x10 : 0) | (phase & 2 ? 0x08 : 0) | (phase & 1 ? 0x04 : 0));
        if (icr & ICR_SEL) v |= 0x02;
        return v;
    }
    case 5: { /* bus and status */
        u8 v = 0;
        bas_polls++;
        if (end_dma) v |= 0x80;
        if (drq()) v |= 0x40;
        if (phase_match()) v |= 0x08;
        if (icr & ICR_ATN) v |= 0x02;
        if (icr & ICR_ACK) v |= 0x01;
        return v;
    }
    case 6: return ipdata;
    default: return 0; /* reset parity/interrupt: nothing to clear */
    }
}

static void write_reg(int r, u8 v)
{
    switch (r) {
    case 0: odr = v; break;
    case 1: write_icr(v); break;
    case 2:
        mr = v;
        if (!(v & MR_DMA)) { dma = DMA_NONE; end_dma = false; }
        break;
    case 3: tcr = v & 0x0F; break;
    case 4: break; /* select enable: no reselection here */
    case 5: if (mr & MR_DMA) { dma = DMA_SEND; end_dma = false; } break;
    case 6: break; /* start DMA target receive: target mode is not modelled */
    default: if (mr & MR_DMA) { dma = DMA_RECV; end_dma = false; } break;
    }
}

bool ncr_read(u32 a, u8 *v)
{
    u32 off = (a & 0xFFFFFF) - BASE;
    if (a & 1) { *v = 0xFF; return true; } /* the 5380 is on the upper data lane */
    if (!(off & 0x100)) {
        *v = read_reg((off >> 3) & 7);
        return true;
    }
    if (!drq()) {
        if (g_log_io) emu_log("SCSI: DMA read with no DRQ at %06x", a & 0xFFFFFF);
        return false;
    }
    *v = ipdata = bus_in;
    dma_bytes++;
    if (off & 0x80) end_dma = true;
    step(0);
    return true;
}

bool ncr_write(u32 a, u8 v)
{
    u32 off = (a & 0xFFFFFF) - BASE;
    if (a & 1) return true;
    if (!(off & 0x100)) {
        write_reg((off >> 3) & 7, v);
        return true;
    }
    if (!drq()) {
        if (g_log_io) emu_log("SCSI: DMA write with no DRQ at %06x", a & 0xFFFFFF);
        return false;
    }
    odr = v;
    dma_bytes++;
    if (off & 0x80) end_dma = true;
    step(v);
    return true;
}

/* ---- images ---- */

bool ncr_attach(int id, const char *path)
{
    if (id < 0 || id >= NIDS) { fprintf(stderr, "--scsi: ID %d out of range (0-7)\n", id); return false; }
    struct target *t = &tg[id];
    bool ro = false;
    int fd = open(path, O_RDWR);
    if (fd < 0 && (errno == EACCES || errno == EROFS)) {
        fd = open(path, O_RDONLY);
        ro = true;
    }
    if (fd < 0) { fprintf(stderr, "%s: %s\n", path, strerror(errno)); return false; }
    struct stat st;
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size < 2 * SECT) {
        fprintf(stderr, "%s: not a SCSI disk image (a regular file of at least 1 KB)\n", path);
        close(fd);
        return false;
    }
    if (st.st_size % SECT)
        fprintf(stderr, "warning: %s is not a whole number of %d-byte sectors; the tail is ignored\n", path, SECT);
    if (id == 6) fprintf(stderr, "warning: SCSI ID 6 is the 1616's own ID; the driver cannot select it\n");
    if (t->fd >= 0) close(t->fd);
    free(t->path);
    *t = (struct target){.fd = fd, .ro = ro, .nsect = (u32)(st.st_size / SECT), .path = strdup(path)};
    return true;
}

/* The open image of target id, for the SSDCC's view of the same drive; -1 if none. */
int ncr_drive_fd(int id, bool *ro, u32 *nsect, const char **path)
{
    if (id < 0 || id >= NIDS || tg[id].fd < 0) return -1;
    *ro = tg[id].ro;
    *nsect = tg[id].nsect;
    *path = tg[id].path;
    return tg[id].fd;
}

void ncr_init(void)
{
    for (int i = 0; i < NIDS; i++) tg[i].fd = -1;
    ncr_reset();
}

void ncr_report(void)
{
    u32 r = 0, w = 0;
    bool any = false;
    for (int i = 0; i < NIDS; i++)
        if (tg[i].fd >= 0) { any = true; r += tg[i].reads; w += tg[i].writes; }
    if (any) fprintf(stderr, "scsi: %u sector reads, %u sector writes\n", r, w);
    if (any && g_log_io)
        fprintf(stderr, "scsi: %llu DMA bytes, %llu bus and status reads\n", (unsigned long long)dma_bytes,
                (unsigned long long)bas_polls);
}
