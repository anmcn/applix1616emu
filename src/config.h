/* Machine and host settings: one table that the command line, config files,
 * the control socket and any front end read (docs/emulator-design.md,
 * "Configuration"). Nothing here depends on SDL or on a GUI toolkit. */
#ifndef CONFIG_H
#define CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

/* Value types. A front end picks a widget from the type. */
enum {
    CFG_STR,    /* free text */
    CFG_PATH,   /* a host file; relative paths in a config file are from its directory */
    CFG_DEVICE, /* a serial device spec; a path after "file:" or "tty:" is treated as a path */
    CFG_INT,
    CFG_HEX,
    CFG_REAL,
    CFG_BOOL,   /* on or off */
    CFG_ENUM,   /* one of the '|'-separated words in values */
};

/* Groups, for laying out a front end and the saved file. */
enum { CFG_MACHINE, CFG_MEDIA, CFG_PORTS, CFG_DISPLAY, CFG_HOST, CFG_NGROUPS };

#define CFG_LIVE 1  /* can change while running (live_set) */
#define CFG_AUTO 2  /* "auto" is a value (stored as -1) */
#define CFG_NOCLI 4 /* no --KEY option of its own (scsiN is set with --scsi N=IMG) */

typedef struct emu_config {
    /* machine: takes effect at power on */
    char *rom;           /* whole ROM (zip of both halves, or 128 KB image); NULL: rom_h and rom_l */
    char *rom_h, *rom_l; /* NULL: the built-in ROM */
    int cpu;             /* 0 = 68000, 1 = 68010 */
    double mhz;          /* -1 = the processor's clock */
    int ram_exp;         /* MB on the memory board */
    int enterproc_fix;   /* -1 = on for a 68010 with a ROM given */
    int smartwatch;
    char *smartwatch_time;
    int ssdcc_irq;       /* 0 = not linked */
    char *ssdcc_rom;     /* Z80 firmware: run the card at the Z80 level */
    int ssdcc_ram;       /* card RAM: 0 = 8 KB, 1 = 32 KB, 2 = 64 KB (default) */
    int dip;
    int mgr_pal;
    /* media */
    char *disk[2];       /* SSDCC fd0, fd1; "empty" = unit with nothing in it */
    char *scsi[8];       /* drives on the SCSI bus, by ID: an image or "parts:A,B,..." */
    int memory_board;    /* -1 = fitted with RAM or a SCSI drive */
    /* ports */
    char *serial[2];     /* A, B */
    char *card_serial[2]; /* the disk card's Z8530, A, B (Z80 level) */
    int baud;            /* -1 = default */
    /* display */
    int crt_blur;        /* -1 = sharp in a window, off headless; 0 off, 1 sharp, 2 soft */
    /* host */
    int headless, realtime, audio, panel, leds;
    int bridge;          /* the host bridge device (bridge.c) */
    char *control, *wav;
} emu_config;

typedef struct cfg_setting {
    const char *key; /* config file key; the option is --KEY (--KEY/--no-KEY for a bool) */
    int type, group, flags;
    size_t off;         /* the field in emu_config */
    const char *values; /* CFG_ENUM: the words; CFG_PATH: words that are not paths ("empty") */
    double lo, hi;      /* CFG_INT, CFG_HEX, CFG_REAL range */
    const char *use;    /* the option as --help shows it; NULL: shown with the one before */
    const char *help;   /* first line is the summary; more lines follow after '\n' */
} cfg_setting;

extern emu_config g_cfg; /* the running machine's settings (main.c) */

const cfg_setting *config_settings(size_t *n);
const cfg_setting *config_find(const char *key);
const char *config_group_name(int group);

void config_defaults(emu_config *c);
void config_free(emu_config *c);
/* Set one value from text. base: directory for relative paths, NULL = as given.
 * An empty value restores the default. */
bool config_parse(emu_config *c, const cfg_setting *s, const char *val, const char *base, char *err, size_t n);
void config_format(const emu_config *c, const cfg_setting *s, char *out, size_t n);
bool config_is_default(const emu_config *c, const cfg_setting *s);
void config_copy(emu_config *dst, const emu_config *src, const cfg_setting *s);

/* Command line: if argv[i] is a setting's option, apply it and return how many
 * arguments it used; 0 if it is not one; -1 on error (message in err). */
int config_cli(emu_config *c, int argc, char **argv, int i, char *err, size_t n);
bool config_check(const emu_config *c, char *err, size_t n);
/* The options that rebuild c from the defaults (argv0 first, NULL-terminated, malloc'd). */
char **config_argv(const emu_config *c, const char *argv0);
void config_usage(FILE *f);

/* Files: "key = value" lines, '#' comment lines. NAME with no '/' and no
 * ".conf" is a profile in the user's config directory. */
const char *config_path(const char *name, char *buf, size_t n);
bool config_load(emu_config *c, const char *path, char *err, size_t n);
bool config_save(const emu_config *c, const char *path, char *err, size_t n);

/* Changes to the running machine (live.c). A live setting changes at once,
 * in g_cfg and g_next; any other is stored in g_next, the settings for the
 * next power cycle, which restarts the emulator with them. */
typedef enum { LIVE_DONE, LIVE_FAILED, LIVE_WAIT } live_result;
extern emu_config g_next;
void live_init(void);   /* g_next = g_cfg, once the machine is built */
bool live_pending(void); /* g_next differs from g_cfg in a power-on setting */
live_result live_set(const char *key, const char *val, char *msg, size_t n);

#endif
