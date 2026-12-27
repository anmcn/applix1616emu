/* Settings table, parsing and config files (config.h). Host specifics (the
 * config directory, absolute paths) are in config_dir() and abs_path(). */
#define _GNU_SOURCE
#include "config.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define F(m) offsetof(emu_config, m)
#define SCSI(i) {"scsi" #i, CFG_PATH, CFG_MEDIA, CFG_NOCLI, F(scsi[i]), NULL, 0, 0, NULL, \
                 "drive on SCSI ID " #i ": a whole-drive image, or parts:VOL,VOL,..."}

static const cfg_setting tab[] = {
    {"rom", CFG_PATH, CFG_MACHINE, 0, F(rom), NULL, 0, 0, "--rom FILE",
     "a ROM to run instead of the built-in 1616/OS V4.7x: a .zip holding both\n"
     "halves (names differing only in H and L), or a 128 KB image with the\n"
     "halves interleaved (also .gz)"},
    {"rom-h", CFG_PATH, CFG_MACHINE, 0, F(rom_h), NULL, 0, 0, "--rom-h FILE --rom-l FILE",
     "ROM halves to run instead (each may be .gz)"},
    {"rom-l", CFG_PATH, CFG_MACHINE, 0, F(rom_l), NULL, 0, 0, NULL, "low ROM half (U26L), with rom-h"},
    {"cpu", CFG_ENUM, CFG_MACHINE, 0, F(cpu), "68000|68010", 0, 0, "--cpu 68000|68010",
     "processor (68000 = 7.5 MHz, 68010 = 15 MHz)"},
    {"enterproc-fix", CFG_BOOL, CFG_MACHINE, CFG_AUTO, F(enterproc_fix), NULL, 0, 0, "--no-enterproc-fix",
     "run the ROM's scheduler code unpatched on a 68010\n(see docs/68010-scheduler-frame.md)"},
    {"mhz", CFG_REAL, CFG_MACHINE, CFG_AUTO, F(mhz), NULL, 1, 40, "--mhz N", "override the clock"},
    {"ram-exp", CFG_INT, CFG_MACHINE, 0, F(ram_exp), NULL, 0, 4, "--ram-exp N",
     "expansion RAM in MB (0-4, default 4; 0 = no RAM on the memory\n"
     "board)"},
    {"memory-board", CFG_BOOL, CFG_MACHINE, CFG_AUTO, F(memory_board), NULL, 0, 0, "--no-memory-board",
     "no memory board (needs --ram-exp 0): the SCSI drives are reached\n"
     "through the SSDCC only; by default the board is fitted when it\n"
     "has RAM or there is a SCSI drive"},
    {"smartwatch", CFG_BOOL, CFG_MACHINE, 0, F(smartwatch), NULL, 0, 0, "--no-smartwatch",
     "no Dallas SmartWatch clock under the low ROM; by default one is\n"
     "fitted, set to the host's local time (V4.7x reads it at reset;\n"
     "disk a070: swget reads it, swset sets it)"},
    {"smartwatch-time", CFG_STR, CFG_MACHINE, 0, F(smartwatch_time), NULL, 0, 0,
     "--smartwatch-time \"Y-M-D H:M:S\"", "start the SmartWatch at this time, not the host's (1980 to\n2079)"},
    {"fd0", CFG_PATH, CFG_MEDIA, CFG_LIVE, F(disk[0]), "empty", 0, 0, "--fd0 IMG --fd1 IMG",
     "floppy images for the SSDCC card (/f0, /f1; 1 KB blocks); a name\n"
     "ending .ds80 is a ZRDOS CP/M disk, for the Z80 level (--ssdcc-rom);\n"
     "a .gz or .zip image is unpacked into memory and changes are lost at exit"},
    {"fd1", CFG_PATH, CFG_MEDIA, CFG_LIVE, F(disk[1]), "empty", 0, 0, NULL, "SSDCC floppy unit 1 (/f1)"},
    {"ssdcc-irq", CFG_INT, CFG_MACHINE, 0, F(ssdcc_irq), NULL, 0, 7, "--ssdcc-irq LEVEL",
     "link the SSDCC's EIRQ1 to this 68000 level (1, 5, 6 or 7; Minix\n"
     "needs 1 or 5); default not linked (0), as 1616/OS polls"},
    {"ssdcc-rom", CFG_PATH, CFG_MACHINE, 0, F(ssdcc_rom), NULL, 0, 0, "--ssdcc-rom FILE",
     "run the SSDCC's own Z80 firmware (a ROM dump or Intel hex file)\n"
     "instead of the built-in command-level card; experimental\n"
     "(docs/ssdcc-emulation.md)"},
    {"ssdcc-ram", CFG_ENUM, CFG_MACHINE, 0, F(ssdcc_ram), "8|32|64", 0, 0, "--ssdcc-ram 8|32|64",
     "the card's RAM in KB, at the Z80 level: 64 (default: 62256s in U1\n"
     "and U2), 32 (U1 only) or 8 (the kit's 6264)"},
    SCSI(0), SCSI(1), SCSI(2), SCSI(3), SCSI(4), SCSI(5), SCSI(6), SCSI(7),
    {"control", CFG_PATH, CFG_HOST, 0, F(control), NULL, 0, 0, "--control PATH",
     "control socket for disk changes and resets (tools/emu1616ctl)"},
    {"dip", CFG_HEX, CFG_MACHINE, 0, F(dip), NULL, 0, 255, "--dip HEX",
     "input port switch bits (default b0: run mode, console on video)"},
    {"serial-a", CFG_DEVICE, CFG_PORTS, CFG_LIVE, F(serial[0]), NULL, 0, 0, "--serial-a SPEC --serial-b SPEC",
     "null | stdio | pty | tcp:PORT | file:PATH\n"
     "| tty:DEVICE (a host serial port: follows the baud rate, bits,\n"
     "parity, DTR, RTS, DCD and CTS; tty:DEVICE,local for a cable\n"
     "without DCD and CTS)\n"
     "| mouse (Mouse Systems, MGR and SSEG) | mouse:ms (Microsoft);\n"
     "click the window to capture the mouse, Ctrl+Shift+F10 releases it\n"
     "| unplugged (no cable)"},
    {"serial-b", CFG_DEVICE, CFG_PORTS, CFG_LIVE, F(serial[1]), NULL, 0, 0, NULL, "device on serial port B"},
    {"ssdcc-serial-a", CFG_DEVICE, CFG_PORTS, 0, F(card_serial[0]), NULL, 0, 0, "--ssdcc-serial-a SPEC --ssdcc-serial-b SPEC",
     "devices on the disk card's two serial ports (Z80 level, --ssdcc-rom);\nsame specs as --serial-a"},
    {"ssdcc-serial-b", CFG_DEVICE, CFG_PORTS, 0, F(card_serial[1]), NULL, 0, 0, NULL, "device on the disk card's serial port B"},
    {"baud", CFG_INT, CFG_PORTS, CFG_AUTO, F(baud), NULL, 0, 1000000, "--baud N",
     "serial character rate (0 = very fast; a tty follows the SCC)"},
    {"headless", CFG_BOOL, CFG_HOST, 0, F(headless), NULL, 0, 0, "--headless",
     "no window (default: SDL window, paced to real time)"},
    {"crt-blur", CFG_ENUM, CFG_DISPLAY, CFG_LIVE | CFG_AUTO, F(crt_blur), "off|sharp|soft", 0, 0,
     "--crt-blur off|sharp|soft",
     "CRT look: scan lines and beam blur, in the window and screen\n"
     "dumps (default sharp in the window, off when headless;\n"
     "Ctrl+Shift+F12 cycles sharp, soft, off in the window)"},
    {"bridge", CFG_BOOL, CFG_MACHINE, 0, F(bridge), NULL, 0, 0, "--bridge",
     "host bridge device at $FFD000 for the guest's bridge agent: the control\n"
     "socket's \"file\" and \"run\" commands then copy files in and out of a running\n"
     "1616/OS and run commands there (docs/bridge.md; emulator only)"},
    {"leds", CFG_BOOL, CFG_DISPLAY, 0, F(leds), NULL, 0, 0, "--leds",
     "a band of LEDs above the picture: power, the 1616's LED1, with the\n"
     "SSDCC its LED and the two drives', and a SCSI drive's activity light\n"
     "(red squares), and a gear button that opens the settings panel; the\n"
     "control socket's \"leds\" works without a window"},
    {"mgr-pal", CFG_BOOL, CFG_MACHINE, 0, F(mgr_pal), NULL, 0, 0, "--no-mgr-pal",
     "board without the MGR PAL: CRTC MA13 does not select MGR's\n"
     "1-bit mode (needed for SSEG's EGA mode, which sets MA13)"},
    {"wav", CFG_PATH, CFG_HOST, 0, F(wav), NULL, 0, 0, "--wav FILE",
     "write the sound output to a WAV file (mono, 48 kHz)"},
    {"audio", CFG_BOOL, CFG_HOST, 0, F(audio), NULL, 0, 0, "--no-audio", "no sound device in window mode"},
    {"realtime", CFG_BOOL, CFG_HOST, 0, F(realtime), NULL, 0, 0, "--realtime",
     "pace to 7.5 MHz even when headless"},
    {"panel", CFG_BOOL, CFG_HOST, 0, F(panel), NULL, 0, 0, "--no-panel",
     "no settings panel in the window (Ctrl+Shift+F9 opens it); the hot\n"
     "keys, the control socket and config files still work"},
};
#define NTAB (sizeof tab / sizeof tab[0])

static const char *const group_names[CFG_NGROUPS] = {"machine", "media", "ports", "display", "host"};

const cfg_setting *config_settings(size_t *n) { *n = NTAB; return tab; }
const char *config_group_name(int g) { return g >= 0 && g < CFG_NGROUPS ? group_names[g] : "?"; }

const cfg_setting *config_find(const char *key)
{
    for (size_t i = 0; i < NTAB; i++)
        if (!strcmp(tab[i].key, key)) return &tab[i];
    return NULL;
}

static bool is_str(const cfg_setting *s) { return s->type == CFG_STR || s->type == CFG_PATH || s->type == CFG_DEVICE; }
static char **str_at(const emu_config *c, const cfg_setting *s) { return (char **)((char *)c + s->off); }
static int *int_at(const emu_config *c, const cfg_setting *s) { return (int *)((char *)c + s->off); }
static double *real_at(const emu_config *c, const cfg_setting *s) { return (double *)((char *)c + s->off); }

static char *sdup(const char *s) { return s ? strdup(s) : NULL; }

void config_defaults(emu_config *c)
{
    *c = (emu_config){
        .mhz = -1, .ram_exp = 4, .enterproc_fix = -1, .memory_board = -1, .dip = 0xB0, .mgr_pal = 1, .ssdcc_ram = 2,
        .baud = -1, .crt_blur = -1, .audio = 1, .panel = 1, .smartwatch = 1,
    };
    c->serial[0] = sdup("null");
    c->serial[1] = sdup("null");
    c->card_serial[0] = sdup("null");
    c->card_serial[1] = sdup("null");
}

void config_free(emu_config *c)
{
    for (size_t i = 0; i < NTAB; i++)
        if (is_str(&tab[i])) {
            free(*str_at(c, &tab[i]));
            *str_at(c, &tab[i]) = NULL;
        }
}

void config_copy(emu_config *dst, const emu_config *src, const cfg_setting *s)
{
    if (is_str(s)) {
        char *v = sdup(*str_at(src, s));
        free(*str_at(dst, s));
        *str_at(dst, s) = v;
    } else if (s->type == CFG_REAL)
        *real_at(dst, s) = *real_at(src, s);
    else
        *int_at(dst, s) = *int_at(src, s);
}

/* Whether WORD is one of the '|'-separated words in LIST; its index or -1. */
static int word_index(const char *list, const char *word)
{
    int i = 0;
    for (const char *p = list; p && *p; i++) {
        size_t n = strcspn(p, "|");
        if (n == strlen(word) && !strncasecmp(p, word, n)) return i;
        p += n;
        if (*p) p++;
    }
    return -1;
}

static bool is_abs(const char *p) { return p[0] == '/'; }

/* base/rel, or rel as given when it is absolute or there is no base. */
static char *join(const char *base, const char *rel)
{
    if (!base || !*base || is_abs(rel)) return strdup(rel);
    char *r;
    if (asprintf(&r, "%s/%s", base, rel) < 0) return NULL;
    return r;
}

/* An absolute form of a path for a saved file, which may be read from another directory. */
static char *abs_path(const char *p)
{
    char buf[PATH_MAX];
    if (is_abs(p)) return strdup(p);
    if (realpath(p, buf)) return strdup(buf);
    if (!getcwd(buf, sizeof buf)) return strdup(p);
    return join(buf, p);
}

/* A path, or "parts:A,B,..." with each file joined to base or made absolute. */
static char *path_list(const char *spec, const char *base, bool absolute)
{
    if (strncmp(spec, "parts:", 6)) return absolute ? abs_path(spec) : join(base, spec);
    char *r = strdup("parts:"), *list = strdup(spec + 6), *save = NULL;
    for (char *p = list ? strtok_r(list, ",", &save) : NULL; r && p; p = strtok_r(NULL, ",", &save)) {
        char *full = absolute ? abs_path(p) : join(base, p), *n = NULL;
        if (!full || asprintf(&n, "%s%s%s", r, r[6] ? "," : "", full) < 0) n = NULL;
        free(full);
        free(r);
        r = n;
    }
    free(list);
    return r;
}

/* A device spec with its file: or tty: path joined to base, or made absolute. */
static char *device_path(const char *spec, const char *base, bool absolute)
{
    static const char *const kinds[] = {"file:", "tty:"};
    for (int k = 0; k < 2; k++) {
        size_t kl = strlen(kinds[k]);
        if (strncmp(spec, kinds[k], kl)) continue;
        const char *path = spec + kl;
        const char *opt = kl == 4 ? strchr(path, ',') : NULL; /* tty:DEVICE,local */
        char p[PATH_MAX];
        snprintf(p, sizeof p, "%.*s", opt ? (int)(opt - path) : (int)strlen(path), path);
        char *full = absolute ? abs_path(p) : join(base, p), *r;
        if (!full || asprintf(&r, "%s%s%s", kinds[k], full, opt ? opt : "") < 0) r = NULL;
        free(full);
        return r;
    }
    return strdup(spec);
}

bool config_parse(emu_config *c, const cfg_setting *s, const char *val, const char *base, char *err, size_t n)
{
    if (!*val) {
        emu_config d;
        config_defaults(&d);
        config_copy(c, &d, s);
        config_free(&d);
        return true;
    }
    if ((s->flags & CFG_AUTO) && !strcasecmp(val, "auto")) {
        if (s->type == CFG_REAL) *real_at(c, s) = -1;
        else *int_at(c, s) = -1;
        return true;
    }
    const char *autos = s->flags & CFG_AUTO ? " or auto" : "";
    char *end;
    switch (s->type) {
    case CFG_STR:
    case CFG_PATH:
    case CFG_DEVICE: {
        char *v = s->type == CFG_DEVICE ? device_path(val, base, false)
                  : s->type == CFG_PATH && word_index(s->values, val) < 0 ? path_list(val, base, false)
                                                                          : strdup(val);
        if (!v) { snprintf(err, n, "%s: out of memory", s->key); return false; }
        free(*str_at(c, s));
        *str_at(c, s) = v;
        return true;
    }
    case CFG_BOOL: {
        int i = word_index("off|on|no|yes|false|true|0|1", val);
        if (i < 0) { snprintf(err, n, "%s: on or off%s, not \"%s\"", s->key, autos, val); return false; }
        *int_at(c, s) = i & 1;
        return true;
    }
    case CFG_ENUM: {
        int i = word_index(s->values, val);
        if (i < 0) { snprintf(err, n, "%s: one of %s%s, not \"%s\"", s->key, s->values, autos, val); return false; }
        *int_at(c, s) = i;
        return true;
    }
    case CFG_INT:
    case CFG_HEX: {
        errno = 0;
        long v = strtol(val, &end, s->type == CFG_HEX ? 16 : 10);
        if (errno || *end || end == val || v < s->lo || v > s->hi) {
            if (s->type == CFG_HEX)
                snprintf(err, n, "%s: hex %x to %x%s, not \"%s\"", s->key, (unsigned)s->lo, (unsigned)s->hi, autos, val);
            else
                snprintf(err, n, "%s: %.0f to %.0f%s, not \"%s\"", s->key, s->lo, s->hi, autos, val);
            return false;
        }
        *int_at(c, s) = (int)v;
        return true;
    }
    case CFG_REAL: {
        double v = strtod(val, &end);
        if (*end || end == val || v < s->lo || v > s->hi) {
            snprintf(err, n, "%s: %g to %g%s, not \"%s\"", s->key, s->lo, s->hi, autos, val);
            return false;
        }
        *real_at(c, s) = v;
        return true;
    }
    }
    return false;
}

void config_format(const emu_config *c, const cfg_setting *s, char *out, size_t n)
{
    if (is_str(s)) { snprintf(out, n, "%s", *str_at(c, s) ? *str_at(c, s) : ""); return; }
    if (s->type == CFG_REAL) {
        double v = *real_at(c, s);
        if (v < 0) snprintf(out, n, "auto");
        else snprintf(out, n, "%g", v);
        return;
    }
    int v = *int_at(c, s);
    if (v < 0 && (s->flags & CFG_AUTO)) { snprintf(out, n, "auto"); return; }
    switch (s->type) {
    case CFG_BOOL: snprintf(out, n, "%s", v ? "on" : "off"); break;
    case CFG_HEX: snprintf(out, n, "%02x", v); break;
    case CFG_ENUM: {
        const char *p = s->values;
        for (int i = 0; i < v && p; i++) p = strchr(p, '|') ? strchr(p, '|') + 1 : NULL;
        snprintf(out, n, "%.*s", p ? (int)strcspn(p, "|") : 1, p ? p : "?");
        break;
    }
    default: snprintf(out, n, "%d", v);
    }
}

bool config_is_default(const emu_config *c, const cfg_setting *s)
{
    char a[PATH_MAX + 64], b[PATH_MAX + 64];
    emu_config d;
    config_defaults(&d);
    config_format(c, s, a, sizeof a);
    config_format(&d, s, b, sizeof b);
    config_free(&d);
    return !strcmp(a, b);
}

int config_cli(emu_config *c, int argc, char **argv, int i, char *err, size_t n)
{
    const char *a = argv[i];
    if (strncmp(a, "--", 2)) return 0;
    const cfg_setting *s = config_find(a + 2);
    if (!s && !strncmp(a + 2, "no-", 3)) {
        s = config_find(a + 5);
        if (!s || s->type != CFG_BOOL || (s->flags & CFG_NOCLI)) return 0;
        *int_at(c, s) = 0;
        return 1;
    }
    if (!s || (s->flags & CFG_NOCLI)) return 0;
    if (s->type == CFG_BOOL) { *int_at(c, s) = 1; return 1; }
    if (i + 1 >= argc) { snprintf(err, n, "%s needs a value", a); return -1; }
    char e[300];
    if (!config_parse(c, s, argv[i + 1], NULL, e, sizeof e)) { snprintf(err, n, "--%s", e); return -1; }
    return 2;
}

bool config_check(const emu_config *c, char *err, size_t n)
{
    if (!c->rom_h != !c->rom_l) { snprintf(err, n, "give both rom-h and rom-l"); return false; }
    if (c->rom && c->rom_h) { snprintf(err, n, "give rom or rom-h and rom-l, not both"); return false; }
    if (c->memory_board == 0 && c->ram_exp > 0) {
        snprintf(err, n, "memory-board off needs ram-exp 0 (the expansion RAM is on that board)");
        return false;
    }
    if (c->ssdcc_irq >= 2 && c->ssdcc_irq <= 4) {
        snprintf(err, n, "ssdcc-irq: level 1, 5, 6 or 7 (2 to 4 are the VIA, SCC and cassette)");
        return false;
    }
    int y, mo, d, h, mi, s;
    if (c->smartwatch_time && (sscanf(c->smartwatch_time, "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &s) != 6 ||
                               y < 1980 || y > 2079)) {
        snprintf(err, n, "smartwatch-time takes \"YYYY-MM-DD HH:MM:SS\", 1980 to 2079");
        return false;
    }
    return true;
}

char **config_argv(const emu_config *c, const char *argv0)
{
    char **av = calloc(2 * NTAB + 2, sizeof *av);
    int n = 0;
    if (!av) return NULL;
    av[n++] = strdup(argv0);
    for (size_t i = 0; i < NTAB; i++) {
        const cfg_setting *s = &tab[i];
        if (config_is_default(c, s)) continue;
        char v[PATH_MAX + 64], o[80];
        config_format(c, s, v, sizeof v);
        if (s->flags & CFG_NOCLI) { /* scsiN: --scsi N=IMG */
            av[n++] = strdup("--scsi");
            if (asprintf(&av[n++], "%s=%s", s->key + 4, v) < 0) av[n - 1] = NULL;
        } else if (s->type == CFG_BOOL) {
            snprintf(o, sizeof o, strcmp(v, "on") ? "--no-%s" : "--%s", s->key);
            av[n++] = strdup(o);
        } else {
            snprintf(o, sizeof o, "--%s", s->key);
            av[n++] = strdup(o);
            av[n++] = strdup(v);
        }
    }
    return av;
}

void config_usage(FILE *f)
{
    for (size_t i = 0; i < NTAB; i++) {
        const cfg_setting *s = &tab[i];
        const char *use = strcmp(s->key, "scsi0") ? s->use : "--scsi ID=IMG";
        if (!use) continue;
        const char *h = s->help;
        if (!strcmp(s->key, "scsi0"))
            h = "a drive on the SCSI bus that the memory board and the SSDCC\n"
                "share (ID 0-7, repeatable). IMG is a whole-drive image with its\n"
                "partition table, or parts:VOL,VOL,... for a drive made of volume\n"
                "files (one 1616/OS or Minix file system each), partitions 0, 1, ...\n"
                "The SSDCC's /h0 and /h1 are partitions 0 and 1 of the ID 0 drive;\n"
                "V4.7x (or scsidvr.mrd, xscsidvr.mrd) serves ID 0 as /s0-/s3 and\n"
                "ID 1 as /x0-/x3. "
                "Images are written in place; make them read only to\n"
                "protect them. A .gz or .zip image is unpacked into memory and\n"
                "changes are lost at exit";
        size_t ul = strlen(use);
        fprintf(f, "  %s%*s", use, ul < 27 ? (int)(28 - ul) : 2, "");
        for (const char *p = h; *p;) {
            size_t l = strcspn(p, "\n");
            fprintf(f, "%.*s\n", (int)l, p);
            p += l;
            if (*p) { p++; fprintf(f, "%30s", ""); }
        }
    }
    fprintf(f, "  --config NAME               read settings from a file (key = value lines, the keys being\n"
               "%30sthe option names above); options given as well override it.\n"
               "%30sNAME with no '/' and no .conf is a profile in\n"
               "%30s%s\n"
               "  --save-config NAME          write the settings (file and options) to NAME and exit\n",
            "", "", "", "$XDG_CONFIG_HOME/emu1616/NAME.conf (else ~/.config/emu1616)");
}

/* The user's config directory for profiles: $XDG_CONFIG_HOME/emu1616, else
 * $HOME/.config/emu1616. A port to another host changes this function. */
static bool config_dir(char *buf, size_t n)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x) return (size_t)snprintf(buf, n, "%s/emu1616", x) < n;
    if (h && *h) return (size_t)snprintf(buf, n, "%s/.config/emu1616", h) < n;
    return false;
}

const char *config_path(const char *name, char *buf, size_t n)
{
    size_t l = strlen(name);
    if (strchr(name, '/') || (l > 5 && !strcmp(name + l - 5, ".conf"))) return name;
    char dir[PATH_MAX];
    if (!config_dir(dir, sizeof dir) || (size_t)snprintf(buf, n, "%s/%s.conf", dir, name) >= n) return name;
    return buf;
}

bool config_load(emu_config *c, const char *path, char *err, size_t n)
{
    FILE *f = fopen(path, "r");
    if (!f) { snprintf(err, n, "%s: %s", path, strerror(errno)); return false; }
    char base[PATH_MAX];
    const char *slash = strrchr(path, '/');
    snprintf(base, sizeof base, "%.*s", slash ? (int)(slash - path) : 0, path);
    if (slash && slash == path) strcpy(base, "/");
    char line[PATH_MAX + 128];
    int ln = 0;
    bool ok = true;
    while (ok && fgets(line, sizeof line, f)) {
        ln++;
        char *p = line, *e = line + strlen(line);
        while (e > p && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#') continue;
        char *eq = strchr(p, '=');
        if (!eq) { snprintf(err, n, "%s:%d: expected key = value", path, ln); ok = false; break; }
        char *k = p, *ke = eq, *v = eq + 1;
        while (ke > k && (ke[-1] == ' ' || ke[-1] == '\t')) ke--;
        *ke = 0;
        while (*v == ' ' || *v == '\t') v++;
        const cfg_setting *s = config_find(k);
        char e2[300];
        if (!s && (!strcmp(k, "hd0") || !strcmp(k, "hd1"))) {
            snprintf(err, n, "%s:%d: hd0 and hd1 are gone: give the volumes as scsi0 = parts:H0.IMG,H1.IMG", path, ln);
            ok = false;
        } else if (!s) { snprintf(err, n, "%s:%d: unknown setting \"%s\"", path, ln, k); ok = false; }
        else if (!config_parse(c, s, v, base, e2, sizeof e2)) { snprintf(err, n, "%s:%d: %s", path, ln, e2); ok = false; }
    }
    fclose(f);
    return ok;
}

bool config_save(const emu_config *c, const char *path, char *err, size_t n)
{
    char tmp[PATH_MAX + 8];
    /* A profile's directory may not exist yet. */
    char dir[PATH_MAX];
    if (config_dir(dir, sizeof dir) && !strncmp(path, dir, strlen(dir))) {
        char parent[PATH_MAX];
        snprintf(parent, sizeof parent, "%s", dir);
        char *s = strrchr(parent, '/');
        if (s) { *s = 0; mkdir(parent, 0700); }
        mkdir(dir, 0700);
    }
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) { snprintf(err, n, "%s: %s", tmp, strerror(errno)); return false; }
    fprintf(f, "# Applix 1616 emulator settings: emu1616 --config %s\n"
               "# Commented lines are defaults. emu1616 --help describes each setting.\n", path);
    for (int g = 0; g < CFG_NGROUPS; g++) {
        fprintf(f, "\n# --- %s ---\n", group_names[g]);
        for (size_t i = 0; i < NTAB; i++) {
            const cfg_setting *s = &tab[i];
            if (s->group != g) continue;
            char v[PATH_MAX + 64];
            config_format(c, s, v, sizeof v);
            bool def = config_is_default(c, s);
            if (!def && (s->type == CFG_PATH || s->type == CFG_DEVICE) && *v &&
                word_index(s->values, v) < 0) {
                char *a = s->type == CFG_DEVICE ? device_path(v, NULL, true) : path_list(v, NULL, true);
                if (a) { snprintf(v, sizeof v, "%s", a); free(a); }
            }
            fprintf(f, "%s%s = %s\n", def ? "# " : "", s->key, v);
        }
    }
    if (fclose(f) != 0 || rename(tmp, path) != 0) {
        snprintf(err, n, "%s: %s", path, strerror(errno));
        unlink(tmp);
        return false;
    }
    return true;
}
