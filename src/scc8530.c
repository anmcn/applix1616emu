/* Z8530 SCC: enough of the register model for 1616/OS, with channels backed
 * by host serial endpoints (serial.c). Channel index 0 = B, 1 = A.
 *
 * Modelled: WR0-WR15 storage, register pointer, Rx FIFO (3 deep), Tx buffer
 * with character-time delay, Rx/Tx and external/status interrupt pending, MIE,
 * RR0-3, RR8, RR12, RR13, RR15, and the modified interrupt vector in RR2 (WR9
 * VIS). The line settings (baud rate from the time constant and clock mode,
 * data bits, parity, stop bits), DTR, RTS and break are passed to the backend,
 * which a tty applies to a host serial port; DCD and CTS come back from it,
 * are shown in RR0, interrupt when WR15 enables it, and gate the receiver and
 * transmitter when WR3's auto enables are on.
 * Not modelled: receiving a break, parity and framing errors, sync modes,
 * DPLL; the character time follows the baud rate only for a tty.
 */
#include <string.h>

#include "emu.h"

/* The baud rate generator clock: 1616/OS uses 3.75 MHz (brclock in ssrom/serial.c,
 * time constant = clock / (32 x baud) - 2 with the x16 clock mode). */
#define BRG_HZ 3750000L

typedef struct {
    u8 wr[16];
    int ptr;
    u8 fifo[3];
    int fifo_n;
    bool tx_empty;
    bool tx_ip;
    bool tx_held;   /* a byte waits for CTS (auto enables) */
    u8 tx_hold;
    u64 tx_done;
    u64 rx_next;
    bool dcd, cts;  /* as last read from the backend */
    bool es_ip;     /* external/status interrupt pending */
    u64 lines_next;
    long cfg_baud;  /* the settings last passed to the backend */
    int cfg_bits, cfg_parity;
    bool cfg_stop2;
    int cfg_lines;  /* DTR | RTS << 1 | break << 2, or -1 */
    u32 char_time;  /* cycles per character at the programmed rate (tty only) */
    u64 cfg_at;     /* apply the settings then (0: nothing pending) */
    serial_backend *sb;
} chan_t;

/* One chip's state. The 1616's SCC is instance 0; the disk card's (SSDCC
 * Z80 ports 60-63) is instance 1. S points at the one being used, so the
 * functions below serve both; the scc_card_ calls at the end switch it. */
typedef struct {
    chan_t ch[2];
    u8 wr2, wr9;
    u64 next_poll;
} scc_t;

static scc_t inst[2];
static scc_t *S = &inst[0];
u32 g_scc_char_cycles; /* 0 = default: 38400 baud, 10 bits per character */

static u32 char_cycles(const chan_t *c)
{
    if (c->char_time) return c->char_time; /* a tty: the programmed rate */
    if (g_scc_char_cycles) return g_scc_char_cycles;
    return g_cpu_hz / 3840;
}

static void apply_lines(chan_t *c)
{
    int l = (c->wr[5] & 0x80 ? 1 : 0) | (c->wr[5] & 0x02 ? 2 : 0) | (c->wr[5] & 0x10 ? 4 : 0);
    if (l == c->cfg_lines) return;
    c->cfg_lines = l;
    serial_set_lines(c->sb, l & 1, l & 2, l & 4);
}

/* Work out the line settings from WR3, WR4, WR5, WR12 and WR13. */
static void apply_config(chan_t *c)
{
    if (!serial_is_tty(c->sb)) return;
    static const int mult[] = { 1, 16, 32, 64 };
    static const int bits[] = { 5, 7, 6, 8 }; /* WR5 bits 6-5, WR3 bits 7-6 */
    int tc = c->wr[12] | c->wr[13] << 8;
    long baud = BRG_HZ / (2L * mult[c->wr[4] >> 6] * (tc + 2));
    int nb = bits[(c->wr[5] >> 5) & 3];
    int par = !(c->wr[4] & 1) ? 0 : (c->wr[4] & 2) ? 2 : 1;
    int sb = (c->wr[4] >> 2) & 3; /* 1: 1 stop bit, 2: 1.5, 3: 2 */
    bool stop2 = sb >= 2;
    if (baud < 1) baud = 1;
    c->char_time = (u32)((u64)g_cpu_hz * (1 + nb + (par ? 1 : 0) + (stop2 ? 2 : 1)) / baud);
    if (baud == c->cfg_baud && nb == c->cfg_bits && par == c->cfg_parity && stop2 == c->cfg_stop2) return;
    c->cfg_baud = baud, c->cfg_bits = nb, c->cfg_parity = par, c->cfg_stop2 = stop2;
    serial_config(c->sb, baud, nb, par, stop2);
}

static void chan_reset(chan_t *c)
{
    serial_backend *sb = c->sb;
    memset(c, 0, sizeof *c);
    c->sb = sb;
    c->tx_empty = true;
    c->dcd = c->cts = true;
    c->cfg_lines = -1;
    serial_get_lines(sb, &c->dcd, &c->cts);
    apply_lines(c); /* a reset drops DTR and RTS */
}

void scc_reset(void)
{
    chan_reset(&S->ch[0]);
    chan_reset(&S->ch[1]);
    S->wr2 = 0;
    S->wr9 = 0xC0;
}

void scc_attach(int chan, serial_backend *sb)
{
    chan_t *c = &S->ch[chan & 1];
    c->sb = sb;
    c->cfg_lines = -1;
    serial_get_lines(sb, &c->dcd, &c->cts);
    apply_lines(c);
}

static void poll_lines(chan_t *c, u64 now);

serial_backend *scc_backend(int chan) { return S->ch[chan & 1].sb; }

/* Plug another device into a running channel: the new backend gets the
 * current settings and DTR and RTS, and a change in DCD or CTS interrupts
 * as it would when a cable is pulled or plugged in. */
serial_backend *scc_plug(int chan, serial_backend *sb)
{
    chan_t *c = &S->ch[chan & 1];
    serial_backend *old = c->sb;
    c->sb = sb;
    c->cfg_lines = -1;
    c->cfg_baud = 0;
    c->char_time = 0;
    apply_lines(c);
    apply_config(c);
    c->lines_next = 0;
    poll_lines(c, emu_now());
    return old;
}

static bool auto_enables(const chan_t *c) { return c->wr[3] & 0x20; }
static bool rx_ip(const chan_t *c) { return (c->wr[1] & 0x18) && c->fifo_n > 0; }
static bool tx_ip(const chan_t *c) { return c->tx_ip && (c->wr[1] & 0x02); }
static bool es_ip(const chan_t *c) { return c->es_ip && (c->wr[1] & 0x01); }

bool scc_irq(void)
{
    if (!(S->wr9 & 0x08)) return false;
    return rx_ip(&S->ch[0]) || rx_ip(&S->ch[1]) || tx_ip(&S->ch[0]) || tx_ip(&S->ch[1]) || es_ip(&S->ch[0]) || es_ip(&S->ch[1]);
}

static int vector_code(void)
{
    if (rx_ip(&S->ch[1])) return 6;
    if (tx_ip(&S->ch[1])) return 4;
    if (es_ip(&S->ch[1])) return 5;
    if (rx_ip(&S->ch[0])) return 2;
    if (tx_ip(&S->ch[0])) return 0;
    if (es_ip(&S->ch[0])) return 1;
    return 3;
}

static u8 rr3(void)
{
    return (rx_ip(&S->ch[1]) << 5) | (tx_ip(&S->ch[1]) << 4) | (es_ip(&S->ch[1]) << 3) |
           (rx_ip(&S->ch[0]) << 2) | (tx_ip(&S->ch[0]) << 1) | es_ip(&S->ch[0]);
}

static void send(chan_t *c, u8 v, u64 now)
{
    if (c->sb) serial_write(c->sb, v);
    c->tx_done = now + char_cycles(c);
}

/* Read DCD and CTS about every 5 ms of emulated time; a change latches the
 * external/status interrupt if WR15 enables that source. */
static void poll_lines(chan_t *c, u64 now)
{
    if (now < c->lines_next) return;
    c->lines_next = now + g_cpu_hz / 200;
    bool dcd, cts;
    serial_get_lines(c->sb, &dcd, &cts);
    if ((dcd != c->dcd && (c->wr[15] & 0x08)) || (cts != c->cts && (c->wr[15] & 0x20))) c->es_ip = true;
    c->dcd = dcd, c->cts = cts;
}

void scc_advance(u64 now)
{
    for (int i = 0; i < 2; i++) {
        chan_t *c = &S->ch[i];
        poll_lines(c, now);
        if (c->cfg_at && now >= c->cfg_at) {
            c->cfg_at = 0;
            apply_config(c);
        }
        if (c->tx_held && (c->cts || !auto_enables(c))) {
            c->tx_held = false;
            send(c, c->tx_hold, now);
        }
        /* A tty's kernel queue drains at the real line rate: keep the buffer
         * full until it has room, so a fast emulation loses nothing. */
        if (!c->tx_empty && !c->tx_held && now >= c->tx_done && !serial_tx_busy(c->sb)) {
            c->tx_empty = true;
            c->tx_ip = true;
        }
        if (c->sb && c->fifo_n < 3 && now >= c->rx_next && now >= S->next_poll) {
            int b = serial_read(c->sb);
            if (b >= 0) {
                c->rx_next = now + char_cycles(c);
                if (!auto_enables(c) || c->dcd) c->fifo[c->fifo_n++] = (u8)b; /* DCD enables the receiver */
            }
        }
    }
    if (now >= S->next_poll) S->next_poll = now + 4 * LINE_CYCLES;
}

u8 scc_read(int ci, int data)
{
    chan_t *c = &S->ch[ci & 1];
    scc_advance(emu_now());
    u8 r = 0;
    if (data) {
        if (c->fifo_n) {
            r = c->fifo[0];
            memmove(c->fifo, c->fifo + 1, --c->fifo_n);
        }
        if (g_log_io) emu_log("SCC%c data r = %02x", ci ? 'A' : 'B', r);
        return r;
    }
    int reg = c->ptr;
    c->ptr = 0;
    switch (reg) {
    case 0: r = (c->fifo_n ? 1 : 0) | (c->tx_empty ? 4 : 0) | (c->dcd ? 0x08 : 0) | (c->cts ? 0x20 : 0) | 0x40; break;
    case 1: r = c->tx_empty ? 1 : 0; break;
    case 2: {
        r = S->wr2;
        if (!ci && (S->wr9 & 1)) {
            int code = vector_code();
            r = (S->wr9 & 0x10) ? (u8)((S->wr2 & ~0x70) | (code << 4)) : (u8)((S->wr2 & ~0x0E) | (code << 1));
        }
        break;
    }
    case 3: r = ci ? rr3() : 0; break;
    case 8:
        if (c->fifo_n) {
            r = c->fifo[0];
            memmove(c->fifo, c->fifo + 1, --c->fifo_n);
        }
        break;
    case 10: r = 0; break;
    case 12: r = c->wr[12]; break;
    case 13: r = c->wr[13]; break;
    case 15: r = c->wr[15]; break;
    default: r = 0; break;
    }
    if (g_log_io) emu_log("SCC%c RR%d = %02x", ci ? 'A' : 'B', reg, r);
    return r;
}

static void tx_byte(chan_t *c, u8 v)
{
    c->tx_empty = false;
    c->tx_ip = false;
    if (auto_enables(c) && !c->cts) { /* CTS enables the transmitter */
        c->tx_held = true;
        c->tx_hold = v;
        return;
    }
    send(c, v, emu_now());
}

void scc_write(int ci, int data, u8 v)
{
    chan_t *c = &S->ch[ci & 1];
    scc_advance(emu_now());
    if (data) {
        if (g_log_io) emu_log("SCC%c data w %02x", ci ? 'A' : 'B', v);
        tx_byte(c, v);
        return;
    }
    int reg = c->ptr;
    c->ptr = 0;
    if (g_log_io) emu_log("SCC%c WR%d <- %02x", ci ? 'A' : 'B', reg, v);
    if (reg == 0) {
        c->wr[0] = v;
        c->ptr = v & 7;
        switch ((v >> 3) & 7) {
        case 1: c->ptr |= 8; break; /* point high */
        case 2: c->es_ip = false; break; /* reset external/status interrupts */
        case 5: c->tx_ip = false; break; /* reset Tx interrupt pending */
        default: break;
        }
        return;
    }
    switch (reg) {
    case 1: {
        bool was = c->wr[1] & 2;
        c->wr[1] = v;
        if (!was && (v & 2) && c->tx_empty) c->tx_ip = true; /* enabling Tx IE with empty buffer */
        break;
    }
    case 2: S->wr2 = v; break;
    case 9:
        S->wr9 = v & 0x3F;
        switch (v >> 6) {
        case 1: chan_reset(&S->ch[0]); break;
        case 2: chan_reset(&S->ch[1]); break;
        case 3: chan_reset(&S->ch[0]); chan_reset(&S->ch[1]); S->wr2 = 0; S->wr9 = 0xC0; break;
        }
        break;
    default:
        if (reg < 16) c->wr[reg] = v;
        if (reg == 5) apply_lines(c);
        /* 1616/OS writes WR3, 4, 5, 12 and 13 one after another: apply the
         * settings 1 ms after the last, not each half-programmed step. */
        if ((reg == 3 || reg == 4 || reg == 5 || reg == 12 || reg == 13) && serial_is_tty(c->sb))
            c->cfg_at = emu_now() + g_cpu_hz / 1000;
        break;
    }
}

/* The disk card's Z8530. Its port decode: A0 selects data or control, A1 the
 * channel (0: B, 1: A). The same code as the main SCC, on its own state; the
 * baud rate clock is the card's PCLK, also 3.75 MHz. */
#define ON_CARD(stmt) do { S = &inst[1]; stmt; S = &inst[0]; } while (0)

void scc_card_reset(void) { ON_CARD(scc_reset()); }
void scc_card_attach(int chan, serial_backend *sb) { ON_CARD(scc_attach(chan, sb)); }
serial_backend *scc_card_backend(int chan) { return inst[1].ch[chan & 1].sb; }
void scc_card_advance(u64 now) { ON_CARD(scc_advance(now)); }

u8 scc_card_read(int port)
{
    u8 r;
    ON_CARD(r = scc_read((port >> 1) & 1, port & 1));
    return r;
}

void scc_card_write(int port, u8 v) { ON_CARD(scc_write((port >> 1) & 1, port & 1, v)); }
