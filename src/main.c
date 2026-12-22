/* Applix 1616 emulator: command line, scheduler, debug aids. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "emu.h"
#include "m68k.h"
#include "musashi_hooks.h"

bool g_log_io;
bool g_crt;
bool g_mgr_pal = true;
int g_crt_blur;
u32 g_cpu_hz = 7500000u;
u32 g_line_cycles = 480u;
static int g_cpu_type = M68K_CPU_TYPE_68000;
extern u32 g_scc_char_cycles;

static u64 base_cycles;
static bool in_cpu;
static volatile sig_atomic_t quit_flag;
static bool stop_requested;
static int reset_request; /* 1 = warm, 2 = cold, from the control socket */
static int exp_megs;

void emu_request_reset(bool cold) { reset_request = cold ? 2 : 1; }

#define TRACE_MAX 4096
static u32 trace_ring[TRACE_MAX];
static unsigned trace_pos;
static int trace_tail;
static bool trace_all;
static u32 break_pc = 0xFFFFFFFFu;
static u64 trace_from;
static u64 break_after;
static u32 disasm_lo, disasm_hi;
static u32 dump_addr, dump_len;
static const char *dump_ram;

/* Scripted typing: ASCII to XT (set 1) scan codes, with shift for capitals and symbols. */
static const char *kb_plain = "\0\0001234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
static const char *kb_shift = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
static char type_buf[4096];
static size_t type_len, type_pos;
static u64 type_at, type_next;
static bool ascii_to_xt(char ch, u8 *code, bool *shift)
{
    for (int i = 1; i < 58; i++) {
        if (kb_plain[i] == ch && ch) { *code = (u8)i; *shift = false; return true; }
        if (kb_shift[i] == ch && ch) { *code = (u8)i; *shift = true; return true; }
    }
    return false;
}

static void type_service(u64 now)
{
    if (type_pos >= type_len || now < type_at || now < type_next || via_key_queued() > 8) return;
    char ch = type_buf[type_pos++];
    u8 code;
    bool sh;
    if (!ascii_to_xt(ch, &code, &sh)) return;
    if (sh) via_key_push(0x2A);   /* left shift make */
    via_key_push(code);
    via_key_push(code | 0x80);
    if (sh) via_key_push(0xAA);   /* left shift break */
    type_next = now + CPU_HZ / 25;
}

/* Queue text to type (control socket). "\n" is Return. False if the buffer is full. */
bool emu_type(const char *s)
{
    if (type_pos >= type_len) type_pos = type_len = 0;
    size_t n = type_len;
    for (const char *p = s; *p; p++) {
        if (n >= sizeof type_buf) return false;
        if (p[0] == '\\' && p[1] == 'n') { type_buf[n++] = '\n'; p++; }
        else if (p[0] == '\\' && p[1] == '\\') { type_buf[n++] = '\\'; p++; }
        else type_buf[n++] = *p;
    }
    type_len = n;
    return true;
}

size_t emu_keys_queued(void) { return type_len - type_pos; }

u64 emu_now(void) { return base_cycles + (in_cpu ? (u64)m68k_cycles_run() : 0); }

void emu_log(const char *fmt, ...)
{
    va_list ap;
    fprintf(stderr, "[%10llu pc=%06x] ", (unsigned long long)emu_now(), m68k_get_reg(NULL, M68K_REG_PPC) & 0xFFFFFF);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void irq_update(void)
{
    int level = via_casirq() ? 4 : scc_irq() ? 3 : via_irq() ? 2 : 0;
    int ssdcc = ssdcc_irq();
    if (ssdcc > level) level = ssdcc;
    m68k_set_irq(level);
}

int cpu_int_ack(int level)
{
    ssdcc_int_ack(level);
    irq_update();
    return M68K_INT_ACK_AUTOVECTOR;
}

void cpu_reset_instr(void)
{
    /* The RESET instruction pulses the system reset line: the VIA resets. */
    if (g_log_io) emu_log("RESET instruction");
    via_reset();
    ncr_reset();
}

void cpu_instr_hook(unsigned int pc)
{
    pc &= 0xFFFFFF;
    bus_instruction_start();
    if (trace_tail) trace_ring[trace_pos++ % TRACE_MAX] = pc;
    if (trace_all && emu_now() >= trace_from) {
        char buf[128];
        m68k_disassemble(buf, pc, g_cpu_type);
        fprintf(stderr, "%10llu %06x  %-28s A7=%06x A6=%06x\n", (unsigned long long)emu_now(), pc, buf,
                m68k_get_reg(NULL, M68K_REG_A7) & 0xFFFFFF, m68k_get_reg(NULL, M68K_REG_A6) & 0xFFFFFF);
    }
    if (pc == break_pc && emu_now() >= break_after) {
        stop_requested = true;
        m68k_end_timeslice();
    }
}

static void warm_reset(void)
{
    /* Reset button: RAM and CRTC registers keep their contents (the OS uses that to tell level 0 resets apart). */
    bus_clear_halt();
    bus_reset();
    via_reset();
    scc_reset();
    ncr_reset();
    m68k_pulse_reset();
}

/* Power cycle: RAM and the CRTC are cleared too, so the OS does a level 0 start. */
static void cold_reset(void)
{
    bus_init(exp_megs);
    crtc_reset();
    ssdcc_cold_reset();
    warm_reset();
}

static void on_signal(int s) { (void)s; quit_flag = 1; }

static void print_regs(void)
{
    fprintf(stderr, "PC=%06x SR=%04x SP=%08x USP=%08x\n", m68k_get_reg(NULL, M68K_REG_PC) & 0xFFFFFF,
            m68k_get_reg(NULL, M68K_REG_SR), m68k_get_reg(NULL, M68K_REG_SP), m68k_get_reg(NULL, M68K_REG_USP));
    for (int i = 0; i < 8; i++)
        fprintf(stderr, "D%d=%08x  A%d=%08x\n", i, m68k_get_reg(NULL, M68K_REG_D0 + i), i,
                m68k_get_reg(NULL, M68K_REG_A0 + i));
}

static void print_trace_tail(void)
{
    if (!trace_tail) return;
    unsigned n = trace_pos < (unsigned)trace_tail ? trace_pos : (unsigned)trace_tail;
    fprintf(stderr, "--- last %u instructions ---\n", n);
    for (unsigned i = trace_pos - n; i != trace_pos; i++) {
        u32 pc = trace_ring[i % TRACE_MAX];
        char buf[128];
        m68k_disassemble(buf, pc, g_cpu_type);
        fprintf(stderr, "%06x  %s\n", pc, buf);
    }
}

static void usage(const char *a0)
{
    fprintf(stderr,
            "usage: %s [options]\n"
            "  --rom-h FILE --rom-l FILE   ROM halves to run instead of the built-in 1616/OS V4.7x\n"
            "  --cpu 68000|68010           processor (68000 = 7.5 MHz, 68010 = 15 MHz)\n"
            "  --no-enterproc-fix          run the ROM's scheduler code unpatched on a 68010\n"
            "                              (see docs/68010-scheduler-frame.md)\n"
            "  --mhz N                     override the clock\n"
            "  --ram-exp N                 expansion RAM in MB (0-4, default 4; 0 = no RAM on the memory\n"
            "                              board, and no board at all unless --scsi is given)\n"
            "  --smartwatch                fit a Dallas SmartWatch clock under the low ROM, set to the host's\n"
            "                              local time (disk a070: swget reads it, swset sets it)\n"
            "  --smartwatch-time \"Y-M-D H:M:S\"  the same, starting at the given time (1980 to 2079)\n"
            "  --fd0 IMG --fd1 IMG         floppy images for the SSDCC card (/f0, /f1; 1 KB blocks)\n"
            "  --hd0 IMG --hd1 IMG         SCSI disk images behind the SSDCC (/h0, /h1)\n"
            "  --ssdcc-irq LEVEL           link the SSDCC's EIRQ1 to this 68000 level (1, 5, 6 or 7; Minix\n"
            "                              needs 1 or 5); default not linked, as 1616/OS polls\n"
            "                              images are written in place; make them read only to protect them\n"
            "                              IMG \"empty\" fits the card with nothing in that unit\n"
            "  --scsi ID=IMG               whole-drive disk on the memory board's SCSI (ID 0-7, repeatable;\n"
            "                              scsidvr.mrd serves ID 0 as /s0-/s3, xscsidvr.mrd ID 1 as /x0-/x3);\n"
            "                              the SSDCC's /h0 and /h1 are partitions 0 and 1 of the ID 0 drive\n"
            "                              unless --hd0/--hd1 give images of their own\n"
            "  --control PATH              control socket for disk changes and resets (tools/emu1616ctl)\n"
            "  --dip HEX                   input port switch bits (default b0: run mode, console on video)\n"
            "  --serial-a SPEC --serial-b SPEC   null | stdio | pty | tcp:PORT | file:PATH\n"
            "                              | tty:DEVICE (a host serial port: follows the baud rate, bits,\n"
            "                              parity, DTR, RTS, DCD and CTS; tty:DEVICE,local for a cable\n"
            "                              without DCD and CTS)\n"
            "                              | mouse (Mouse Systems, MGR and SSEG) | mouse:ms (Microsoft);\n"
            "                              click the window to capture the mouse, Ctrl+Shift+F10 releases it\n"
            "  --baud N                    serial character rate (0 = very fast; a tty follows the SCC)\n"
            "  --cycles N | --seconds S    stop after N CPU cycles / S emulated seconds\n"
            "  --headless                  no window (default: SDL window, paced to real time)\n"
            "  --crt-blur off|sharp|soft   CRT look: scan lines and beam blur, in the window and screen\n"
            "                              dumps (default sharp in the window, off when headless;\n"
            "                              Ctrl+Shift+F12 cycles sharp, soft, off in the window)\n"
            "  --no-mgr-pal                board without the MGR PAL: CRTC MA13 does not select MGR's\n"
            "                              1-bit mode (needed for SSEG's EGA mode, which sets MA13)\n"
            "  --wav FILE                  write the sound output to a WAV file (mono, 48 kHz)\n"
            "  --no-audio                  no sound device in window mode\n"
            "  --realtime                  pace to 7.5 MHz even when headless\n"
            "  --dump-fb FILE.ppm          write the display at exit\n"
            "  --dump-fb-at S:FILE.ppm     write the display at S emulated seconds (repeatable)\n"
            "  --reset-at S                press the reset button (warm reset) at S emulated seconds (repeatable)\n"
            "  --keys TEXT --keys-at S     type TEXT (\\n = Return) after S emulated seconds\n"
            "  --log-io                    log peripheral accesses and bus errors\n"
            "  --trace-tail N              print the last N instructions at exit\n"
            "  --trace-from CYCLES         disassemble every instruction from then on (stderr)\n"
            "  --break ADDR                stop at an address (hex)\n"
            "  --disasm START:END          disassemble memory (hex) and exit\n"
            "  --watch ADDR                log CPU writes to the long at ADDR (hex)\n"
            "  --log-rom-writes            log the first write to each ROM address (writes there are lost)\n"
            "  --break-after CYCLES        only honour --break after this many cycles\n"
            "  --dump-mem ADDR             print 128 bytes of memory at exit (hex address)\n"
            "  --dump-ram FILE             write $000000-$47FFFF (all RAM; $FF where none) to FILE at exit\n",
            a0);
}

int main(int argc, char **argv)
{
    const char *roh = NULL, *rol = NULL; /* NULL: the built-in ROM */
    const char *sa = "null", *sb = "null", *dump = NULL;
    int expmb = 4; /* the memory board fully fitted */
    u64 limit = 0;
    bool realtime = false, headless = false, gui = false, mute = false;
    int crt_mode = -1; /* --crt-blur: 0 off, 1 sharp, 2 soft; -1 not given */
    int ep_fix = -1; /* -1 = default: on for the 68010 */
    const char *disk[4] = {NULL, NULL, NULL, NULL}; /* SSDCC units */
    const char *scsi[8] = {NULL}; /* memory board SCSI IDs */
    const char *ctlpath = NULL;
    const char *wavpath = NULL;
    unsigned long last_frame = 0;
    bool halted_exit = false;
    int shot_n = 0;
    u8 dip = 0xB0;
    struct { u64 at; const char *path; bool done; } shots[8];
    struct { u64 at; bool done; } resets[4];
    int nresets = 0;
    int nshots = 0;

    /* The clock is needed to convert times in the other options, so read it first. */
    double mhz = 0;
    for (int i = 1; i + 1 < argc; i++) {
        if (!strcmp(argv[i], "--cpu")) {
            if (!strcmp(argv[i + 1], "68010")) { g_cpu_type = M68K_CPU_TYPE_68010; if (mhz == 0) mhz = 15; }
            else if (strcmp(argv[i + 1], "68000")) { usage(argv[0]); return 2; }
        } else if (!strcmp(argv[i], "--mhz")) {
            mhz = atof(argv[i + 1]);
        }
    }
    if (mhz == 0) mhz = 7.5;
    if (mhz < 1 || mhz > 40) { fprintf(stderr, "--mhz out of range\n"); return 2; }
    g_cpu_hz = (u32)(mhz * 1e6);
    g_line_cycles = (u32)(g_cpu_hz / 15625u);

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *n = (i + 1 < argc) ? argv[i + 1] : NULL;
#define OPT(s) (!strcmp(a, s) && n && ++i)
        if (OPT("--cpu") || OPT("--mhz")) { /* handled above */ }
        else if (OPT("--rom-h")) roh = n;
        else if (OPT("--rom-l")) rol = n;
        else if (OPT("--ram-exp")) expmb = atoi(n);
        else if (!strcmp(a, "--smartwatch")) smartwatch_fit(NULL);
        else if (!strcmp(a, "--log-rom-writes")) g_log_rom_writes = true;
        else if (OPT("--smartwatch-time")) {
            if (!smartwatch_fit(n)) {
                fprintf(stderr, "--smartwatch-time takes \"YYYY-MM-DD HH:MM:SS\", 1980 to 2079\n");
                return 2;
            }
        }
        else if (OPT("--fd0")) disk[0] = n;
        else if (OPT("--fd1")) disk[1] = n;
        else if (OPT("--hd0")) disk[2] = n;
        else if (OPT("--hd1")) disk[3] = n;
        else if (OPT("--ssdcc-irq")) {
            int lv = atoi(n);
            if (lv < 1 || lv > 7 || (lv >= 2 && lv <= 4)) {
                fprintf(stderr, "--ssdcc-irq: level 1, 5, 6 or 7 (2 to 4 are the VIA, SCC and cassette)\n");
                return 2;
            }
            ssdcc_set_irq_level(lv);
        }
        else if (OPT("--scsi")) {
            char *eq;
            long id = strtol(n, &eq, 10);
            if (eq == n || *eq != '=' || id < 0 || id > 7) { fprintf(stderr, "--scsi: ID=IMG, ID 0-7\n"); return 2; }
            scsi[id] = eq + 1;
        }
        else if (OPT("--control")) ctlpath = n;
        else if (OPT("--dip")) dip = (u8)strtoul(n, NULL, 16);
        else if (OPT("--serial-a")) sa = n;
        else if (OPT("--serial-b")) sb = n;
        else if (OPT("--baud")) { long b = atol(n); g_scc_char_cycles = b > 0 ? (u32)(CPU_HZ * 10L / b) : 100; }
        else if (OPT("--cycles")) limit = strtoull(n, NULL, 0);
        else if (OPT("--seconds")) limit = (u64)(atof(n) * CPU_HZ);
        else if (!strcmp(a, "--realtime")) realtime = true;
        else if (!strcmp(a, "--headless")) headless = true;
        else if (!strcmp(a, "--no-mgr-pal")) g_mgr_pal = false;
        else if (OPT("--crt-blur")) {
            if (!strcmp(n, "off")) crt_mode = 0;
            else if (!strcmp(n, "sharp")) crt_mode = 1;
            else if (!strcmp(n, "soft")) crt_mode = 2;
            else { fprintf(stderr, "--crt-blur: off, sharp or soft\n"); return 2; }
        }
        else if (!strcmp(a, "--no-audio")) mute = true;
        else if (!strcmp(a, "--enterproc-fix")) ep_fix = 1;
        else if (!strcmp(a, "--no-enterproc-fix")) ep_fix = 0;
        else if (OPT("--wav")) wavpath = n;
        else if (OPT("--dump-fb")) dump = n;
        else if (OPT("--reset-at") && nresets < 4) {
            resets[nresets].at = (u64)(atof(n) * CPU_HZ);
            resets[nresets++].done = false;
        } else if (OPT("--dump-fb-at") && nshots < 8) {
            shots[nshots].at = (u64)(atof(n) * CPU_HZ);
            const char *c = strchr(n, ':');
            shots[nshots].path = c ? c + 1 : "shot.ppm";
            shots[nshots++].done = false;
        } else if (OPT("--keys")) {
            for (const char *p = n; *p && type_len < sizeof type_buf; p++) {
                if (p[0] == '\\' && p[1] == 'n') { type_buf[type_len++] = '\n'; p++; }
                else type_buf[type_len++] = *p;
            }
        }
        else if (OPT("--keys-at")) type_at = (u64)(atof(n) * CPU_HZ);
        else if (!strcmp(a, "--log-io")) g_log_io = true;
        else if (OPT("--trace-tail")) trace_tail = atoi(n);
        else if (OPT("--trace-from")) { trace_all = true; trace_from = strtoull(n, NULL, 0); }
        else if (OPT("--break")) break_pc = (u32)strtoul(n, NULL, 16);
        else if (OPT("--disasm")) {
            /* START:END in hex: disassemble ROM/RAM after reset and exit */
            u32 s = (u32)strtoul(n, NULL, 16), e = s + 0x100;
            const char *c = strchr(n, ':');
            if (c) e = (u32)strtoul(c + 1, NULL, 16);
            disasm_lo = s;
            disasm_hi = e;
        }
        else if (OPT("--watch")) { u32 w = (u32)strtoul(n, NULL, 16); bus_watch(w, w + 4); }
        else if (OPT("--break-after")) break_after = strtoull(n, NULL, 0);
        else if (OPT("--dump-mem")) { dump_addr = (u32)strtoul(n, NULL, 16); dump_len = 128; }
        else if (OPT("--dump-ram")) dump_ram = n;
        else { usage(argv[0]); return 2; }
    }
    if (expmb < 0 || expmb > 4) { fprintf(stderr, "--ram-exp must be 0 to 4\n"); return 2; }

    bus_init(expmb);
    exp_megs = expmb;
    bus_set_dip(dip);
    if (!roh != !rol) { fprintf(stderr, "give both --rom-h and --rom-l\n"); return 2; }
    if (!roh) {
        /* The built-in 1616/OS V4.7x (builtin-rom/README.md), which builds its own
         * 68010 scheduler frame, so the V4.5a enterproc patch is not tried. */
        extern const unsigned char builtin_rom_h[], builtin_rom_l[];
        extern const unsigned int builtin_rom_h_len, builtin_rom_l_len;
        if (builtin_rom_h_len != 0x10000 || builtin_rom_l_len != 0x10000) {
            fprintf(stderr, "built-in ROM: halves are %u and %u bytes, not 65536\n", builtin_rom_h_len,
                    builtin_rom_l_len);
            return 1;
        }
        bus_load_rom_data(builtin_rom_h, builtin_rom_l);
        if (ep_fix < 0) ep_fix = 0;
    } else if (!bus_load_rom(roh, rol)) {
        fprintf(stderr, "cannot load ROMs %s %s\n", roh, rol);
        return 1;
    }
    if (ep_fix < 0) ep_fix = (g_cpu_type == M68K_CPU_TYPE_68010);
    if (ep_fix) {
        if (bus_patch_enterproc() == 0) fprintf(stderr, "enterproc: patched for 68010 frames\n");
        else fprintf(stderr, "enterproc: ROM code not recognised, not patched\n");
    }
    for (int u = 0; u < 4; u++)
        if (disk[u] && !ssdcc_attach(u, disk[u])) return 1;
    ncr_init();
    /* The 5380 is on the memory board, which is fitted when it has RAM or a
     * drive on its SCSI port: the SCSI part decodes on its own (a086
     * howitworks.doc 2.6), so a board with no RAM mapped still has it. */
    bool any_scsi = false;
    for (int id = 0; id < 8; id++) any_scsi |= scsi[id] != NULL;
    ncr_set_present(expmb > 0 || any_scsi);
    for (int id = 0; id < 8; id++) {
        if (!scsi[id]) continue;
        if (!ncr_attach(id, scsi[id])) return 1;
    }
    /* The SSDCC's SCSI port shares the cable: /h0 and /h1 without images of their
     * own are partitions 0 and 1 of the drive on ID 0, and the card is fitted. */
    if (scsi[0] && (!disk[2] || !disk[3])) ssdcc_use_drive(!disk[2], !disk[3]);
    if (ctlpath && !control_open(ctlpath)) return 1;
    serial_backend *ba = serial_open(sa), *bb = serial_open(sb);
    if (!ba || !bb) return 1;
    scc_attach(1, ba);
    scc_attach(0, bb);
    fprintf(stderr, "serial A: %s, serial B: %s\n", serial_describe(ba), serial_describe(bb));

    /* The CRT look defaults to sharp in a window; screen dumps from headless
     * runs stay the exact frame unless --crt-blur asks for it. */
    if (crt_mode < 0) crt_mode = headless ? 0 : 1;
    g_crt = crt_mode != 0;
    g_crt_blur = crt_mode == 1 ? 1 : 0;
    if (!headless) { gui = gui_init(); if (gui) realtime = true; }
    if (!audio_init(gui && !mute, wavpath)) return 1;
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    m68k_init();
    m68k_set_cpu_type(g_cpu_type);
    bus_reset();
    crtc_reset();
    via_reset();
    scc_reset();
    m68k_pulse_reset(); /* reads SP and PC through the ROM overlay */
    if (disasm_hi) {
        bus_peek8(0); /* ROM overlay is still on: show the normal map */
        m68k_write_memory_8(0x7FFFFF, 0); /* ends the overlay (harmless I/O mirror write) */
        for (u32 pc = disasm_lo; pc < disasm_hi;) {
            char buf[128];
            unsigned len = m68k_disassemble(buf, pc, g_cpu_type);
            printf("%06x  %s\n", pc, buf);
            pc += len ? len : 2;
        }
        return 0;
    }
    fprintf(stderr, "reset: PC=%06x SP=%08x\n", m68k_get_reg(NULL, M68K_REG_PC) & 0xFFFFFF,
            m68k_get_reg(NULL, M68K_REG_SP));

    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    u64 line_acc = 0;
    while (!quit_flag && !stop_requested && (!limit || base_cycles < limit)) {
        int used;
        if (bus_halted()) {
            /* The CPU is halted until reset. Without a window nothing can reset it, so stop. */
            if (!gui) { halted_exit = true; break; }
            used = LINE_CYCLES / 4;
        } else {
            in_cpu = true;
            used = m68k_execute(LINE_CYCLES / 4);
            in_cpu = false;
            if (used <= 0) used = LINE_CYCLES / 4;
        }
        base_cycles += (u64)used;
        line_acc += (u64)used;
        for (u32 lc = crtc_line_cycles(); line_acc >= lc; lc = crtc_line_cycles()) {
            line_acc -= lc;
            crtc_advance_line();
        }
        via_advance(base_cycles);
        scc_advance(base_cycles);
        audio_advance(base_cycles);
        type_service(base_cycles);
        irq_update();
        for (int i = 0; i < nshots; i++)
            if (!shots[i].done && base_cycles >= shots[i].at) {
                shots[i].done = true;
                if (!video_write_ppm(shots[i].path)) fprintf(stderr, "cannot render display to %s\n", shots[i].path);
            }
        if (crtc_frames() != last_frame) {
            last_frame = crtc_frames();
            control_poll();
            for (int i = 0; i < nresets; i++)
                if (!resets[i].done && base_cycles >= resets[i].at) {
                    resets[i].done = true;
                    reset_request = 1;
                }
            if (reset_request) {
                if (reset_request == 2) cold_reset();
                else warm_reset();
                reset_request = 0;
            }
            if (gui) {
                int rst;
                bool shot;
                if (!gui_frame(&rst, &shot)) quit_flag = 1;
                if (rst == 2) cold_reset();
                else if (rst) warm_reset();
                if (shot) {
                    char name[64];
                    snprintf(name, sizeof name, "shot%03d.ppm", shot_n++);
                    if (video_write_ppm(name)) fprintf(stderr, "wrote %s\n", name);
                }
            }
            if (realtime) {
                struct timespec now;
                clock_gettime(CLOCK_MONOTONIC, &now);
                double real = (now.tv_sec - t0.tv_sec) + (now.tv_nsec - t0.tv_nsec) * 1e-9;
                double want = (double)base_cycles / CPU_HZ;
                if (want > real) {
                    struct timespec d = { 0, (long)((want - real) * 1e9) };
                    nanosleep(&d, NULL);
                }
            }
        }
    }

    fprintf(stderr, "stopped after %llu cycles (%.3f s emulated), %lu frames\n", (unsigned long long)base_cycles,
            (double)base_cycles / CPU_HZ, crtc_frames());
    if (halted_exit) fprintf(stderr, "CPU halted by a double bus fault\n");
    print_regs();
    print_trace_tail();
    if (dump_len)
        for (u32 a = dump_addr; a < dump_addr + dump_len; a += 16) {
            fprintf(stderr, "%06x:", a);
            for (u32 i = 0; i < 16; i++) fprintf(stderr, " %02x", bus_peek8(a + i));
            fputc('\n', stderr);
        }
    if (dump_ram) {
        FILE *f = fopen(dump_ram, "wb");
        if (!f) fprintf(stderr, "cannot write %s\n", dump_ram);
        else {
            for (u32 a = 0; a < 0x480000; a++) fputc(bus_peek8(a), f);
            fclose(f);
        }
    }
    if (dump && !video_write_ppm(dump)) fprintf(stderr, "cannot render display to %s\n", dump);
    ssdcc_report();
    ncr_report();
    bus_report_rom_writes();
    control_close();
    audio_shutdown();
    if (gui) gui_shutdown();
    serial_close(scc_backend(1)); /* what is plugged in now (the control socket can swap them) */
    serial_close(scc_backend(0));
    return halted_exit ? 3 : 0;
}
