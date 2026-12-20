/* Z8530 SCC: enough of the register model for 1616/OS, with channels backed
 * by host serial endpoints (serial.c). Channel index 0 = B, 1 = A.
 *
 * Modelled: WR0-WR15 storage, register pointer, Rx FIFO (3 deep), Tx buffer
 * with character-time delay, Rx/Tx interrupt pending, MIE, RR0-3, RR8, RR12,
 * RR13, RR15, and the modified interrupt vector in RR2 (WR9 VIS).
 * Not modelled: modem status interrupts, break, sync modes, baud rate timing
 * beyond one fixed character time, DPLL.
 */
#include <string.h>

#include "emu.h"

typedef struct {
    u8 wr[16];
    int ptr;
    u8 fifo[3];
    int fifo_n;
    bool tx_empty;
    bool tx_ip;
    u64 tx_done;
    u64 rx_next;
    serial_backend *sb;
} chan_t;

static chan_t ch[2];
static u8 wr2, wr9;
static u64 next_poll;
u32 g_scc_char_cycles; /* 0 = default: 38400 baud, 10 bits per character */

static u32 char_cycles(void) { return g_scc_char_cycles ? g_scc_char_cycles : g_cpu_hz / 3840; }

static void chan_reset(chan_t *c)
{
    serial_backend *sb = c->sb;
    memset(c, 0, sizeof *c);
    c->sb = sb;
    c->tx_empty = true;
}

void scc_reset(void)
{
    chan_reset(&ch[0]);
    chan_reset(&ch[1]);
    wr2 = 0;
    wr9 = 0xC0;
}

void scc_attach(int chan, serial_backend *sb) { ch[chan & 1].sb = sb; }

static bool rx_ip(const chan_t *c) { return (c->wr[1] & 0x18) && c->fifo_n > 0; }
static bool tx_ip(const chan_t *c) { return c->tx_ip && (c->wr[1] & 0x02); }

bool scc_irq(void)
{
    if (!(wr9 & 0x08)) return false;
    return rx_ip(&ch[0]) || rx_ip(&ch[1]) || tx_ip(&ch[0]) || tx_ip(&ch[1]);
}

static int vector_code(void)
{
    if (rx_ip(&ch[1])) return 6;
    if (tx_ip(&ch[1])) return 4;
    if (rx_ip(&ch[0])) return 2;
    if (tx_ip(&ch[0])) return 0;
    return 3;
}

static u8 rr3(void)
{
    return (rx_ip(&ch[1]) << 5) | (tx_ip(&ch[1]) << 4) | (rx_ip(&ch[0]) << 2) | (tx_ip(&ch[0]) << 1);
}

void scc_advance(u64 now)
{
    for (int i = 0; i < 2; i++) {
        chan_t *c = &ch[i];
        if (!c->tx_empty && now >= c->tx_done) {
            c->tx_empty = true;
            c->tx_ip = true;
        }
        if (c->sb && c->fifo_n < 3 && now >= c->rx_next && now >= next_poll) {
            int b = serial_read(c->sb);
            if (b >= 0) {
                c->fifo[c->fifo_n++] = (u8)b;
                c->rx_next = now + char_cycles();
            }
        }
    }
    if (now >= next_poll) next_poll = now + 4 * LINE_CYCLES;
}

u8 scc_read(int ci, int data)
{
    chan_t *c = &ch[ci & 1];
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
    case 0: r = (c->fifo_n ? 1 : 0) | (c->tx_empty ? 4 : 0) | 0x08 | 0x20 | 0x40; break; /* DCD, CTS asserted */
    case 1: r = c->tx_empty ? 1 : 0; break;
    case 2: {
        r = wr2;
        if (!ci && (wr9 & 1)) {
            int code = vector_code();
            r = (wr9 & 0x10) ? (u8)((wr2 & ~0x70) | (code << 4)) : (u8)((wr2 & ~0x0E) | (code << 1));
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
    if (c->sb) serial_write(c->sb, v);
    c->tx_empty = false;
    c->tx_ip = false;
    c->tx_done = emu_now() + char_cycles();
}

void scc_write(int ci, int data, u8 v)
{
    chan_t *c = &ch[ci & 1];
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
    case 2: wr2 = v; break;
    case 9:
        wr9 = v & 0x3F;
        switch (v >> 6) {
        case 1: chan_reset(&ch[0]); break;
        case 2: chan_reset(&ch[1]); break;
        case 3: chan_reset(&ch[0]); chan_reset(&ch[1]); wr2 = 0; wr9 = 0xC0; break;
        }
        break;
    default:
        if (reg < 16) c->wr[reg] = v;
        break;
    }
}
