/* SDL2 window and keyboard. Host keys are mapped to IBM XT (set 1) scan codes,
 * which the VIA shift register path in via6522.c delivers to 1616/OS. */
#include <stdio.h>
#include <stdlib.h>

#include <SDL.h>

#include "config.h"
#include "emu.h"
#include "panel.h"

#define VW 640
#define VH 480 /* the monitor is 4:3 whatever the pixel mode */
#define LEDH 20 /* height of the LED band (--leds) above the picture */

void ledband_draw(SDL_Renderer *r, int w, int h, int settings_button);
void ledband_gear_rect(int w, int h, SDL_Rect *rc);
static int band;      /* LEDH with --leds, else 0 */
static bool gear_hot; /* the pointer is over the band's settings button */

static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static SDL_Texture *crt_tex; /* CRT_W x CRT_H, scaled with linear filtering */
static u32 *crt_px;
static bool crt_shown;      /* crt_tex holds the current picture */
static u32 *pixels;
static int want_reset; /* 1 = warm (F11), 2 = power cycle (Ctrl+Shift+F11) */
static bool grabbed;   /* the host mouse drives the serial mouse */
static bool panel_ok;    /* a settings panel is built in and was started */
static bool panel_shown; /* it has the input */
static bool held[128];   /* XT keys the 1616 has been told are down */

/* Capture the host mouse for the serial mouse, or release it. */
static void set_grab(bool on)
{
    grabbed = on;
    SDL_SetRelativeMouseMode(on ? SDL_TRUE : SDL_FALSE);
    if (!on) mouse_set_buttons(0);
    SDL_SetWindowTitle(win, on ? "Applix 1616 (mouse captured: Ctrl+Shift+F10 releases it)" : "Applix 1616");
}

static void mouse_button(const SDL_MouseButtonEvent *m)
{
    if (!mouse_attached()) return;
    if (!grabbed) {
        if (m->state == SDL_PRESSED) set_grab(true); /* this click only captures the mouse */
        return;
    }
    int bit = m->button == SDL_BUTTON_LEFT ? 1 : m->button == SDL_BUTTON_MIDDLE ? 2 : m->button == SDL_BUTTON_RIGHT ? 4 : 0;
    int b = mouse_buttons();
    mouse_set_buttons(m->state == SDL_PRESSED ? b | bit : b & ~bit);
}
static bool want_shot;

enum { MAXW = 2048, MAXH = 1024 }; /* MGR modes reach 1440 wide and 512 high */

/* XT set 1 make codes indexed by SDL scancode; 0 = unmapped */
static const u8 xt[SDL_NUM_SCANCODES > 512 ? 512 : SDL_NUM_SCANCODES] = {
    [SDL_SCANCODE_A] = 0x1E, [SDL_SCANCODE_B] = 0x30, [SDL_SCANCODE_C] = 0x2E, [SDL_SCANCODE_D] = 0x20,
    [SDL_SCANCODE_E] = 0x12, [SDL_SCANCODE_F] = 0x21, [SDL_SCANCODE_G] = 0x22, [SDL_SCANCODE_H] = 0x23,
    [SDL_SCANCODE_I] = 0x17, [SDL_SCANCODE_J] = 0x24, [SDL_SCANCODE_K] = 0x25, [SDL_SCANCODE_L] = 0x26,
    [SDL_SCANCODE_M] = 0x32, [SDL_SCANCODE_N] = 0x31, [SDL_SCANCODE_O] = 0x18, [SDL_SCANCODE_P] = 0x19,
    [SDL_SCANCODE_Q] = 0x10, [SDL_SCANCODE_R] = 0x13, [SDL_SCANCODE_S] = 0x1F, [SDL_SCANCODE_T] = 0x14,
    [SDL_SCANCODE_U] = 0x16, [SDL_SCANCODE_V] = 0x2F, [SDL_SCANCODE_W] = 0x11, [SDL_SCANCODE_X] = 0x2D,
    [SDL_SCANCODE_Y] = 0x15, [SDL_SCANCODE_Z] = 0x2C,
    [SDL_SCANCODE_1] = 0x02, [SDL_SCANCODE_2] = 0x03, [SDL_SCANCODE_3] = 0x04, [SDL_SCANCODE_4] = 0x05,
    [SDL_SCANCODE_5] = 0x06, [SDL_SCANCODE_6] = 0x07, [SDL_SCANCODE_7] = 0x08, [SDL_SCANCODE_8] = 0x09,
    [SDL_SCANCODE_9] = 0x0A, [SDL_SCANCODE_0] = 0x0B,
    [SDL_SCANCODE_RETURN] = 0x1C, [SDL_SCANCODE_ESCAPE] = 0x01, [SDL_SCANCODE_BACKSPACE] = 0x0E,
    [SDL_SCANCODE_TAB] = 0x0F, [SDL_SCANCODE_SPACE] = 0x39, [SDL_SCANCODE_MINUS] = 0x0C,
    [SDL_SCANCODE_EQUALS] = 0x0D, [SDL_SCANCODE_LEFTBRACKET] = 0x1A, [SDL_SCANCODE_RIGHTBRACKET] = 0x1B,
    [SDL_SCANCODE_BACKSLASH] = 0x2B, [SDL_SCANCODE_SEMICOLON] = 0x27, [SDL_SCANCODE_APOSTROPHE] = 0x28,
    [SDL_SCANCODE_GRAVE] = 0x29, [SDL_SCANCODE_COMMA] = 0x33, [SDL_SCANCODE_PERIOD] = 0x34,
    [SDL_SCANCODE_SLASH] = 0x35, [SDL_SCANCODE_CAPSLOCK] = 0x3A,
    [SDL_SCANCODE_F1] = 0x3B, [SDL_SCANCODE_F2] = 0x3C, [SDL_SCANCODE_F3] = 0x3D, [SDL_SCANCODE_F4] = 0x3E,
    [SDL_SCANCODE_F5] = 0x3F, [SDL_SCANCODE_F6] = 0x40, [SDL_SCANCODE_F7] = 0x41, [SDL_SCANCODE_F8] = 0x42,
    [SDL_SCANCODE_F9] = 0x43, [SDL_SCANCODE_F10] = 0x44,
    [SDL_SCANCODE_NUMLOCKCLEAR] = 0x45, [SDL_SCANCODE_SCROLLLOCK] = 0x46,
    [SDL_SCANCODE_HOME] = 0x47, [SDL_SCANCODE_UP] = 0x48, [SDL_SCANCODE_PAGEUP] = 0x49,
    [SDL_SCANCODE_LEFT] = 0x4B, [SDL_SCANCODE_RIGHT] = 0x4D, [SDL_SCANCODE_END] = 0x4F,
    [SDL_SCANCODE_DOWN] = 0x50, [SDL_SCANCODE_PAGEDOWN] = 0x51, [SDL_SCANCODE_INSERT] = 0x52,
    [SDL_SCANCODE_DELETE] = 0x53,
    [SDL_SCANCODE_KP_MULTIPLY] = 0x37, [SDL_SCANCODE_KP_MINUS] = 0x4A, [SDL_SCANCODE_KP_PLUS] = 0x4E,
    [SDL_SCANCODE_KP_ENTER] = 0x1C, [SDL_SCANCODE_KP_PERIOD] = 0x53,
    [SDL_SCANCODE_KP_7] = 0x47, [SDL_SCANCODE_KP_8] = 0x48, [SDL_SCANCODE_KP_9] = 0x49,
    [SDL_SCANCODE_KP_4] = 0x4B, [SDL_SCANCODE_KP_5] = 0x4C, [SDL_SCANCODE_KP_6] = 0x4D,
    [SDL_SCANCODE_KP_1] = 0x4F, [SDL_SCANCODE_KP_2] = 0x50, [SDL_SCANCODE_KP_3] = 0x51,
    [SDL_SCANCODE_KP_0] = 0x52,
    [SDL_SCANCODE_LCTRL] = 0x1D, [SDL_SCANCODE_RCTRL] = 0x1D, [SDL_SCANCODE_LSHIFT] = 0x2A,
    [SDL_SCANCODE_RSHIFT] = 0x36, [SDL_SCANCODE_LALT] = 0x38, [SDL_SCANCODE_RALT] = 0x38,
};

bool gui_init(void)
{
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL: %s (running without a window)\n", SDL_GetError());
        return false;
    }
    band = g_cfg.leds ? LEDH : 0;
    win = SDL_CreateWindow("Applix 1616", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, VW * 3 / 2,
                           (VH + band) * 3 / 2, SDL_WINDOW_RESIZABLE);
    ren = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC) : NULL;
    if (win && !ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) {
        fprintf(stderr, "SDL: %s (running without a window)\n", SDL_GetError());
        return false;
    }
    SDL_RenderSetLogicalSize(ren, VW, VH + band);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, MAXW, MAXH);
    pixels = calloc(MAXW * MAXH, sizeof *pixels);
    crt_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, CRT_W, CRT_H);
    if (crt_tex) SDL_SetTextureScaleMode(crt_tex, SDL_ScaleModeLinear);
    crt_px = calloc(CRT_W * CRT_H, sizeof *crt_px);
    if (!crt_tex || !crt_px) g_crt = false;
    panel_ok = g_cfg.panel && panel_init(win, ren);
    return tex && pixels;
}

/* Show or hide the settings panel. While it is shown the 1616 gets no input,
 * so the keys it holds down are released first and the mouse is let go. */
bool gui_panel(bool show)
{
    if (!panel_ok) return false;
    if (show && !panel_shown) {
        if (grabbed) set_grab(false);
        for (int c = 0; c < 128; c++)
            if (held[c]) { via_key_push((u8)(c | 0x80)); held[c] = false; }
        panel_open();
    }
    panel_shown = show;
    return true;
}

static void key_event(const SDL_KeyboardEvent *k)
{
    bool ctrl_shift = (k->keysym.mod & KMOD_CTRL) && (k->keysym.mod & KMOD_SHIFT);
    if (k->keysym.scancode == SDL_SCANCODE_F9 && ctrl_shift) { /* settings panel; not passed on */
        if (k->state == SDL_PRESSED && !k->repeat) gui_panel(!panel_shown);
        return;
    }
    if (panel_shown) return;
    if (k->keysym.scancode == SDL_SCANCODE_F10 && ctrl_shift) { /* release the mouse; not passed on */
        if (k->state == SDL_PRESSED && grabbed) set_grab(false);
        return;
    }
    if (k->state == SDL_PRESSED && !k->repeat) {
        if (k->keysym.scancode == SDL_SCANCODE_F11) {
            bool cold = (k->keysym.mod & KMOD_CTRL) && (k->keysym.mod & KMOD_SHIFT);
            want_reset = cold ? 2 : 1;
            return;
        }
        if (k->keysym.scancode == SDL_SCANCODE_F12) {
            if ((k->keysym.mod & KMOD_CTRL) && (k->keysym.mod & KMOD_SHIFT)) {
                /* cycle the CRT look: sharp, soft, off, sharp */
                char msg[100];
                live_set("crt-blur", !g_crt ? "sharp" : g_crt_blur == 1 ? "soft" : "off", msg, sizeof msg);
            } else
                want_shot = true;
            return;
        }
    }
    if (k->keysym.scancode == SDL_SCANCODE_F11 || k->keysym.scancode == SDL_SCANCODE_F12) return;
    u8 c = (size_t)k->keysym.scancode < sizeof xt ? xt[k->keysym.scancode] : 0;
    if (!c) return;
    held[c & 0x7F] = k->state == SDL_PRESSED;
    via_key_push(k->state == SDL_PRESSED ? c : (u8)(c | 0x80));
}

/* Pump events and draw one frame. Returns false when the window is closed. */
bool gui_frame(int *reset_req, bool *shot_req)
{
    SDL_Event e;
    bool panel_input = panel_shown;
    if (panel_input) panel_input_begin();
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) return false;
        if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) key_event(&e.key); /* Ctrl+Shift+F9 still toggles */
        if (panel_shown) {
            if (panel_input) panel_event(&e);
            continue;
        }
        if (band && panel_ok && !grabbed && (e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEBUTTONDOWN)) {
            /* The band's settings button: a click opens the panel instead of capturing the mouse.
             * SDL gives the pointer in logical coordinates (SDL_RenderSetLogicalSize). */
            int px = e.type == SDL_MOUSEMOTION ? e.motion.x : e.button.x;
            int py = e.type == SDL_MOUSEMOTION ? e.motion.y : e.button.y;
            SDL_Rect g;
            ledband_gear_rect(VW, band, &g);
            gear_hot = px >= g.x && px < g.x + g.w && py >= g.y && py < g.y + g.h;
            if (gear_hot && e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
                gui_panel(true);
                gear_hot = false;
                continue;
            }
        }
        if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) mouse_button(&e.button);
        else if (e.type == SDL_MOUSEMOTION && grabbed) mouse_move(e.motion.xrel, e.motion.yrel);
        else if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_FOCUS_LOST && grabbed) set_grab(false);
        else if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_LEAVE) gear_hot = false;
    }
    *reset_req = want_reset;
    *shot_req = want_shot;
    want_reset = 0;
    want_shot = false;

    int w, h;
    u32 border = video_border_rgb();
    bool drawn = video_render(pixels, MAXW, MAXH, &w, &h) == 0;
    if (drawn && g_crt) {
        /* The CRT picture includes the border and fills the 4:3 screen. */
        if (crt_render(pixels, MAXW, w, h, border, crt_px, !crt_shown)) SDL_UpdateTexture(crt_tex, NULL, crt_px, CRT_W * 4);
        crt_shown = true;
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        SDL_Rect pic = { 0, band, VW, VH };
        SDL_RenderCopy(ren, crt_tex, NULL, &pic);
        if (band) ledband_draw(ren, VW, band, panel_ok ? 1 + gear_hot : 0);
        if (panel_shown && !panel_draw()) panel_shown = false;
        SDL_RenderPresent(ren);
    } else if (drawn) {
        SDL_UpdateTexture(tex, NULL, pixels, MAXW * 4);
        SDL_SetRenderDrawColor(ren, (Uint8)(border >> 16), (Uint8)(border >> 8), (Uint8)border, 255);
        SDL_RenderClear(ren);
        SDL_Rect src = { 0, 0, w, h };
        SDL_Rect dst = { 16, band + 12, VW - 32, VH - 24 }; /* small border all round */
        SDL_RenderCopy(ren, tex, &src, &dst);
        if (band) ledband_draw(ren, VW, band, panel_ok ? 1 + gear_hot : 0);
        if (panel_shown && !panel_draw()) panel_shown = false;
        SDL_RenderPresent(ren);
    }
    return true;
}

/* The CRT setting changed (live_set): redraw, and drop the look if the window has no CRT textures. */
void gui_display_changed(void)
{
    crt_shown = false;
    if (win && (!crt_tex || !crt_px)) g_crt = false;
}

void gui_shutdown(void)
{
    if (panel_ok) panel_shutdown();
    if (crt_tex) SDL_DestroyTexture(crt_tex);
    free(crt_px);
    if (tex) SDL_DestroyTexture(tex);
    if (ren) SDL_DestroyRenderer(ren);
    if (win) SDL_DestroyWindow(win);
    free(pixels);
    SDL_Quit();
}
