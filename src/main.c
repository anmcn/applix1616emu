/* Applix 1616 emulator: command line, scheduler, debug aids. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "config.h"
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
emu_config g_cfg;

static u64 base_cycles;
static bool in_cpu;
static volatile sig_atomic_t quit_flag;
static bool stop_requested;
static int reset_request; /* 1 = warm, 2 = cold, from the control socket */
static int exp_megs;
static const char *prog; /* argv[0], to restart with new settings */
static bool gui;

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
    bool ctl = false;
    if (!ascii_to_xt(ch, &code, &sh)) {
        /* A control character with no key of its own (^A to ^Z): Ctrl and the letter */
        if (ch < 1 || ch > 26 || !ascii_to_xt((char)(ch + 'a' - 1), &code, &sh)) return;
        ctl = true;
    }
    if (ctl) via_key_push(0x1D);  /* left ctrl make */
    if (sh) via_key_push(0x2A);   /* left shift make */
    via_key_push(code);
    via_key_push(code | 0x80);
    if (sh) via_key_push(0xAA);   /* left shift break */
    if (ctl) via_key_push(0x9D);  /* left ctrl break */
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

/* Give back what the host lent: the window, sound, control socket and
 * serial ports (a host tty gets its settings back). */
static void host_shutdown(void)
{
    control_close();
    audio_shutdown();
    if (gui) gui_shutdown();
    serial_close(scc_backend(1)); /* what is plugged in now (the control socket can swap them) */
    serial_close(scc_backend(0));
    serial_close(scc_card_backend(1));
    serial_close(scc_card_backend(0));
}

/* Power cycle. With power-on settings changed (live_set), the machine is
 * rebuilt as if from the command line: the emulator runs itself again with
 * the new settings as options. Test and debug options are not carried. */
static void power_cycle(void)
{
    char msg[300];
    if (!live_pending()) { cold_reset(); return; }
    if (!config_check(&g_next, msg, sizeof msg)) {
        fprintf(stderr, "power cycle: new settings not used: %s\n", msg);
        cold_reset();
        return;
    }
    char **av = config_argv(&g_next, prog);
    if (!av) { cold_reset(); return; }
    fprintf(stderr, "power cycle: restarting with the new settings\n");
    host_shutdown();
    fflush(NULL);
    execvp(av[0], av);
    fprintf(stderr, "power cycle: cannot run %s again\n", av[0]);
    exit(1);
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
    fprintf(stderr, "emu1616 %s, Applix 1616 emulator\n"
                    "usage: %s [options]\nSettings (also config file keys, without the --):\n", emu_version, a0);
    config_usage(stderr);
    fprintf(stderr,
            "Test and debug options (command line only):\n"
            "  --cycles N | --seconds S    stop after N CPU cycles / S emulated seconds\n"
            "  --dump-fb FILE              write the display at exit (PNG if FILE ends in .png, else PPM)\n"
            "  --dump-fb-at S:FILE         write the display at S emulated seconds (repeatable)\n"
            "  --reset-at S                press the reset button (warm reset) at S emulated seconds (repeatable)\n"
            "  --keys TEXT --keys-at S     type TEXT (\\n = Return, bytes 1-26 Ctrl+A-Z) after S emulated seconds\n"
            "  --log-io                    log peripheral accesses and bus errors\n"
            "  --trace-tail N              print the last N instructions at exit\n"
            "  --trace-from CYCLES         disassemble every instruction from then on (stderr)\n"
            "  --break ADDR                stop at an address (hex)\n"
            "  --disasm START:END          disassemble memory (hex) and exit\n"
            "  --watch ADDR                log CPU writes to the long at ADDR (hex)\n"
            "  --log-rom-writes            log the first write to each ROM address (writes there are lost)\n"
            "  --break-after CYCLES        only honour --break after this many cycles\n"
            "  --dump-mem ADDR             print 128 bytes of memory at exit (hex address)\n"
            "  --dump-ram FILE             write $000000-$47FFFF (all RAM; $FF where none) to FILE at exit\n");
}

int main(int argc, char **argv)
{
    emu_config *cfg = &g_cfg;
    prog = argv[0];
    const char *dump = NULL, *save_to = NULL;
    u64 limit = 0;
    double limit_s = -1, keys_at_s = -1;
    unsigned long last_frame = 0;
    bool halted_exit = false;
    int shot_n = 0;
    struct { double at_s; u64 at; const char *path; bool done; } shots[8];
    struct { double at_s; u64 at; bool done; } resets[4];
    int nresets = 0;
    int nshots = 0;
    char err[600], pbuf[4096];

    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--version")) {
            printf("emu1616 %s\n", emu_version);
            return 0;
        }

    /* Settings: defaults, then the config file, then the options, wherever
     * --config is on the line. */
    config_defaults(cfg);
    for (int i = 1; i + 1 < argc; i++)
        if (!strcmp(argv[i], "--config")) {
            if (!config_load(cfg, config_path(argv[i + 1], pbuf, sizeof pbuf), err, sizeof err)) {
                fprintf(stderr, "--config: %s\n", err);
                return 2;
            }
            break;
        }
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *n = (i + 1 < argc) ? argv[i + 1] : NULL;
        int used = config_cli(cfg, argc, argv, i, err, sizeof err);
        if (used < 0) { fprintf(stderr, "%s\n", err); return 2; }
        if (used > 0) { i += used - 1; continue; }
#define OPT(s) (!strcmp(a, s) && n && ++i)
        if (OPT("--config")) { /* read above */ }
        else if (OPT("--save-config")) save_to = n;
        else if (OPT("--scsi")) {
            char *eq, key[8];
            long id = strtol(n, &eq, 10);
            if (eq == n || *eq != '=' || id < 0 || id > 7) { fprintf(stderr, "--scsi: ID=IMG, ID 0-7\n"); return 2; }
            snprintf(key, sizeof key, "scsi%ld", id);
            if (!config_parse(cfg, config_find(key), eq + 1, NULL, err, sizeof err)) {
                fprintf(stderr, "--scsi: %s\n", err);
                return 2;
            }
        }
        else if (!strcmp(a, "--log-rom-writes")) g_log_rom_writes = true;
        else if (OPT("--cycles")) limit = strtoull(n, NULL, 0);
        else if (OPT("--seconds")) limit_s = atof(n);
        else if (OPT("--dump-fb")) dump = n;
        else if (OPT("--reset-at") && nresets < 4) {
            resets[nresets].at_s = atof(n);
            resets[nresets++].done = false;
        } else if (OPT("--dump-fb-at") && nshots < 8) {
            shots[nshots].at_s = atof(n);
            const char *c = strchr(n, ':');
            shots[nshots].path = c ? c + 1 : "shot.ppm";
            shots[nshots++].done = false;
        } else if (OPT("--keys")) {
            for (const char *p = n; *p && type_len < sizeof type_buf; p++) {
                if (p[0] == '\\' && p[1] == 'n') { type_buf[type_len++] = '\n'; p++; }
                else type_buf[type_len++] = *p;
            }
        }
        else if (OPT("--keys-at")) keys_at_s = atof(n);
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
        else if (!strcmp(a, "--hd0") || !strcmp(a, "--hd1")) {
            fprintf(stderr, "%s is gone: give the volumes as --scsi 0=parts:H0.IMG,H1.IMG\n", a);
            return 2;
        }
        else { usage(argv[0]); return 2; }
    }
    if (!config_check(cfg, err, sizeof err)) { fprintf(stderr, "%s\n", err); return 2; }
    if (save_to) {
        const char *p = config_path(save_to, pbuf, sizeof pbuf);
        if (!config_save(cfg, p, err, sizeof err)) { fprintf(stderr, "--save-config: %s\n", err); return 1; }
        fprintf(stderr, "settings written to %s\n", p);
        return 0;
    }

    /* The clock comes first: the times in the other options are in emulated seconds. */
    if (cfg->cpu == 1) g_cpu_type = M68K_CPU_TYPE_68010;
    double mhz = cfg->mhz > 0 ? cfg->mhz : cfg->cpu == 1 ? 15 : 7.5;
    g_cpu_hz = (u32)(mhz * 1e6);
    g_line_cycles = (u32)(g_cpu_hz / 15625u);
    if (limit_s >= 0) limit = (u64)(limit_s * CPU_HZ);
    if (keys_at_s >= 0) type_at = (u64)(keys_at_s * CPU_HZ);
    for (int i = 0; i < nresets; i++) resets[i].at = (u64)(resets[i].at_s * CPU_HZ);
    for (int i = 0; i < nshots; i++) shots[i].at = (u64)(shots[i].at_s * CPU_HZ);
    if (cfg->baud >= 0) g_scc_char_cycles = cfg->baud > 0 ? (u32)(CPU_HZ * 10L / cfg->baud) : 100;
    g_mgr_pal = cfg->mgr_pal;
    if (cfg->ssdcc_irq) ssdcc_set_irq_level(cfg->ssdcc_irq);
    if (cfg->bridge) bridge_enable();
    if (cfg->ssdcc_rom) {
        if (!ssdcc_z80_fit(cfg->ssdcc_rom, cfg->ssdcc_ram == 2 ? 64 : cfg->ssdcc_ram == 1 ? 32 : 8)) return 1;
    }
    if (cfg->smartwatch_time) smartwatch_fit(cfg->smartwatch_time);
    else if (cfg->smartwatch) smartwatch_fit(NULL);

    int expmb = cfg->ram_exp;
    bus_init(expmb);
    exp_megs = expmb;
    bus_set_dip((u8)cfg->dip);
    int ep_fix = cfg->enterproc_fix;
    if (cfg->rom) {
        if (!bus_load_rom_archive(cfg->rom)) {
            fprintf(stderr, "cannot load ROM %s\n", cfg->rom);
            return 1;
        }
    } else if (!cfg->rom_h) {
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
    } else if (!bus_load_rom(cfg->rom_h, cfg->rom_l)) {
        fprintf(stderr, "cannot load ROMs %s %s\n", cfg->rom_h, cfg->rom_l);
        return 1;
    }
    if (ep_fix < 0) ep_fix = (g_cpu_type == M68K_CPU_TYPE_68010);
    if (ep_fix) {
        if (bus_patch_enterproc() == 0) fprintf(stderr, "enterproc: patched for 68010 frames\n");
        else fprintf(stderr, "enterproc: ROM code not recognised, not patched\n");
    }
    for (int u = 0; u < 2; u++)
        if (cfg->disk[u] && !ssdcc_attach(u, cfg->disk[u])) return 1;
    ncr_init();
    /* The 5380 is on the memory board, which is fitted when it has RAM or a
     * drive on its SCSI port: the SCSI part decodes on its own (a086
     * howitworks.doc 2.6), so a board with no RAM mapped still has it. */
    bool any_scsi = false;
    for (int id = 0; id < 8; id++) any_scsi |= cfg->scsi[id] != NULL;
    ncr_set_present(cfg->memory_board < 0 ? expmb > 0 || any_scsi : cfg->memory_board);
    for (int id = 0; id < 8; id++) {
        if (!cfg->scsi[id]) continue;
        if (!ncr_attach(id, cfg->scsi[id])) return 1;
    }
    /* The SSDCC's SCSI port shares the cable: /h0 and /h1 are partitions 0 and 1
     * of the drive on ID 0, and the card is fitted. It is also fitted when the
     * drives have no other host. */
    if (!cfg->ssdcc_rom && (cfg->scsi[0] || (any_scsi && !ncr_present()))) ssdcc_use_drive(cfg->scsi[0] != NULL);
    if (cfg->control && !control_open(cfg->control)) return 1;
    serial_backend *ba = serial_open(cfg->serial[0]), *bb = serial_open(cfg->serial[1]);
    if (!ba || !bb) return 1;
    scc_attach(1, ba);
    scc_attach(0, bb);
    fprintf(stderr, "serial A: %s, serial B: %s\n", serial_describe(ba), serial_describe(bb));
    if (cfg->ssdcc_rom) { /* the disk card's two ports, at the Z80 level only */
        serial_backend *ca = serial_open(cfg->card_serial[0]), *cb = serial_open(cfg->card_serial[1]);
        if (!ca || !cb) return 1;
        scc_card_attach(1, ca);
        scc_card_attach(0, cb);
        fprintf(stderr, "card serial A: %s, card serial B: %s\n", serial_describe(ca), serial_describe(cb));
    }

    /* The CRT look defaults to sharp in a window; screen dumps from headless
     * runs stay the exact frame unless --crt-blur asks for it. */
    bool realtime = cfg->realtime;
    if (cfg->crt_blur < 0) cfg->crt_blur = cfg->headless ? 0 : 1;
    g_crt = cfg->crt_blur != 0;
    g_crt_blur = cfg->crt_blur == 1 ? 1 : 0;
    if (!cfg->headless) { gui = gui_init(); if (gui) realtime = true; }
    if (!g_crt) cfg->crt_blur = 0; /* the window could not make the CRT textures */
    if (!audio_init(gui && cfg->audio, cfg->wav)) return 1;
    live_init();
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
        ssdcc_z80_advance();
        if (ssdcc_z80_fitted()) scc_card_advance(base_cycles);
        audio_advance(base_cycles);
        type_service(base_cycles);
        irq_update();
        for (int i = 0; i < nshots; i++)
            if (!shots[i].done && base_cycles >= shots[i].at) {
                shots[i].done = true;
                if (!video_write_image(shots[i].path)) fprintf(stderr, "cannot render display to %s\n", shots[i].path);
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
                if (reset_request == 2) power_cycle();
                else warm_reset();
                reset_request = 0;
            }
            if (gui) {
                int rst;
                bool shot;
                if (!gui_frame(&rst, &shot)) quit_flag = 1;
                if (rst == 2) power_cycle();
                else if (rst) warm_reset();
                if (shot) {
                    char name[64];
                    snprintf(name, sizeof name, "shot%03d.png", shot_n++);
                    if (video_write_image(name)) fprintf(stderr, "wrote %s\n", name);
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
    if (dump && !video_write_image(dump)) fprintf(stderr, "cannot render display to %s\n", dump);
    ssdcc_report();
    ncr_report();
    bus_report_rom_writes();
    host_shutdown();
    return halted_exit ? 3 : 0;
}
