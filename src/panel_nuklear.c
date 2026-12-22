/* Settings panel with Nuklear (vendor/nuklear, panel.h). The layout comes
 * from the settings table (config.h): each setting gets a widget chosen by
 * its value type, and changes go through live_set(), like the control
 * socket's: live settings change at once, power-on settings at the next
 * power cycle. Save writes them all as a config file. Nothing here touches the emulated machine directly except the
 * reset request. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>

#include "nk_config.h"
#include "nuklear.h"
#include "nuklear_sdl_renderer.h"

#include "config.h"
#include "emu.h"
#include "hostdir.h"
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
static const char *words[MAXSET][MAXWORDS]; /* CFG_ENUM and CFG_BOOL choices, per setting ("auto" first if allowed) */
static char wordbuf[MAXSET][128];
static int nwords[MAXSET];
static char save_name[VALMAX] = "default";
static char msg[400];
static struct { const cfg_setting *s; char val[VALMAX]; } pending; /* waiting for the SSDCC */
static bool recentre; /* put the panel back in the middle (it can be dragged) */
static int br_set = -1;    /* the setting a file is being chosen for, or -1 */
static char br_dir[VALMAX]; /* the directory shown */
#define BR_ENV "EMU1616_BROWSE_DIR" /* the last directory shown, kept across a power cycle's restart */
static hostdir_entry *br_e;
static int br_n;

static bool browse_cd(const char *dir)
{
    hostdir_entry *e;
    int n = hostdir_list(dir, &e);
    if (n < 0) { snprintf(msg, sizeof msg, "error: cannot list %.300s", dir); return false; }
    if (br_e) hostdir_free(br_e, br_n);
    br_e = e, br_n = n;
    snprintf(br_dir, sizeof br_dir, "%s", dir);
    setenv(BR_ENV, dir, 1);
    nk_group_set_scroll(ctx, "files", 0, 0);
    return true;
}

static void browse_open(int i)
{
    /* The directory last shown, for any setting; the first time, the one
     * hostdir_start() picks from the setting's value. */
    char d[VALMAX];
    const char *last = getenv(BR_ENV);
    hostdir_entry *e;
    int n = last && *last ? hostdir_list(last, &e) : -1;
    if (n >= 0) hostdir_free(e, n), snprintf(d, sizeof d, "%s", last);
    else hostdir_start(edit[i], d, sizeof d);
    if (browse_cd(d)) br_set = i, msg[0] = 0;
}

static void browse_close(void)
{
    if (br_e) hostdir_free(br_e, br_n);
    br_e = NULL, br_n = 0, br_set = -1;
}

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
        if (t[i].type != CFG_ENUM && t[i].type != CFG_BOOL) continue;
        snprintf(wordbuf[i], sizeof wordbuf[i], "%s%s", t[i].flags & CFG_AUTO ? "auto|" : "",
                 t[i].type == CFG_BOOL ? "off|on" : t[i].values);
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
    for (size_t i = 0; i < n && i < MAXSET; i++) config_format(&g_next, &t[i], edit[i], VALMAX);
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

static void row(const cfg_setting *t, size_t i)
{
    const cfg_setting *s = &t[i];
    float h = 22 * ui;
    if (s->type == CFG_ENUM || s->type == CFG_BOOL) {
        nk_layout_row_template_begin(ctx, h);
        nk_layout_row_template_push_static(ctx, 80 * ui);
        nk_layout_row_template_push_static(ctx, 120 * ui);
        nk_layout_row_template_end(ctx);
        tooltip(s);
        nk_label(ctx, s->key, NK_TEXT_LEFT);
        int v = *(int *)((char *)&g_next + s->off), cur = v < 0 ? 0 : v + (s->flags & CFG_AUTO ? 1 : 0);
        int sel = nk_combo(ctx, words[i], nwords[i], cur, (int)h, nk_vec2(120 * ui, (nwords[i] + 1) * h + 8));
        if (sel != cur) apply(s, words[i][sel]);
        return;
    }
    /* Text: edit it, then Apply (or Return); a live disk or port also has Eject or Unplug. */
    const char *off = !(s->flags & CFG_LIVE) ? NULL : s->type == CFG_PATH ? "Eject" : s->type == CFG_DEVICE ? "Unplug" : NULL;
    nk_layout_row_template_begin(ctx, h);
    nk_layout_row_template_push_static(ctx, 80 * ui);
    nk_layout_row_template_push_dynamic(ctx);
    if (s->type == CFG_PATH) nk_layout_row_template_push_static(ctx, 30 * ui);
    nk_layout_row_template_push_static(ctx, 60 * ui);
    if (off) nk_layout_row_template_push_static(ctx, 60 * ui);
    nk_layout_row_template_end(ctx);
    tooltip(s);
    nk_label(ctx, s->key, NK_TEXT_LEFT);
    nk_flags f = nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD | NK_EDIT_SIG_ENTER, edit[i], VALMAX,
                                                nk_filter_default);
    if (s->type == CFG_PATH && nk_button_label(ctx, "...")) browse_open((int)i);
    if (nk_button_label(ctx, "Apply") || (f & NK_EDIT_COMMITED)) apply(s, edit[i]);
    if (off && nk_button_label(ctx, off)) {
        apply(s, s->type == CFG_PATH ? "empty" : "unplugged");
        config_format(&g_next, s, edit[i], VALMAX);
    }
}

/* Choosing a file for setting t[br_set]: a directory at a time. A file is
 * put in the setting's field and applied (a power-on one at the next power
 * cycle). */
static void browser(const cfg_setting *t, float h, float ph)
{
    const cfg_setting *s = &t[br_set];
    nk_layout_row_template_begin(ctx, h);
    nk_layout_row_template_push_static(ctx, 80 * ui);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_push_static(ctx, 60 * ui);
    nk_layout_row_template_push_static(ctx, 60 * ui);
    nk_layout_row_template_end(ctx);
    nk_label(ctx, s->key, NK_TEXT_LEFT);
    nk_label(ctx, br_dir, NK_TEXT_LEFT);
    const char *go = NULL; /* acted on after the list, which uses br_e */
    bool pick = false;
    if (nk_button_label(ctx, "Up")) go = "..";
    if (nk_button_label(ctx, "Cancel")) { browse_close(); return; }
    float lh = ph - 5 * h; /* the rest of the panel, below the title and directory rows */
    nk_layout_row_dynamic(ctx, lh > 3 * h ? lh : 3 * h, 1);
    if (nk_group_begin(ctx, "files", NK_WINDOW_BORDER)) {
        for (int k = 0; k < br_n; k++) {
            nk_layout_row_template_begin(ctx, h * 0.9f);
            nk_layout_row_template_push_dynamic(ctx);
            nk_layout_row_template_push_static(ctx, 90 * ui);
            nk_layout_row_template_end(ctx);
            char label[VALMAX + 2], size[32] = "";
            snprintf(label, sizeof label, "%s%s", br_e[k].name, br_e[k].dir ? "/" : "");
            if (!br_e[k].dir) snprintf(size, sizeof size, "%lld KB", (br_e[k].size + 1023) / 1024);
            if (nk_select_label(ctx, label, NK_TEXT_LEFT, 0)) go = br_e[k].name, pick = !br_e[k].dir;
            nk_label(ctx, size, NK_TEXT_RIGHT);
        }
        nk_group_end(ctx);
    }
    nk_layout_row_dynamic(ctx, h, 1);
    nk_label(ctx, msg, NK_TEXT_LEFT);
    if (!go) return;
    char p[VALMAX];
    hostdir_join(br_dir, go, p, sizeof p);
    if (!pick) { browse_cd(p); return; }
    snprintf(edit[br_set], VALMAX, "%s", p);
    browse_close();
    apply(s, p);
}

/* The settings: buttons, live rows by group, power-on rows, Save. */
static void settings_body(const cfg_setting *t, size_t n, float h)
{
    nk_layout_row_dynamic(ctx, h, 3);
    if (nk_button_label(ctx, "Reset")) { emu_request_reset(false); snprintf(msg, sizeof msg, "warm reset"); }
    bool changed = live_pending();
    if (nk_button_label(ctx, changed ? "Power cycle (new settings)" : "Power cycle")) {
        char err[300];
        if (changed && !config_check(&g_next, err, sizeof err)) snprintf(msg, sizeof msg, "error: %s", err);
        else { emu_request_reset(true); snprintf(msg, sizeof msg, "power cycle"); }
    }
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
            row(t, i);
        }
    }

    if (nk_tree_push(ctx, NK_TREE_TAB, "Power-on settings (used at the next power cycle)", NK_MINIMIZED)) {
        for (int g = 0; g < CFG_NGROUPS; g++)
            for (size_t i = 0; i < n && i < MAXSET; i++)
                if (t[i].group == g && !(t[i].flags & CFG_LIVE)) row(t, i);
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
        if (config_save(&g_next, p, err, sizeof err)) snprintf(msg, sizeof msg, "saved %.300s", p);
        else snprintf(msg, sizeof msg, "error: %s", err);
    }
    nk_layout_row_dynamic(ctx, h, 1);
    nk_label(ctx, msg, NK_TEXT_LEFT);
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
        if (br_set >= 0) browser(t, h, ph);
        else settings_body(t, n, h);
    }
    nk_end(ctx);
    bool shown = !nk_window_is_hidden(ctx, TITLE);
    nk_sdl_render(NK_ANTI_ALIASING_ON);
    SDL_RenderSetLogicalSize(ren, lw, lh);
    return shown;
}

void panel_shutdown(void)
{
    browse_close();
    if (ctx) nk_sdl_shutdown();
    ctx = NULL;
}
