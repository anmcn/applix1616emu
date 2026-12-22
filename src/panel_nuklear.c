/* Settings panel with Nuklear (vendor/nuklear, panel.h). The layout comes
 * from the settings table (config.h): each live setting gets a widget chosen
 * by its value type, and changes go through live_set(), like the control
 * socket's. Power-on settings are listed, and Save writes them all as a
 * config file. Nothing here touches the emulated machine directly except the
 * reset request. */
#include <stdio.h>
#include <string.h>

#include <SDL.h>

#include "nk_config.h"
#include "nuklear.h"
#include "nuklear_sdl_renderer.h"

#include "config.h"
#include "emu.h"
#include "panel.h"

#define TITLE "Applix 1616 settings"
#define MAXSET 64
#define MAXWORDS 8
#define VALMAX 1024

static SDL_Window *win;
static SDL_Renderer *ren;
static struct nk_context *ctx;
static float ui; /* 1, or 2 on a large screen */
static char edit[MAXSET][VALMAX];           /* text being edited, per setting */
static const char *words[MAXSET][MAXWORDS]; /* CFG_ENUM choices, per setting */
static char wordbuf[MAXSET][128];
static int nwords[MAXSET];
static char save_name[VALMAX] = "default";
static char msg[400];
static struct { const cfg_setting *s; char val[VALMAX]; } pending; /* waiting for the SSDCC */
static bool recentre; /* put the panel back in the middle (it can be dragged) */

bool panel_init(SDL_Window *w, SDL_Renderer *r)
{
    win = w;
    ren = r;
    ctx = nk_sdl_init(w, r);
    if (!ctx) return false;
    int oh = 0;
    SDL_GetRendererOutputSize(r, NULL, &oh);
    ui = oh >= 1400 ? 2 : 1;
    struct nk_font_atlas *atlas;
    nk_sdl_font_stash_begin(&atlas);
    struct nk_font *font = nk_font_atlas_add_default(atlas, 13 * ui, NULL);
    nk_sdl_font_stash_end();
    if (!font) return false;
    nk_style_set_font(ctx, &font->handle);

    size_t n;
    const cfg_setting *t = config_settings(&n);
    for (size_t i = 0; i < n && i < MAXSET; i++) {
        if (t[i].type != CFG_ENUM) continue;
        snprintf(wordbuf[i], sizeof wordbuf[i], "%s", t[i].values);
        for (char *p = wordbuf[i]; p && nwords[i] < MAXWORDS;) {
            words[i][nwords[i]++] = p;
            p = strchr(p, '|');
            if (p) *p++ = 0;
        }
    }
    return true;
}

void panel_open(void)
{
    size_t n;
    const cfg_setting *t = config_settings(&n);
    for (size_t i = 0; i < n && i < MAXSET; i++) config_format(&g_cfg, &t[i], edit[i], VALMAX);
    msg[0] = 0;
    /* The panel may have been hidden between a button's press and release (the
     * close button acts on the press), and saw no input while hidden: let go
     * of the buttons, or the next mouse move would drag the panel. */
    nk_input_begin(ctx);
    for (int b = 0; b < NK_BUTTON_MAX; b++)
        nk_input_button(ctx, (enum nk_buttons)b, (int)ctx->input.mouse.pos.x, (int)ctx->input.mouse.pos.y, 0);
    nk_input_end(ctx);
    nk_window_show(ctx, TITLE, NK_SHOWN);
    recentre = true;
}

void panel_input_begin(void) { nk_input_begin(ctx); }

/* gui.c keeps a 640 x 480 logical size for the screen; the panel is drawn in
 * output pixels so its text stays sharp, so mouse positions are converted. */
void panel_event(SDL_Event *e)
{
    SDL_Event c = *e;
    int x, y;
    if (c.type == SDL_MOUSEMOTION) {
        SDL_RenderLogicalToWindow(ren, (float)c.motion.x, (float)c.motion.y, &x, &y);
        c.motion.x = x, c.motion.y = y;
    } else if (c.type == SDL_MOUSEBUTTONDOWN || c.type == SDL_MOUSEBUTTONUP) {
        SDL_RenderLogicalToWindow(ren, (float)c.button.x, (float)c.button.y, &x, &y);
        c.button.x = x, c.button.y = y;
    }
    /* The backend reads Ctrl from SDL_GetModState(), which is the state after
     * the whole frame's events; a quick Ctrl+A would arrive without Ctrl. */
    SDL_Keymod mod = SDL_GetModState();
    if (c.type == SDL_KEYDOWN || c.type == SDL_KEYUP) SDL_SetModState((SDL_Keymod)c.key.keysym.mod);
    nk_sdl_handle_event(&c);
    SDL_SetModState(mod);
}

static void apply(const cfg_setting *s, const char *val)
{
    char m[300];
    live_result r = live_set(s->key, val, m, sizeof m);
    if (r == LIVE_WAIT) {
        pending.s = s;
        snprintf(pending.val, sizeof pending.val, "%s", val);
        snprintf(msg, sizeof msg, "%s: waiting for the disk controller", s->key);
        return;
    }
    snprintf(msg, sizeof msg, "%s%s", r == LIVE_DONE ? "" : "error: ", m);
}

static void tooltip(const cfg_setting *s)
{
    if (!nk_widget_is_hovered(ctx)) return;
    char t[200];
    snprintf(t, sizeof t, "%.*s", (int)strcspn(s->help, "\n"), s->help);
    nk_tooltip(ctx, t);
}

static void live_row(const cfg_setting *t, size_t i)
{
    const cfg_setting *s = &t[i];
    float h = 22 * ui;
    if (s->type == CFG_ENUM) {
        nk_layout_row_template_begin(ctx, h);
        nk_layout_row_template_push_static(ctx, 80 * ui);
        nk_layout_row_template_push_static(ctx, 120 * ui);
        nk_layout_row_template_end(ctx);
        tooltip(s);
        nk_label(ctx, s->key, NK_TEXT_LEFT);
        int cur = *(int *)((char *)&g_cfg + s->off);
        int sel = nk_combo(ctx, words[i], nwords[i], cur < 0 ? 0 : cur, (int)h, nk_vec2(120 * ui, 4 * h + 8));
        if (sel != cur) apply(s, words[i][sel]);
        return;
    }
    /* A path or device spec: edit it, then Apply (or Return); Eject or Unplug as a second button. */
    const char *off = s->type == CFG_PATH ? "Eject" : s->type == CFG_DEVICE ? "Unplug" : NULL;
    nk_layout_row_template_begin(ctx, h);
    nk_layout_row_template_push_static(ctx, 80 * ui);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_push_static(ctx, 60 * ui);
    if (off) nk_layout_row_template_push_static(ctx, 60 * ui);
    nk_layout_row_template_end(ctx);
    tooltip(s);
    nk_label(ctx, s->key, NK_TEXT_LEFT);
    nk_flags f = nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD | NK_EDIT_SIG_ENTER, edit[i], VALMAX,
                                                nk_filter_default);
    if (nk_button_label(ctx, "Apply") || (f & NK_EDIT_COMMITED)) apply(s, edit[i]);
    if (off && nk_button_label(ctx, off)) {
        apply(s, s->type == CFG_PATH ? "empty" : "unplugged");
        config_format(&g_cfg, s, edit[i], VALMAX);
    }
}

bool panel_draw(void)
{
    nk_input_end(ctx);
    if (pending.s) {
        const cfg_setting *s = pending.s;
        pending.s = NULL;
        apply(s, pending.val);
    }
    int lw, lh, ow, oh;
    SDL_RenderGetLogicalSize(ren, &lw, &lh);
    SDL_RenderSetLogicalSize(ren, 0, 0); /* draw in output pixels */
    SDL_GetRendererOutputSize(ren, &ow, &oh);
    float pw = 600 * ui, ph = 440 * ui;
    if (pw > ow - 20) pw = (float)ow - 20;
    if (ph > oh - 20) ph = (float)oh - 20;
    float h = 22 * ui;
    size_t n;
    const cfg_setting *t = config_settings(&n);
    if (recentre) {
        nk_window_set_bounds(ctx, TITLE, nk_rect((ow - pw) / 2, (oh - ph) / 2, pw, ph));
        recentre = false;
    }

    if (nk_begin(ctx, TITLE, nk_rect((ow - pw) / 2, (oh - ph) / 2, pw, ph),
                 NK_WINDOW_BORDER | NK_WINDOW_MOVABLE | NK_WINDOW_TITLE | NK_WINDOW_CLOSABLE)) {
        nk_layout_row_dynamic(ctx, h, 3);
        if (nk_button_label(ctx, "Reset")) { emu_request_reset(false); snprintf(msg, sizeof msg, "warm reset"); }
        if (nk_button_label(ctx, "Power cycle")) { emu_request_reset(true); snprintf(msg, sizeof msg, "power cycle"); }
        nk_label(ctx, "Ctrl+Shift+F9 closes", NK_TEXT_RIGHT);

        for (int g = 0; g < CFG_NGROUPS; g++) {
            bool any = false;
            for (size_t i = 0; i < n && i < MAXSET; i++) {
                if (t[i].group != g || !(t[i].flags & CFG_LIVE)) continue;
                if (!any) {
                    nk_layout_row_dynamic(ctx, h, 1);
                    nk_label_colored(ctx, config_group_name(g), NK_TEXT_LEFT, nk_rgb(160, 200, 255));
                    any = true;
                }
                live_row(t, i);
            }
        }

        if (nk_tree_push(ctx, NK_TREE_TAB, "Power-on settings (saved; used at the next start)", NK_MINIMIZED)) {
            for (size_t i = 0; i < n && i < MAXSET; i++) {
                const cfg_setting *s = &t[i];
                if (s->flags & CFG_LIVE) continue;
                char v[VALMAX];
                config_format(&g_cfg, s, v, sizeof v);
                if ((s->flags & CFG_NOCLI) && !*v) continue; /* the SCSI IDs with no drive */
                nk_layout_row_template_begin(ctx, h * 0.8f);
                nk_layout_row_template_push_static(ctx, 120 * ui);
                nk_layout_row_template_push_dynamic(ctx);
                nk_layout_row_template_end(ctx);
                tooltip(s);
                nk_label(ctx, s->key, NK_TEXT_LEFT);
                nk_label(ctx, *v ? v : "-", NK_TEXT_LEFT);
            }
            nk_tree_pop(ctx);
        }

        nk_layout_row_template_begin(ctx, h);
        nk_layout_row_template_push_static(ctx, 80 * ui);
        nk_layout_row_template_push_dynamic(ctx);
        nk_layout_row_template_push_static(ctx, 60 * ui);
        nk_layout_row_template_end(ctx);
        nk_label(ctx, "save as", NK_TEXT_LEFT);
        nk_flags f = nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD | NK_EDIT_SIG_ENTER, save_name, VALMAX,
                                                    nk_filter_default);
        if (nk_button_label(ctx, "Save") || (f & NK_EDIT_COMMITED)) {
            char buf[VALMAX + 64], err[300];
            const char *p = config_path(save_name, buf, sizeof buf);
            if (config_save(&g_cfg, p, err, sizeof err)) snprintf(msg, sizeof msg, "saved %.300s", p);
            else snprintf(msg, sizeof msg, "error: %s", err);
        }
        nk_layout_row_dynamic(ctx, h, 1);
        nk_label(ctx, msg, NK_TEXT_LEFT);
    }
    nk_end(ctx);
    bool shown = !nk_window_is_hidden(ctx, TITLE);
    nk_sdl_render(NK_ANTI_ALIASING_ON);
    SDL_RenderSetLogicalSize(ren, lw, lh);
    return shown;
}

void panel_shutdown(void)
{
    if (ctx) nk_sdl_shutdown();
    ctx = NULL;
}
