/* The machine's LEDs, as the window's LED band shows them (--leds).
 *
 *   POWER   the 1616's LED2, always on.
 *   LED1    the 1616's "test indicator": bit 3 of the analogue multiplexer
 *           latch (U18, $600181), active low (ksrc hwdefs.h LEDBIT). The
 *           kernel lights it around every RAM disk block copy (rddriver.c),
 *           so it is the RAM disk's activity light, and while it reads a
 *           cassette (casio2.c); programs set it with system call 75; the
 *           self-tests that the DIP switches select flash it.
 *   SSDCC   the card's LED: bit 4 of its drive select latch, which is also
 *           motor on. Greyham's firmware flashes it in its crash loop. At the
 *           command level, which has no latch, it is lit while a block
 *           command runs.
 *   F0, F1  the floppy drives' own LEDs. The card does not drive them with
 *           /INUSE (Greysoft: the drives' IU jumper is unsupported), so they
 *           follow drive select, latch bits 2 and 3 (an inference from
 *           Greysoft's remark that a drive left selected keeps its LED on).
 *           At the command level, lit while a block command runs on that unit.
 *   HD      a SCSI drive's own LED, lit while a target holds BSY on the bus
 *           the memory board and the card share (ncr5380.c); at the command
 *           level, for a block command on a hard disk. Shown when a drive is
 *           attached. Nothing in the 1616 drives a drive's LED; it is the
 *           drive's own activity light.
 *
 * Each LED keeps the time it has been on since the last time it was sampled,
 * in 68000 cycles, so a flash faster than a frame shows as a dimmer light. A
 * light seen in a frame is held for two more frames (no fading), so a short
 * flash is not missed. Drawing is in ledband.c; the control socket's "leds"
 * verb reads the state without a window. */
#include "emu.h"

#include <math.h>
#include <string.h>

static const char *const names[NLEDS] = {"power", "led1", "ssdcc", "f0", "f1", "hd"};

static struct led {
    bool on;
    u64 since; /* the time the on-time below is counted up to */
    u64 until; /* a pulse's end (0 = on until set off) */
    u64 acc;   /* cycles on since the last sample */
    u64 mark;  /* the time of the last sample */
    u32 edges; /* off to on transitions, for tests */
    float shown; /* the level being displayed */
    int hold;    /* frames left to keep showing it after the LED goes dark */
} leds[NLEDS];

static void advance(struct led *l, u64 t)
{
    if (t <= l->since) return;
    if (l->on) {
        u64 end = t;
        if (l->until && l->until < end) end = l->until > l->since ? l->until : l->since;
        l->acc += end - l->since;
        if (l->until && l->until <= t) l->on = false, l->until = 0;
    }
    l->since = t;
}

void led_set(int led, bool on, u64 t)
{
    struct led *l = &leds[led];
    advance(l, t);
    if (on && !l->on) l->edges++;
    l->on = on;
    l->until = 0;
}

void led_pulse(int led, u64 t, u64 len)
{
    struct led *l = &leds[led];
    advance(l, t);
    if (l->on && !l->until) return; /* already on for good */
    if (!l->on) l->edges++;
    l->on = true;
    if (t + len > l->until) l->until = t + len;
}

/* Power on: LED2 lit, the others dark (the multiplexer latch's reset state is
 * set by bus_reset, which calls led_set for LED1). */
void led_reset(u64 now)
{
    memset(leds, 0, sizeof leds);
    for (int i = 0; i < NLEDS; i++) leds[i].since = leds[i].mark = now;
    led_set(LED_POWER, true, now);
}

bool led_fitted(int led)
{
    if (led == LED_HD) return ncr_any_drive();
    return led < LED_CARD || ssdcc_present();
}

const char *led_name(int led) { return names[led]; }
bool led_is_on(int led, u64 now)
{
    advance(&leds[led], now);
    return leds[led].on;
}
u32 led_edges(int led) { return leds[led].edges; }

/* Brightness 0 to 1 for the picture, once per frame: the fraction of the time
 * since the last call that the LED was on (lifted by a square root so that a
 * fast flicker shows), kept for two more frames once the LED has gone dark. */
float led_level(int led, u64 now)
{
    struct led *l = &leds[led];
    advance(l, now);
    u64 span = now > l->mark ? now - l->mark : 0;
    float v = span ? (float)l->acc / (float)span : l->on ? 1.0f : 0.0f;
    if (v > 1.0f) v = 1.0f;
    l->acc = 0;
    l->mark = now;
    if (v > 0) l->shown = v, l->hold = 2;
    else if (l->hold > 0) l->hold--;
    else l->shown = 0;
    return sqrtf(l->shown);
}
