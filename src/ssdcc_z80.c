/* The SSDCC card at the Z80 level (--ssdcc-rom FILE): the card's own
 * firmware runs on an emulated Z80 (vendor/z80) instead of the command-level
 * model in ssdcc.c. Phase 1 of docs/ssdcc-emulation.md, "Proposed: Z80
 * level": the Z80 at 8 MHz, the EPROM, RAM0, the drive select latch, the
 * input port and the two one-byte handshake latches; the WD1772 and its two
 * drives (wd1772.c, phase 2) serve the fd0 and fd1 images. The card's NCR5380
 * (ncr5380.c, phase 3) is on the SCSI bus it shares with the memory board,
 * with the --scsi drives. The Z8530 is not fitted.
 *
 * Z80 memory (card manual, section 2): EPROM at 0000-5FFF; 8000-FFFF is RAM0
 * (U1) while the latch's BANK bit is low and RAM1 (U2) while it is high, and
 * 6000-7FFF is always RAM0's top 8 KB. --ssdcc-ram 64 (the default) fits a
 * 32 KB 62256 in U1 and in U2, 32 in U1 only, and 8 the kit's 8 KB 6264 in
 * U1, which repeats through 8000-FFFF. The latch's MAP bit puts RAM0 over the
 * EPROM at 0000-5FFF, for ZRDOS (rom_at below).
 *
 * Wait states: the manual says all I/O and ROM reads get one, which makes
 * Greyham's drive speed loop 63 T-states and the drive "Too Fast". His
 * UTILITYS.DOC gives about 27775 counts for 300 rpm, 57.6 T-states for that
 * 51 T-state loop, which only a wait on each opcode fetch from the EPROM fits
 * (58 T-states, 27586 counts). So only M1 cycles from the EPROM wait here
 * (docs/ssdcc-emulation.md, open item 11).
 *
 * I/O: the ZPAL decodes A7-A5, and 00-1F is split into 8-port blocks:
 *   00 PORT   read: bit 0 SCOMMAND, 1 ZRXRDY, 2 ZTXRDY, 3 diagnostic switch (high = off)
 *   08 LATCH  write: drive select latch (bit 6 BANK); read: the latch's bits
 *             7-2, then /DISK CHANGE (bit 1) and /READY (bit 0)
 *   10 ZINTS  write: EIRQ1 to the 68000 (bit 0 low raises, high drops it);
 *             read (ZCLRINT): clear the Z80's interrupt from the 68000
 *   18 SDATA  read: byte from the 68000; write: byte to the 68000; a write
 *             to 1C-1F (A2 high) also sets ZCOMMAND, which the 68000 reads
 *             at FFFFCD (ZRDOS sends with OUT (1C))
 *   20-27 NCR5380 registers, 28-3F its DMA data (DACK); 40-5F WD1772;
 *   60-7F Z8530; 80-FF nothing
 *
 * The 68000 polls the card, so the Z80 is run up to the 68000's time at
 * every access to the card's registers and once per CPU slice
 * (ssdcc_z80_advance); a byte then crosses each latch in the right order. */
#include "emu.h"
#include "z80.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define ROMSZ 0x6000
#define RAMMAX 0x8000
#define Z80_HZ 8000000u

static bool fitted;
static z80 cpu;
static u8 rom[ROMSZ];
static u8 ram0[RAMMAX], ram1[RAMMAX];
static u32 ram0_size = 0x8000, ram1_size = 0x8000; /* U1 8 or 32 KB; U2 none or 32 KB */
static u8 latch;           /* drive select latch, as last written */
static u8 to_z80, to_68k;  /* the two handshake latches */
static bool to_z80_full, to_68k_full, cmdflag;
static bool zcmdflag;       /* ZCOMMAND: the Z80's A2 when it last wrote SDATA (1C, not 18) */
static bool eirq;          /* EIRQ1 towards the 68000 */
static u64 z80_base;       /* Z80 cycles before the last reset */
static u64 port_log[256];  /* --log-io: accesses per port, for the report */

#define BANK 0x40
#define MAP 0x80

/* The EPROM is at 0000-5FFF unless the latch's MAP bit is set. MAP is the
 * CZPAL's change for ZRDOS (CP/M), which needs RAM from 0000: Z80.SYS sets
 * MAP and BANK together while it runs at 60xx, and 68K.SYS later jumps
 * through the warm boot vector at 0001. So MAP is taken to put RAM0 at its
 * own address over the EPROM, giving 64 KB of RAM with RAM1 at 8000-FFFF
 * (docs/ssdcc-emulation.md, open item 6; the CZPAL equations are lost). */
static bool rom_at(uint16_t a) { return a < ROMSZ && !(latch & MAP); }

/* The RAM byte behind a Z80 address that is not EPROM, or NULL. A chip sees
 * A14-A0 (32 KB) or A12-A0 (8 KB, so it repeats); 6000-7FFF is RAM0 at its
 * own address, the same bytes as E000-FFFF. */
static u8 *ram_at(uint16_t a)
{
    if (a < 0x8000 || !(latch & BANK)) return &ram0[a & (ram0_size - 1)];
    return ram1_size ? &ram1[a & (ram1_size - 1)] : NULL;
}

static uint8_t mem_read(void *u, uint16_t a)
{
    (void)u;
    if (rom_at(a)) return rom[a];
    u8 *p = ram_at(a);
    return p ? *p : 0xFF;
}

static void mem_write(void *u, uint16_t a, uint8_t v)
{
    (void)u;
    if (rom_at(a)) return;
    u8 *p = ram_at(a);
    if (p) *p = v;
}

static u64 zclock(void) { return z80_base + cpu.cyc; }

static uint8_t port_in(z80 *z, uint8_t p)
{
    port_log[p]++;
    u8 v = 0xFF;
    if (p >= 0x80) v = 0xFF;
    else if (p >= 0x60) v = scc_card_read(p); /* Z8530 (scc8530.c, second instance) */
    else if (p >= 0x40) v = wd_read(p & 3, zclock());
    else if (p >= 0x28) v = ncr_card_dma_read(); /* NCR5380 DMA data (DACK) */
    else if (p >= 0x20) v = ncr_card_read(p & 7); /* NCR5380 (ncr5380.c), on the shared bus */
    else switch (p >> 3) {
        /* Bit 3 high: diagnostic switch off (V2.2 at 05FF runs its chip and RAM test loop while it is low). */
        case 0: v = (cmdflag ? 1 : 0) | (to_z80_full ? 2 : 0) | (to_68k_full ? 0 : 4) | 0xF8; break;
        /* The V2.2 ROM changes the latch by reading it back (IN, SET or RES, OUT),
         * so bits 7-2 read as written; bits 1 and 0 are /DISK CHANGE and /READY. */
        case 1: v = (latch & 0xFC) | wd_drive_status(zclock()); break;
        case 2: break;                     /* ZCLRINT: interrupts from the 68000 are edges here */
        case 3: v = to_z80; to_z80_full = false; break;
        }
    if (g_log_io && p < 0x20 && p >> 3 != 0) emu_log("Z80 in %02x -> %02x (pc %04x)", p, v, z->pc);
    static u8 last_fdc[4] = {0xFF, 0xFF, 0xFF, 0xFF}; /* FDC reads are logged when they change */
    if (g_log_io && p >= 0x40 && p < 0x60 && v != last_fdc[p & 3])
        emu_log("Z80 in %02x -> %02x (pc %04x)", p, last_fdc[p & 3] = v, z->pc);
    return v;
}

/* The card's LED and the drives' LEDs follow the latch (leds.c). */
static void card_leds(u8 v)
{
    u64 t = zclock() * g_cpu_hz / Z80_HZ; /* in 68000 cycles */
    led_set(LED_CARD, v & 0x10, t);
    led_set(LED_F0, v & 0x04, t);
    led_set(LED_F1, v & 0x08, t);
}

static void port_out(z80 *z, uint8_t p, uint8_t v)
{
    port_log[p]++;
    if (g_log_io && (p < 0x20 || p >= 0x40)) emu_log("Z80 out %02x <- %02x (pc %04x)", p, v, z->pc);
    if (p >= 0x80) return;
    if (p >= 0x60) { scc_card_write(p, v); return; }
    if (p >= 0x40) { wd_write(p & 3, v, zclock()); return; }
    if (p >= 0x28) { ncr_card_dma_write(v); return; }
    if (p >= 0x20) { ncr_card_write(p & 7, v); return; }
    switch (p >> 3) {
    case 0: break;
    case 1:
        latch = v;
        wd_latch(v, zclock());
        card_leds(v);
        break;
    case 2: eirq = !(v & 1); break;
    case 3: to_68k = v; to_68k_full = true; zcmdflag = (p & 4) != 0; break;
    }
}

/* ".hex" (any case) at the end of path, else "". */
static const char *rom_path_ext(const char *path)
{
    size_t n = strlen(path);
    return n >= 4 && !strcasecmp(path + n - 4, ".hex") ? path + n - 4 : "";
}

/* Intel hex (Greyham's images: a .hex name or a first byte ':') or a binary
 * dump; the EPROM is 24 KB. */
static bool load_rom(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "%s: %s\n", path, strerror(errno)); return false; }
    memset(rom, 0xFF, sizeof rom);
    int c = fgetc(f);
    ungetc(c, f);
    size_t pl = strlen(rom_path_ext(path));
    bool ok = true;
    if (c == ':' || pl) {
        char line[600];
        int ln = 0;
        while (ok && fgets(line, sizeof line, f)) {
            unsigned n, a, t, b, sum;
            ln++;
            if (line[0] != ':' || sscanf(line + 1, "%2x%4x%2x", &n, &a, &t) != 3) {
                fprintf(stderr, "warning: %s:%d is not an Intel hex record; skipped\n", path, ln);
                continue;
            }
            sum = n + (a >> 8) + (a & 0xFF) + t;
            for (unsigned i = 0; i <= n && ok; i++) {
                if (sscanf(line + 9 + 2 * i, "%2x", &b) != 1) ok = false;
                sum += b;
                if (i < n && t == 0 && a + i < ROMSZ) rom[a + i] = (u8)b;
            }
            if (ok && (sum & 0xFF)) { fprintf(stderr, "%s: hex checksum error\n", path); ok = false; }
            if (t == 1) break;
        }
    } else {
        size_t n = fread(rom, 1, ROMSZ, f);
        if (n == 0) { fprintf(stderr, "%s: empty\n", path); ok = false; }
    }
    fclose(f);
    return ok;
}

static void z80_reset(void)
{
    z80_base += cpu.cyc;
    z80_init(&cpu);
    cpu.read_byte = mem_read;
    cpu.write_byte = mem_write;
    cpu.port_in = port_in;
    cpu.port_out = port_out;
    latch = 0;
    card_leds(0);
    to_z80_full = to_68k_full = cmdflag = zcmdflag = eirq = false;
    wd_reset();
    ncr_card_reset();
    scc_card_reset();
}

bool ssdcc_z80_fit(const char *rom_path, int ram_kb)
{
    if (!load_rom(rom_path)) return false;
    ram0_size = ram_kb >= 32 ? 0x8000 : 0x2000;
    ram1_size = ram_kb >= 64 ? 0x8000 : 0;
    fitted = true;
    z80_reset();
    fprintf(stderr, "ssdcc: Z80 firmware %s, %d KB RAM\n", rom_path, ram_kb);
    return true;
}

bool ssdcc_z80_fitted(void) { return fitted; }

/* Run the Z80 up to the 68000's present time. */
void ssdcc_z80_advance(void)
{
    if (!fitted) return;
    u64 target = (u64)((unsigned __int128)emu_now() * Z80_HZ / g_cpu_hz);
    while (z80_base + cpu.cyc < target) {
        /* One wait state on each opcode fetch (M1) from the EPROM: two for a
         * prefixed instruction. See the header for why not on every ROM read. */
        if (!cpu.halted && rom_at(cpu.pc)) {
            u8 op = rom[cpu.pc];
            cpu.cyc += 1 + (op == 0xCB || op == 0xDD || op == 0xED || op == 0xFD);
        }
        z80_step(&cpu);
    }
}

u8 ssdcc_z80_read(u32 a)
{
    ssdcc_z80_advance();
    if (!(a & 1)) return 0xFF;
    switch (a & 0x1F) {
    case 0x01: to_68k_full = false; return to_68k;
    case 0x03: eirq = false; return 0xFF; /* SCLRINT */
    case 0x09: return to_68k_full ? 0x80 : 0x00;
    case 0x0B: return to_z80_full ? 0x00 : 0x80;
    case 0x0D: return zcmdflag ? 0x80 : 0x00; /* ZCOMMAND (Z80.SYS sends with OUT (1C)) */
    default: return 0x00;
    }
}

void ssdcc_z80_write(u32 a, u8 v)
{
    ssdcc_z80_advance();
    if (!(a & 1)) return;
    switch (a & 0x1F) {
    case 0x01: case 0x11: /* ZDATA, SCOMMAND: A4 is the command flag */
        to_z80 = v;
        to_z80_full = true;
        cmdflag = (a & 0x10) != 0;
        break;
    case 0x03: /* SINTZ */
        if (!(v & 1)) z80_gen_int(&cpu, 0xFF);
        break;
    default: break;
    }
}

void ssdcc_z80_reset(void)
{
    if (fitted) z80_reset();
}

bool ssdcc_z80_eirq(void) { return eirq; }
void ssdcc_z80_clear_eirq(void) { eirq = false; }

void ssdcc_z80_report(void)
{
    if (!fitted) return;
    fprintf(stderr, "ssdcc: Z80 at %04x after %llu cycles\n", cpu.pc, (unsigned long long)(z80_base + cpu.cyc));
    wd_report();
    if (!g_log_io) return;
    for (int p = 0; p < 256; p++)
        if (port_log[p]) fprintf(stderr, "ssdcc: Z80 port %02x: %llu accesses\n", p, (unsigned long long)port_log[p]);
}
