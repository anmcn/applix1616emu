/* Address decode, RAM, ROM and the latch space of the Applix 1616.
 *
 * Sources: Hardware manual chapter 3 (memory map) and chapter 4 (EPROMs, RAMs),
 * ksrc/ssrom/as.as (RAM sizing and bus error probes).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "emu.h"
#include "m68k.h"

#define ONBOARD_SIZE 0x80000u
#define ROM_SIZE 0x20000u

static u8 rom[ROM_SIZE];
static u8 onboard[ONBOARD_SIZE];
static u8 *expram;          /* expansion RAM, exp_mb megabytes */
static int exp_mb;
static bool overlay = true; /* ROM answers everywhere after reset until the first write */

u8 g_vidlatch, g_centlatch, g_daclatch, g_amuxlatch;
u8 g_palette[4];
u8 g_dip = 0xB0;            /* bit7 run mode, bit6 clear = video console, bits5-4 = RAM disk size */

/* Reading a write-only or unconnected lane: the bus floats high. */
#define FLOAT8 0xFF

void bus_init(int expansion_mb)
{
    free(expram);
    exp_mb = expansion_mb;
    expram = expansion_mb ? calloc((size_t)expansion_mb, 1u << 20) : NULL;
    memset(onboard, 0, sizeof onboard);
}

bool bus_load_rom_archive(const char *path)
{
    static u8 h[ROM_SIZE / 2], l[ROM_SIZE / 2];
    char err[512];
    if (!arc_read_rom(path, h, l, err, sizeof err)) { fprintf(stderr, "%s\n", err); return false; }
    bus_load_rom_data(h, l);
    return true;
}

void bus_load_rom_data(const u8 *h, const u8 *l)
{
    for (u32 i = 0; i < ROM_SIZE / 2; i++) {
        rom[2 * i] = h[i];     /* U25H: even addresses (D8-D15) */
        rom[2 * i + 1] = l[i]; /* U26L: odd addresses (D0-D7) */
    }
}

bool bus_load_rom(const char *high_path, const char *low_path)
{
    /* Each half is a plain file or a .gz (or a .zip holding it alone). */
    char err[512];
    size_t nh = 0, nl = 0;
    u8 *h = arc_read_file(high_path, &nh, err, sizeof err), *l = h ? arc_read_file(low_path, &nl, err, sizeof err) : NULL;
    bool ok = h && l && nh == ROM_SIZE / 2 && nl == ROM_SIZE / 2;
    if (!h || !l) fprintf(stderr, "%s\n", err);
    else if (!ok) fprintf(stderr, "ROM halves are %zu and %zu bytes, not %d\n", nh, nl, ROM_SIZE / 2);
    if (ok) bus_load_rom_data(h, l);
    free(h);
    free(l);
    return ok;
}

/* 1616/OS V4.5a's enterproc (ROM offset $7C6) builds the scheduler's resume
 * frame with move sr,-(sp) on top of its own return address: a 68000 frame.
 * A 68010 rte pops 8 bytes from it, so the scheduler's stack rises 2 bytes on
 * every context switch until the scheduler's locals are overwritten. See
 * docs/68010-scheduler-frame.md.
 *
 * The replacement, placed in unused ROM space, moves the return address down
 * 2 bytes and puts a zero format word above it, so the frame is a proper
 * 68010 short frame (SR, PC, format 0) and rte leaves SP where the caller
 * expects. The original entry becomes a jmp to it. The ROM checksum the OS
 * prints at boot changes (the spare space is all $FFFF, so it cannot be
 * balanced).
 *
 * Returns 0 if patched, -1 if the ROM does not contain the expected code. */
#define EP_OFF 0x7C6u
#define EP_NEW 0x1FE00u

int bus_patch_enterproc(void)
{
    static const u8 orig[24] = {
        0x40, 0xE7,             /* move.w sr,-(sp) */
        0x20, 0x2F, 0x00, 0x06, /* move.l 6(sp),d0 */
        0x48, 0xE7, 0x7F, 0xFE, /* movem.l d1-d7/a0-a6,-(sp) */
        0x23, 0xCF, 0, 0, 0, 0, /* move.l sp,_syssp (address checked below) */
        0x2E, 0x40,             /* movea.l d0,sp */
        0x4C, 0xDF, 0x7F, 0xFF, /* movem.l (sp)+,d0-d7/a0-a6 */
        0x4E, 0x73,             /* rte */
    };
    u8 *p = rom + EP_OFF;
    for (int i = 0; i < 24; i++)
        if (i < 12 || i > 15 ? p[i] != orig[i] : false) return -1;
    for (u32 i = EP_NEW; i < ROM_SIZE; i++)
        if (rom[i] != 0xFF) return -1; /* the space must be unused */

    static u8 img[ROM_SIZE]; /* work on a copy; the ROM changes only if everything succeeds */
    memcpy(img, rom, ROM_SIZE);
    const u8 *syssp = p + 12; /* the 32-bit address of _syssp, copied from the original */
    u8 code[] = {
        0x55, 0x8F,             /* subq.l #2,sp          make room for the format word */
        0x2E, 0xAF, 0x00, 0x02, /* move.l 2(sp),(sp)     return address down 2 bytes */
        0x42, 0x6F, 0x00, 0x04, /* clr.w 4(sp)           format 0, vector offset 0 */
        0x40, 0xE7,             /* move.w sr,-(sp) */
        0x20, 0x2F, 0x00, 0x08, /* move.l 8(sp),d0       the argument: user SP */
        0x48, 0xE7, 0x7F, 0xFE, /* movem.l d1-d7/a0-a6,-(sp) */
        0x23, 0xCF, syssp[0], syssp[1], syssp[2], syssp[3], /* move.l sp,_syssp */
        0x2E, 0x40,             /* movea.l d0,sp */
        0x4C, 0xDF, 0x7F, 0xFF, /* movem.l (sp)+,d0-d7/a0-a6 */
        0x4E, 0x73,             /* rte */
    };
    memcpy(img + EP_NEW, code, sizeof code);
    u32 target = 0x500000u + EP_NEW;
    u8 *q = img + EP_OFF;
    const u8 jmp[6] = { 0x4E, 0xF9, (u8)(target >> 24), (u8)(target >> 16), (u8)(target >> 8), (u8)target };
    memcpy(q, jmp, sizeof jmp);
    for (int i = 6; i < 24; i += 2) { q[i] = 0x4E; q[i + 1] = 0x71; } /* nop: unreachable */

    memcpy(rom, img, ROM_SIZE);
    return 0;
}

void bus_reset(void)
{
    overlay = true;
    led_reset(emu_now());
    ssdcc_reset();
    g_vidlatch = g_centlatch = g_daclatch = g_amuxlatch = 0;
    led_set(LED_STATUS, !(g_amuxlatch & 8), emu_now()); /* LED1 is active low */
    memset(g_palette, 0, sizeof g_palette);
}

void bus_set_dip(u8 v) { g_dip = v; }
u32 obram_base(void) { return (u32)exp_mb << 20; }
const u8 *obram(void) { return onboard; }

/* The first megabyte slot at or after the expansion RAM holds the 512 KB
 * on-board RAM; the 19 address lines it uses make it appear twice in the slot
 * (the RAM sizing code in as.as depends on this). */
static inline u8 *ram_at(u32 a)
{
    u32 mb = a >> 20;
    if ((int)mb < exp_mb) return expram + a;
    if ((int)mb == exp_mb && mb <= 4) return onboard + (a & (ONBOARD_SIZE - 1));
    return NULL;
}

u8 *bus_ram_ptr(u32 addr, u32 len)
{
    u8 *p = ram_at(addr & 0xFFFFFF);
    if (!p || len == 0) return p;
    u8 *q = ram_at((addr + len - 1) & 0xFFFFFF);
    return (q && q - p == (long)(len - 1)) ? p : NULL;
}

/* ---- peripheral byte accesses ---- */

enum { R_OK, R_BERR };

static int io_read8(u32 a, u8 *out)
{
    u32 top = a >> 20;
    if (top == 6) { *out = FLOAT8; return R_OK; } /* latches are write only */
    /* top == 7: bits 8,7 select the device; the rest repeat every 512 bytes */
    switch ((a >> 7) & 3) {
    case 0: /* SCC on the upper lane: A1 = data/control, A2 = channel A/B */
        *out = (a & 1) ? FLOAT8 : scc_read((a >> 2) & 1, (a >> 1) & 1);
        break;
    case 1: /* input port on the lower lane */
        *out = (a & 1) ? g_dip : FLOAT8;
        break;
    case 2: /* VIA on the upper lane, registers 2 bytes apart */
        *out = (a & 1) ? FLOAT8 : via_read((a >> 1) & 15);
        break;
    default: /* CRTC: A1 selects data register */
        *out = (a & 1) ? FLOAT8 : crtc_read((a >> 1) & 1);
        break;
    }
    irq_update();
    return R_OK;
}

static void io_write8(u32 a, u8 v)
{
    u32 top = a >> 20;
    if (top == 6) {
        if (a & 1) { /* latches on the lower lane, A8-A7 select */
            switch ((a >> 7) & 3) {
            case 0: g_centlatch = v; break;
            case 1: g_daclatch = v; audio_dac(v); break;
            case 2: g_vidlatch = v; break;
            default: g_amuxlatch = v; audio_mux(v); led_set(LED_STATUS, !(v & 8), emu_now()); break;
            }
        } else { /* palette entries 0-3 at 600000/20/40/60, upper lane */
            g_palette[(a >> 5) & 3] = v & 15;
        }
        if (g_log_io) emu_log("LATCH %06x <- %02x", a, v);
        return;
    }
    switch ((a >> 7) & 3) {
    case 0: if (!(a & 1)) scc_write((a >> 2) & 1, (a >> 1) & 1, v); break;
    case 1: break; /* input port is read only */
    case 2: if (!(a & 1)) via_write((a >> 1) & 15, v); break;
    default: if (!(a & 1)) crtc_write((a >> 1) & 1, v); break;
    }
    irq_update();
}

/* ---- the CPU-facing accesses; Musashi calls these ---- */

/* SSDCC card window on the expansion bus: $FFFFC0-$FFFFDF, top of the map */
#define SSDCC_LO 0xFFFFC0u
/* Memory board NCR5380 and its wait state windows: $FFDE00-$FFDFFF */
#define NCR_LO 0xFFDE00u
#define NCR_HI 0xFFE000u
static inline bool ncr_at(u32 a) { return a >= NCR_LO && a < NCR_HI && ncr_present(); }

static u32 watch_lo = 1, watch_hi = 0;

void bus_watch(u32 lo, u32 hi)
{
    watch_lo = lo;
    watch_hi = hi;
}

static inline void watch_check(u32 a, int size, u32 v)
{
    a &= 0xFFFFFF;
    if (a < watch_hi && a + size > watch_lo) emu_log("WRITE%d %06x <- %0*x", size, a, size * 2, v);
}

/* --log-rom-writes: a write to the ROM area is dropped, as on the board, so a
 * program or OS write to initialised data (which sits in ROM) is lost without
 * a trace. Log the first write to each address (the log line has the PC) and
 * count them all; bus_report_rom_writes() prints the total at exit. */
bool g_log_rom_writes;
static u32 romw_addr[256];
static int romw_n;
static unsigned long long romw_total;

static void rom_write(u32 a, int size, u32 v)
{
    if (!g_log_rom_writes) return;
    romw_total++;
    for (int i = 0; i < romw_n; i++)
        if (romw_addr[i] == a) return;
    if (romw_n < 256) romw_addr[romw_n++] = a;
    emu_log("ROM write%d %06x <- %0*x", size, a, size * 2, v);
}

void bus_report_rom_writes(void)
{
    if (g_log_rom_writes)
        fprintf(stderr, "rom writes: %llu to %d address%s%s\n", romw_total, romw_n, romw_n == 1 ? "" : "es",
                romw_n == 256 ? " (or more)" : "");
}

/* A bus error raised while the CPU is still taking a bus error (for example the
 * stack is unmapped) is a double bus fault: the real 68000 halts. Musashi's own
 * reaction is to read an address that bus errors again, which would recurse
 * without end. Note it and let the exception finish; the main loop stops the CPU. */
static bool berr_active, halted;

bool bus_halted(void) { return halted; }
void bus_clear_halt(void) { halted = false; berr_active = false; }
void bus_instruction_start(void) { berr_active = false; }

static inline bool berr_unmapped(u32 a, int write)
{
    if (g_log_io) emu_log("BUSERR %s %06x", write ? "write" : "read", a);
    if (berr_active) {
        if (!halted) emu_log("double bus fault (%s %06x)", write ? "write" : "read", a);
        halted = true;
        return true;
    }
    berr_active = true;
    m68k_pulse_bus_error(); /* does not return */
    return true;
}

/* A ROM read. With the SmartWatch fitted, every cycle that selects the low
 * ROM (odd addresses, and word reads) is also an access to the chip. */
static inline u8 rom_byte(u32 a)
{
    if (g_smartwatch && (a & 1)) {
        int v = smartwatch_access(a);
        if (v >= 0) return (u8)v;
    }
    return rom[a & (ROM_SIZE - 1)];
}

static inline u8 read_byte(u32 a)
{
    a &= 0xFFFFFF;
    if (overlay) return rom_byte(a);
    u8 *p = ram_at(a);
    if (p) return *p;
    switch (a >> 20) {
    case 5: return rom_byte(a);
    case 6:
    case 7: {
        u8 v;
        io_read8(a, &v);
        return v;
    }
    case 15:
        if (bridge_at(a)) {
            u8 v;
            if (bridge_read(a, &v)) return v;
        }
        if (a >= SSDCC_LO && ssdcc_present()) return ssdcc_read(a);
        if (ncr_at(a)) {
            u8 v;
            if (ncr_read(a, &v)) return v;
        }
        break;
    }
    berr_unmapped(a, 0);
    return 0;
}

static inline void write_byte(u32 a, u8 v)
{
    a &= 0xFFFFFF;
    watch_check(a, 1, v);
    overlay = false; /* any write restores the normal memory map */
    u8 *p = ram_at(a);
    if (p) { *p = v; return; }
    switch (a >> 20) {
    case 5: rom_write(a, 1, v); return; /* ROM: no effect (but ended the overlay) */
    case 6:
    case 7: io_write8(a, v); return;
    case 15:
        if (bridge_write(a, v)) return;
        if (a >= SSDCC_LO && ssdcc_present()) { ssdcc_write(a, v); return; }
        if (ncr_at(a) && ncr_write(a, v)) return;
        break;
    }
    berr_unmapped(a, 1);
}

u8 bus_peek8(u32 a)
{
    a &= 0xFFFFFF;
    if (overlay) return rom[a & (ROM_SIZE - 1)];
    u8 *p = ram_at(a);
    if (p) return *p;
    if ((a >> 20) == 5) return rom[a & (ROM_SIZE - 1)];
    return 0xFF;
}

unsigned int m68k_read_memory_8(unsigned int a) { return read_byte(a); }

unsigned int m68k_read_memory_16(unsigned int a)
{
    a &= 0xFFFFFF;
    u8 *p;
    if (!overlay && (p = ram_at(a)) != NULL) return (p[0] << 8) | p[1];
    if (overlay || (a >> 20) == 5) return (rom[a & (ROM_SIZE - 1)] << 8) | rom_byte(a + 1);
    if ((a >> 20) == 6 || (a >> 20) == 7 || (a >= SSDCC_LO && ssdcc_present()) || ncr_at(a) || bridge_at(a)) {
        u8 hi = read_byte(a), lo = read_byte(a + 1);
        return (hi << 8) | lo;
    }
    berr_unmapped(a, 0);
    return 0;
}

unsigned int m68k_read_memory_32(unsigned int a)
{
    unsigned int hi = m68k_read_memory_16(a);
    return (hi << 16) | m68k_read_memory_16(a + 2);
}

void m68k_write_memory_8(unsigned int a, unsigned int v) { write_byte(a, (u8)v); }

void m68k_write_memory_16(unsigned int a, unsigned int v)
{
    a &= 0xFFFFFF;
    watch_check(a, 2, v);
    u8 *p;
    overlay = false;
    if ((p = ram_at(a)) != NULL) { p[0] = (u8)(v >> 8); p[1] = (u8)v; return; }
    switch (a >> 20) {
    case 5: rom_write(a, 2, v); return;
    case 6:
    case 7: write_byte(a, (u8)(v >> 8)); write_byte(a + 1, (u8)v); return;
    case 15:
        if ((a >= SSDCC_LO && ssdcc_present()) || ncr_at(a) || bridge_at(a)) { write_byte(a, (u8)(v >> 8)); write_byte(a + 1, (u8)v); return; }
        break;
    }
    berr_unmapped(a, 1);
}

void m68k_write_memory_32(unsigned int a, unsigned int v)
{
    m68k_write_memory_16(a, v >> 16);
    m68k_write_memory_16(a + 2, v & 0xFFFF);
}

/* The disassembler must not cause bus errors or side effects. */
unsigned int m68k_read_disassembler_8(unsigned int a) { return bus_peek8(a); }
unsigned int m68k_read_disassembler_16(unsigned int a) { return (bus_peek8(a) << 8) | bus_peek8(a + 1); }
unsigned int m68k_read_disassembler_32(unsigned int a)
{
    return (m68k_read_disassembler_16(a) << 16) | m68k_read_disassembler_16(a + 2);
}
