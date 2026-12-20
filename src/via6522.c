/* 6522 VIA as wired on the 1616 (hardware manual, "Versatile interface adaptor").
 *
 * Port A is internal: PA7 CLRKBL, PA6 KBRES, PA5 CLRCASIRQ, PA4 ECASRIRQ,
 * PA3 EN640, PA2 ECASWIRQ, PA1 CENTSTB, PA0 CENTBUSY.
 * CA2 = vertical sync (CA1 = printer acknowledge). CB1/CB2 = XT keyboard clock and data, which the
 * emulator replaces with a direct load of the shift register.
 * Timers count the E clock (CPU clock / 10).
 */
#include <string.h>

#include "emu.h"

enum { ORB, ORA, DDRB, DDRA, T1CL, T1CH, T1LL, T1LH, T2CL, T2CH, SR, ACR, PCR, IFR, IER, ORA_NH };
enum { I_CA2 = 1, I_CA1 = 2, I_SR = 4, I_CB2 = 8, I_CB1 = 16, I_T2 = 32, I_T1 = 64 };

static struct {
    u8 orb, ora, ddrb, ddra, sr, acr, pcr, ifr, ier;
    int t1c;     /* counter, signed so underflow is visible */
    u16 t1l;
    bool t1armed;
    int t2c;
    u16 t2l;     /* low byte latch */
    bool t2armed;
    u64 last_e;  /* E cycles already applied */
    bool ca2;
    bool pb7;      /* timer 1 square wave output */
    bool casirq;   /* flip-flop U49: clocked by PB7, cleared by PA2 high */
    u8 kq[16];   /* keyboard scan codes waiting for the shift register */
    int kq_n;
} v;

void via_reset(void)
{
    u64 e = emu_now() / E_DIVIDER;
    memset(&v, 0, sizeof v);
    v.last_e = e;
    v.t1c = v.t2c = 0xFFFF;
}

static void update_irq_flag(void) { /* IFR bit 7 is derived */ }

bool via_casirq(void) { return v.casirq; }

bool via_irq(void) { (void)update_irq_flag; return (v.ifr & v.ier & 0x7F) != 0; }

static void deliver_key(void)
{
    /* Shift register in "shift in under external clock" mode. */
    if (v.kq_n && !(v.ifr & I_SR) && (v.acr & 0x1C) == 0x0C) {
        v.sr = v.kq[0];
        memmove(v.kq, v.kq + 1, --v.kq_n);
        v.ifr |= I_SR;
    }
}

/* The keyboard sends each code least significant bit first and the shift
 * register fills from the other end, so software sees the bit-reversed code
 * (kbdriver.c undoes this with revbyte()). */
static u8 reverse8(u8 b)
{
    b = (u8)((b & 0xF0) >> 4 | (b & 0x0F) << 4);
    b = (u8)((b & 0xCC) >> 2 | (b & 0x33) << 2);
    return (u8)((b & 0xAA) >> 1 | (b & 0x55) << 1);
}

void via_key_push(u8 sc)
{
    if (v.kq_n < (int)sizeof v.kq) v.kq[v.kq_n++] = reverse8(sc);
    deliver_key();
}

int via_key_queued(void) { return v.kq_n; }

void via_set_ca2(bool level)
{
    if (level == v.ca2) return;
    v.ca2 = level;
    /* PCR bits 3-1 = 0xx: input; bit 1: 0 = negative edge, 1 = positive edge */
    if (!(v.pcr & 0x08) && ((v.pcr >> 1) & 1) == (level ? 1 : 0)) v.ifr |= I_CA2;
}

void via_advance(u64 now)
{
    u64 e = now / E_DIVIDER;
    if (e <= v.last_e) return;
    u64 n = e - v.last_e;
    v.last_e = e;

    /* Timer 1 */
    long c = (long)v.t1c - (long)n;
    if (c >= 0) {
        v.t1c = (int)c;
    } else if (v.acr & 0x40) { /* free run */
        long period = (long)v.t1l + 2;
        long k = ((-c - 1) / period) + 1; /* timeouts in this interval */
        v.t1c = (int)(c + k * period);
        v.ifr |= I_T1;
        if (v.acr & 0x80) { /* PB7 toggles at each timeout; its rising edge clocks U49 */
            long rising = (k + (v.pb7 ? 0 : 1)) / 2;
            v.pb7 = (k & 1) ? !v.pb7 : v.pb7;
            /* /ECASWIRQ is PA2 driven low */
            if (rising > 0 && (v.ddra & 4) && !(v.ora & 4)) v.casirq = true;
        }
    } else { /* one shot */
        if (v.t1armed) { v.ifr |= I_T1; v.t1armed = false; }
        v.t1c = (int)(c & 0xFFFF);
    }

    /* Timer 2: one shot, counts E clock (pulse counting on PB6 is not supported) */
    c = (long)v.t2c - (long)n;
    if (c >= 0) {
        v.t2c = (int)c;
    } else {
        if (v.t2armed) { v.ifr |= I_T2; v.t2armed = false; }
        v.t2c = (int)(c & 0xFFFF);
    }
}

u8 via_pra_out(void) { return v.ora; }
bool via_mode640(void) { return (v.ora & v.ddra & 0x08) != 0; }

u8 via_read(int reg)
{
    via_advance(emu_now());
    u8 r = 0;
    switch (reg) {
    case ORB: r = (v.orb & v.ddrb) | (0xFF & ~v.ddrb); break;
    case ORA:
    case ORA_NH: r = (v.ora & v.ddra) | (0xFE & ~v.ddra); break; /* PA0: printer not busy */
    case DDRB: r = v.ddrb; break;
    case DDRA: r = v.ddra; break;
    case T1CL: v.ifr &= ~I_T1; r = (u8)(v.t1c & 0xFF); break;
    case T1CH: r = (u8)((v.t1c >> 8) & 0xFF); break;
    case T1LL: r = (u8)(v.t1l & 0xFF); break;
    case T1LH: r = (u8)(v.t1l >> 8); break;
    case T2CL: v.ifr &= ~I_T2; r = (u8)(v.t2c & 0xFF); break;
    case T2CH: r = (u8)((v.t2c >> 8) & 0xFF); break;
    case SR: r = v.sr; v.ifr &= ~I_SR; deliver_key(); break;
    case ACR: r = v.acr; break;
    case PCR: r = v.pcr; break;
    case IFR: r = v.ifr | (via_irq() ? 0x80 : 0); break;
    case IER: r = v.ier | 0x80; break;
    }
    if (g_log_io) emu_log("VIA r %x = %02x", reg, r);
    return r;
}

void via_write(int reg, u8 d)
{
    via_advance(emu_now());
    if (g_log_io) emu_log("VIA w %x <- %02x", reg, d);
    switch (reg) {
    case ORB: v.orb = d; break;
    case ORA:
    case ORA_NH: {
        u8 old = v.ora;
        v.ora = d;
        /* Releasing PA6 (KBRES) resets the keyboard, which answers 0xAA (self test passed) */
        if ((v.ddra & 0x40) && !(old & 0x40) && (d & 0x40)) via_key_push(0xAA);
        /* PA2 (/ECASWIRQ) high holds the cassette write interrupt flip-flop cleared */
        if ((v.ddra & 4) && (d & 4)) v.casirq = false;
        break;
    }
    case DDRB: v.ddrb = d; break;
    case DDRA: v.ddra = d; break;
    case T1CL:
    case T1LL: v.t1l = (v.t1l & 0xFF00) | d; break;
    case T1CH:
        v.t1l = (v.t1l & 0x00FF) | (d << 8);
        v.t1c = v.t1l;
        v.t1armed = true;
        v.pb7 = false; /* PB7 goes low when timer 1 is started */
        v.ifr &= ~I_T1;
        break;
    case T1LH:
        v.t1l = (v.t1l & 0x00FF) | (d << 8);
        v.ifr &= ~I_T1;
        break;
    case T2CL: v.t2l = d; break;
    case T2CH:
        v.t2c = (d << 8) | v.t2l;
        v.t2armed = true;
        v.ifr &= ~I_T2;
        break;
    case SR: v.sr = d; v.ifr &= ~I_SR; break;
    case ACR: v.acr = d; deliver_key(); break;
    case PCR: v.pcr = d; break;
    case IFR: v.ifr &= ~(d & 0x7F); break;
    case IER:
        if (d & 0x80) v.ier |= d & 0x7F; else v.ier &= ~(d & 0x7F);
        break;
    }
}
