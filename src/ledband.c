/* The LED band across the top of the window (--leds): square red LEDs in black
 * bezels with a small label beside each, on a dark panel. The state comes from
 * leds.c. The band is part of the window only; screen dumps do not include it. */
#include <SDL.h>
#include <string.h>

#include "emu.h"

#define LABEL_GAP 14 /* between one label and the next LED */

/* The letters and digits the labels use, 5 x 7, one byte per row. */
static const char glyph_chars[] = "CDEFHLPRSW01";
static const u8 glyphs[sizeof glyph_chars - 1][7] = {
    {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}, /* C */
    {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E}, /* D */
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}, /* E */
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}, /* F */
    {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, /* H */
    {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}, /* L */
    {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}, /* P */
    {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}, /* R */
    {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}, /* S */
    {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}, /* W */
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, /* 0 */
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}, /* 1 */
};

static const char *const labels[NLEDS] = {"PWR", "LED1", "SSDCC", "F0", "F1", "HD"};

static int text_width(const char *s) { return (int)strlen(s) * 6 - 1; }

static void text(SDL_Renderer *r, int x, int y, const char *s)
{
    SDL_SetRenderDrawColor(r, 0xB0, 0xB0, 0xB0, 255);
    for (; *s; s++, x += 6) {
        const char *p = strchr(glyph_chars, *s);
        if (!p || !*p) continue;
        const u8 *g = glyphs[p - glyph_chars];
        for (int row = 0; row < 7; row++)
            for (int col = 0; col < 5; col++)
                if (g[row] & (0x10 >> col)) SDL_RenderDrawPoint(r, x + col, y + row);
    }
}

/* A 12 x 12 black bezel round an 8 x 8 red LED; level 0 is dark red. */
static void led(SDL_Renderer *r, int x, int y, float level)
{
    SDL_Rect bezel = {x, y, 12, 12}, lens = {x + 2, y + 2, 8, 8};
    SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
    SDL_RenderFillRect(r, &bezel);
    SDL_SetRenderDrawColor(r, (Uint8)(0x3C + level * (0xFF - 0x3C)), (Uint8)(0x08 + level * 0x28),
                           (Uint8)(0x08 + level * 0x28), 255);
    SDL_RenderFillRect(r, &lens);
    if (level > 0.5f) { /* a glint */
        SDL_SetRenderDrawColor(r, 0xFF, 0xA0, 0xA0, 255);
        SDL_RenderDrawPoint(r, x + 3, y + 3);
    }
}

/* The settings button: a gear at the right end of the band, 12 x 12. */
void ledband_gear_rect(int w, int h, SDL_Rect *rc)
{
    *rc = (SDL_Rect){w - 20, (h - 12) / 2, 12, 12};
}

static void gear(SDL_Renderer *r, int w, int h, bool hot)
{
    SDL_Rect rc;
    ledband_gear_rect(w, h, &rc);
    if (hot) { /* the button under the pointer */
        SDL_SetRenderDrawColor(r, 0x48, 0x48, 0x4C, 255);
        SDL_RenderFillRect(r, &rc);
    }
    SDL_SetRenderDrawColor(r, hot ? 0xFF : 0xB0, hot ? 0xFF : 0xB0, hot ? 0xFF : 0xB0, 255);
    for (int dy = -5; dy <= 5; dy++)
        for (int dx = -5; dx <= 5; dx++) {
            int r2 = dx * dx + dy * dy, ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
            bool on = r2 <= 5 ? false : r2 <= 16 ? true : r2 > 32 ? false : (ax <= 1 || ay <= 1) ? true : ax == ay;
            if (on) SDL_RenderDrawPoint(r, rc.x + 6 + dx, rc.y + 6 + dy);
        }
}

/* Draw the band, h pixels high and w wide, with its top left at (0, 0). The
 * mains and test LEDs come first; the card's group follows when it is fitted.
 * With settings_button (0 none, 1 normal, 2 under the pointer) a gear that
 * opens the settings panel is drawn at the right. */
void ledband_draw(SDL_Renderer *r, int w, int h, int settings_button)
{
    SDL_Rect panel = {0, 0, w, h};
    SDL_SetRenderDrawColor(r, 0x26, 0x26, 0x28, 255);
    SDL_RenderFillRect(r, &panel);
    SDL_SetRenderDrawColor(r, 0x50, 0x50, 0x54, 255);
    SDL_RenderDrawLine(r, 0, h - 1, w - 1, h - 1);
    u64 now = emu_now();
    int x = 8, y = (h - 12) / 2;
    int slot = 16 + text_width("SSDCC") + LABEL_GAP; /* one pitch for every LED: the widest label's */
    for (int i = 0; i < NLEDS; i++) {
        float lv = led_level(i, now); /* every LED, so the hold keeps time */
        if (!led_fitted(i)) continue;
        led(r, x, y, lv);
        text(r, x + 16, (h - 7) / 2, labels[i]);
        x += slot;
    }
    if (settings_button) gear(r, w, h, settings_button == 2);
}
