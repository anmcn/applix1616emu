/* Applix 1616 emulator: shared declarations */
#ifndef EMU_H
#define EMU_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

extern const char emu_version[]; /* tools/version.sh, made by the Makefile */
extern u32 g_cpu_hz;     /* 7.5 MHz (68000) or 15 MHz (68010) */
extern u32 g_line_cycles; /* CPU cycles per 15625 Hz scan line */
#define CPU_HZ g_cpu_hz
#define E_DIVIDER 10u        /* E clock = CPU clock / 10 */
#define LINE_CYCLES g_line_cycles

/* ---- time (emu.c / main.c) ---- */
u64 emu_now(void);           /* CPU cycles since power on */
extern bool g_log_io;
extern bool g_crt; /* show (and dump) the display through the CRT simulation (--crt-blur) */
extern bool g_mgr_pal; /* the MGR PAL is fitted at U3 (default); --no-mgr-pal for SSEG's EGA mode */
extern int g_crt_blur; /* CRT blur level: 0 soft, 1 sharp (the default; --crt-blur, Ctrl+Shift+F12) */
void emu_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void irq_update(void);

/* ---- smartwatch.c: DS1216E clock under the low ROM ---- */
extern bool g_smartwatch; /* fitted */
bool smartwatch_fit(const char *when); /* NULL: host local time; else "YYYY-MM-DD HH:MM:SS" */
int smartwatch_access(u32 addr);       /* a ROM read cycle on U26L: -1, or the bit the chip drives */

/* ---- bus.c ---- */
void bus_init(int expansion_mb);
bool bus_load_rom(const char *high_path, const char *low_path);
bool bus_load_rom_archive(const char *path); /* --rom: see archive.c */
void bus_load_rom_data(const u8 *high, const u8 *low); /* two 64 KB halves */
void bus_reset(void);
int bus_patch_enterproc(void); /* 68010 scheduler frame fix; see docs/68010-scheduler-frame.md */
bool bus_halted(void);      /* double bus fault: the CPU has halted until reset */
void bus_clear_halt(void);
void bus_instruction_start(void); /* called before each instruction */
void bus_watch(u32 lo, u32 hi); /* log CPU writes that touch [lo, hi) */
u8 bus_peek8(u32 addr);      /* no side effects, no bus errors; 0xFF if unmapped */
extern bool g_log_rom_writes; /* --log-rom-writes */
void bus_report_rom_writes(void);
u32 obram_base(void);
const u8 *obram(void);       /* 512 KB on-board RAM */
u8 *bus_ram_ptr(u32 addr, u32 len); /* host pointer into RAM, or NULL */
extern u8 g_vidlatch, g_centlatch, g_daclatch, g_amuxlatch;
extern u8 g_palette[4];
extern u8 g_dip;             /* input port bits 7..2, see docs */
void bus_set_dip(u8 v);

/* ---- via6522.c ---- */
void via_reset(void);
u8 via_read(int reg);
void via_write(int reg, u8 v);
void via_advance(u64 now);   /* catch timers up to 'now' */
bool via_irq(void);
bool via_casirq(void);       /* cassette write interrupt, level 4 */
void via_set_ca2(bool level); /* vertical sync (the OS clears IFR bit 0 in its vsync handler) */
void via_key_push(u8 scancode);
int via_key_queued(void);
bool via_mode640(void);
u8 via_pra_out(void);

/* ---- bridge.c: the host bridge device at $FFD000 (docs/bridge.md) ---- */
enum { BR_PUT = 1, BR_GET, BR_LS, BR_RM, BR_MKDIR, BR_RUN };
void bridge_enable(void);
bool bridge_enabled(void);
bool bridge_agent_seen(void);
bool bridge_at(u32 addr);
bool bridge_read(u32 addr, u8 *v);
bool bridge_write(u32 addr, u8 v);
const char *bridge_submit(int kind, int owner, const char *path, const char *arg, const char *hostfile);
bool bridge_busy(int owner);
void bridge_forget(int owner);
void bridge_status(char *out, size_t n);
void control_complete(int owner, const char *head, const char *body, size_t len); /* reply to a waiting client */

/* ---- scc8530.c ---- */
void scc_reset(void);
u8 scc_read(int chan, int data);
void scc_write(int chan, int data, u8 v);
void scc_advance(u64 now);
bool scc_irq(void);
/* Host side of each channel (0 = B, 1 = A). */
typedef struct serial_backend serial_backend;
void scc_attach(int chan, serial_backend *sb);
serial_backend *scc_plug(int chan, serial_backend *sb); /* swap a running channel's backend; returns the old one */
serial_backend *scc_backend(int chan);
void scc_card_reset(void);                  /* the disk card's Z8530 (Z80 ports 60-63) */
void scc_card_attach(int chan, serial_backend *sb);
serial_backend *scc_card_backend(int chan);
void scc_card_advance(u64 now);
u8 scc_card_read(int port);
void scc_card_write(int port, u8 v);

/* ---- serial.c ---- */
serial_backend *serial_open(const char *spec); /* "null", "stdio", "pty", "tcp:PORT", "file:PATH",
                                                 "tty:DEVICE[,local]", "mouse", "mouse:ms" */
int serial_read(serial_backend *sb);           /* -1 if nothing */
void serial_write(serial_backend *sb, u8 c);
void serial_close(serial_backend *sb);
const char *serial_describe(serial_backend *sb);
/* Line settings and modem lines; only a tty backend acts on them. */
bool serial_is_tty(serial_backend *sb);
void serial_config(serial_backend *sb, long baud, int bits, int parity, bool stop2); /* parity 0 none, 1 odd, 2 even */
void serial_set_lines(serial_backend *sb, bool dtr, bool rts, bool brk);
void serial_get_lines(serial_backend *sb, bool *dcd, bool *cts); /* both true unless a tty says otherwise */
bool serial_tx_busy(serial_backend *sb);    /* a tty's output queue is still full */

/* ---- mouse.c: serial mouse (--serial-a mouse | mouse:ms) ---- */
void mouse_attach(bool microsoft);
bool mouse_attached(void);
void mouse_detach(void);
void mouse_move(int dx, int dy);  /* host convention: x right, y down */
void mouse_set_buttons(int b);    /* bit 0 left, 1 middle, 2 right */
int mouse_buttons(void);
int mouse_read_byte(void);        /* next byte for the SCC, -1 if nothing */

/* ---- crtc6845.c ---- */
void crtc_reset(void);
u8 crtc_read(int rs);
void crtc_write(int rs, u8 v);
void crtc_advance_line(void);       /* called once per scan line */
u8 crtc_reg(int n);
int crtc_frame_lines(void);
u32 crtc_line_cycles(void);         /* CPU cycles per scan line, from R0 */
unsigned long crtc_frames(void);

/* ---- audio.c ---- */
bool audio_init(bool use_sdl, const char *wav_path);
void audio_advance(u64 now);
void audio_dac(u8 v);        /* DAC latch written */
void audio_mux(u8 v);        /* analogue multiplexer latch written */
void audio_shutdown(void);

/* ---- ssdcc.c ---- */
bool ssdcc_attach(int unit, const char *path); /* floppy units 0-1 */
bool ssdcc_present(void);    /* card answers only when an image is attached */
u8 ssdcc_read(u32 addr);
void ssdcc_write(u32 addr, u8 v);
void ssdcc_reset(void);
void ssdcc_report(void);
int ssdcc_unit_number(const char *name); /* "fd0", "fd1" -> 0, 1, else -1 */
bool ssdcc_busy(void);       /* in the middle of a command */
bool ssdcc_change(int unit, const char *path, char *msg, size_t len); /* floppy; path NULL = eject */
void ssdcc_cold_reset(void); /* read the SCSI partition table again */
void ssdcc_status(char *buf, size_t len);
void ssdcc_set_irq_level(int level); /* INT LEVEL strap for EIRQ1; 0 = not linked */
int ssdcc_irq(void);         /* level of a pending EIRQ1, else 0 */
void ssdcc_int_ack(int level); /* CPU acknowledged an interrupt at this level */
void ssdcc_use_drive(bool drive0); /* fit the card; drive0: /h0, /h1 from the ID 0 drive's table */

/* ---- ssdcc_z80.c: the card at the Z80 level (--ssdcc-rom) ---- */
bool ssdcc_z80_fit(const char *rom_path, int ram_kb); /* binary dump or Intel hex; 8, 32 or 64 KB */
bool ssdcc_z80_fitted(void);
void ssdcc_z80_advance(void); /* run the Z80 up to emu_now() */
u8 ssdcc_z80_read(u32 addr);
void ssdcc_z80_write(u32 addr, u8 v);
void ssdcc_z80_reset(void);
bool ssdcc_z80_eirq(void);
void ssdcc_z80_clear_eirq(void);
void ssdcc_z80_report(void);

int ssdcc_floppy(int unit, bool *ro, u32 *nblocks); /* floppy image fd, or -1 */
bool ssdcc_floppy_ds80(int unit);                   /* the image is a Microbee DS80 disk */

/* LEDs (leds.c): times are 68000 cycles. The band is drawn by ledband.c. */
enum { LED_POWER, LED_STATUS, LED_CARD, LED_F0, LED_F1, LED_HD, NLEDS };
void led_reset(u64 now);
void led_set(int led, bool on, u64 t);
void led_pulse(int led, u64 t, u64 len); /* on for len cycles from t */
float led_level(int led, u64 now);       /* brightness 0 to 1, sampled once per frame */
bool led_is_on(int led, u64 now);
u32 led_edges(int led);
bool led_fitted(int led);
bool ncr_any_drive(void);               /* a SCSI drive is attached (ncr5380.c) */
const char *led_name(int led);

/* ---- wd1772.c: the card's floppy controller and drives (Z80 level) ---- */
u8 wd_read(int reg, u64 z80_cycles);
void wd_write(int reg, u8 v, u64 z80_cycles);
void wd_latch(u8 latch, u64 z80_cycles);   /* drive select, motor, side */
u8 wd_drive_status(u64 z80_cycles);        /* latch read bits 1-0 */
void wd_disk_changed(int unit);
void wd_reset(void);
void wd_report(void);

/* ---- ncr5380.c: memory board SCSI ---- */
void ncr_init(void);
void ncr_set_present(bool fitted); /* the memory board is fitted */
bool ncr_present(void);
bool ncr_attach(int id, const char *spec); /* whole-drive image, or "parts:A,B,..." volume files */
bool ncr_drive(int id, u32 *nsect, const char **spec); /* false: no drive at id */
int ncr_drive_io(int id, u32 sector, u8 *buf, bool write); /* 0 ok, 1 write protected, 2 error */
bool ncr_drive_ro(int id, u32 sector);
u8 ncr_card_read(int reg);           /* the SSDCC's 5380 (Z80 ports 20-27) */
void ncr_card_write(int reg, u8 v);
void ncr_card_reset(void);
u8 ncr_card_dma_read(void);          /* Z80 ports 28-3F: DMA data with DACK */
void ncr_card_dma_write(u8 v);
bool ncr_read(u32 addr, u8 *v);    /* false: bus error (wait window with no DRQ) */
bool ncr_write(u32 addr, u8 v);
void ncr_reset(void);
void ncr_report(void);
int ncr_drive_fd(int id, bool *ro, u32 *nsect, const char **path); /* -1 if no drive */

/* ---- control.c ---- */
bool control_open(const char *path);
void control_poll(void);     /* once per frame */
void control_close(void);
void emu_request_reset(bool cold); /* main.c: acted on after the current slice */
bool emu_type(const char *text);   /* main.c: queue keystrokes, "\n" = Return */
size_t emu_keys_queued(void);

/* ---- gui.c ---- */
bool gui_init(void);
/* *reset_req: 0 none, 1 warm reset (F11), 2 power cycle (Ctrl+Shift+F11). */
bool gui_frame(int *reset_req, bool *shot_req);
void gui_shutdown(void);
void gui_display_changed(void); /* the CRT look changed */
bool gui_panel(bool show);       /* show or hide the settings panel; false: there is none */

/* ---- video.c ---- */
/* Render the display into 32-bit 0x00RRGGBB pixels. Returns width/height. */
int video_render(u32 *pixels, int max_w, int max_h, int *w, int *h);
bool video_write_image(const char *path); /* PNG if the name ends in .png, else PPM */

/* archive.c: .gz and .zip disk images and ROMs */
bool arc_compressed(const char *path);                       /* the name ends in .gz or .zip */
int arc_open_image(const char *path, char *err, size_t n);   /* unpacked into a memory file: its fd, or -1 */
u8 *arc_read_file(const char *path, size_t *len, char *err, size_t n); /* plain or compressed; malloc'd */
bool arc_read_rom(const char *path, u8 *h, u8 *l, char *err, size_t n); /* --rom: two 64 KB halves */
bool arc_save_fd(int fd, const char *path, bool force, char *err, size_t n); /* whole fd to a new file */
int ssdcc_image_fd(int unit); /* a floppy unit's image file, or -1 */
bool ncr_busy(void);          /* a target holds the bus */
bool ncr_save_image(int id, const char *path, bool force, char *msg, size_t n); /* copy, then use the copy */
/* The border colour as 0x00RRGGBB, from the video latch. */
u32 video_border_rgb(void);

/* ---- crt.c ---- */
#define CRT_W 1280
#define CRT_H 960
/* Draw a w x h frame (row stride in pixels) and its border as a CRT would show it, into CRT_W x CRT_H
 * pixels. Returns false, leaving out untouched, when nothing changed since the last call (unless force). */
bool crt_render(const u32 *src, int stride, int w, int h, u32 border, u32 *out, bool force);

#endif
