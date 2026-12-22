/* CRT look for the display (--crt-blur sharp or soft; sharp in the window by default).
 *
 * The frame, with a border around it in the border colour, is drawn as a
 * monitor would show it: each scan line is a horizontal beam with a Gaussian
 * profile, wider when brighter, so dark lines show gaps between them and
 * bright lines nearly fill them; along the line the beam blurs neighbouring
 * pixels a little. The spot has a fixed size on the screen, so modes with more
 * lines (MGR's 512) merge their lines as a real tube does. The sums are done
 * in linear light and converted back to sRGB. The output is always
 * CRT_W x CRT_H (4:3). The work is done only when the frame or the border
 * changes. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "emu.h"

enum {
    MAXSW = 2200,  /* padded source width (2048 + border) */
    MAXSH = 1100,  /* padded source height (1024 + border) */
    DQ = 64,       /* steps per scan line of distance between a row and a line */
    BQ = 64,       /* steps of brightness for the beam width */
    MAXTAPS = 11,  /* source pixels summed for each output column, at most */
    MAXREACH = 4,  /* scan lines either side that a beam can reach */
    REF_LINES = 210, /* padded height of the OS's 200-line mode, where the beam widths below apply */
};

/* Tuning, in source scan lines of the 200-line mode (vertical) and output columns (horizontal). */
static const float BEAM_DIM = 0.16f, BEAM_BRIGHT = 0.28f; /* beam sigma at black and at full brightness */
/* Horizontal blur sigma in output columns, and how much of the growth of the spot (in lines) with the
 * line count is kept, for each blur level: soft (the default) and sharp, which keeps MGR's one-pixel
 * detail. */
static const float BEAM_H[2] = {0.75f, 0.4f};
static const float GROW[2] = {1.0f, 0.4f};
static int built_level = -1; /* blur level the tables are for */
static const float GAMMA = 2.2f;

static float lin[256];  /* sRGB byte to linear */
static u8 srgb[1024];   /* linear (0..1 in 1024 steps) to sRGB byte */
static bool ready;

static float vw[MAXREACH * DQ + 1][BQ]; /* beam weight at distance d (in lines) for brightness b */
static int reach;                        /* lines either side that matter for this height */
static int vw_for = -1;                  /* padded height the table is for */

static float (*hbuf)[CRT_W][3]; /* each padded source line, blurred and resampled to CRT_W */
static int hbuf_rows;
static int hx_base[CRT_W];
static float hx_w[CRT_W][MAXTAPS];
static int taps;
static int hx_for = -1; /* padded width the horizontal tables are for */

static u32 *last_src;   /* last frame seen, to skip unchanged frames */
static int last_w, last_h;
static u32 last_border;

static void init_tables(void)
{
    for (int i = 0; i < 256; i++) lin[i] = powf(i / 255.0f, GAMMA);
    for (int i = 0; i < 1024; i++) srgb[i] = (u8)lrintf(255.0f * powf(i / 1023.0f, 1.0f / GAMMA));
    ready = true;
}

/* The beam is the same size on the screen whatever the number of lines, so in units of lines it
 * grows with the line count. */
static void init_vertical(int sh)
{
    float k = 1.0f + ((float)sh / REF_LINES - 1.0f) * GROW[g_crt_blur & 1];
    if (k < 0.1f) k = 0.1f;
    float smax = BEAM_BRIGHT * k;
    reach = (int)ceilf(3.0f * smax);
    if (reach < 1) reach = 1;
    if (reach > MAXREACH) reach = MAXREACH;
    for (int b = 0; b < BQ; b++) {
        float s = (BEAM_DIM + (BEAM_BRIGHT - BEAM_DIM) * (b + 0.5f) / BQ) * k;
        float norm = s * sqrtf(2.0f * (float)M_PI); /* the line's energy stays the same whatever its width */
        for (int d = 0; d <= reach * DQ; d++) {
            float x = (float)d / DQ;
            vw[d][b] = expf(-x * x / (2 * s * s)) / norm;
        }
    }
    vw_for = sh;
}

/* Fraction of a Gaussian (mean 0, sigma s) between a and b. */
static float gauss_area(float a, float b, float s)
{
    return 0.5f * (erff(b / (s * (float)M_SQRT2)) - erff(a / (s * (float)M_SQRT2)));
}

/* Each output column sums a few source pixels, each pixel a box one pixel wide. */
static void init_horizontal(int sw)
{
    float scale = (float)sw / CRT_W;
    float s = BEAM_H[g_crt_blur & 1] * scale; /* sigma in source pixels */
    taps = 2 * (int)ceilf(3.0f * s + 0.5f) + 1;
    if (taps < 5) taps = 5;
    if (taps > MAXTAPS) taps = MAXTAPS;
    for (int x = 0; x < CRT_W; x++) {
        float u = (x + 0.5f) * scale; /* source position, pixel k covers [k, k+1) */
        int base = (int)floorf(u) - taps / 2;
        float sum = 0;
        for (int t = 0; t < taps; t++) {
            float k = (float)(base + t);
            hx_w[x][t] = gauss_area(k - u, k + 1 - u, s);
            sum += hx_w[x][t];
        }
        for (int t = 0; t < taps; t++) hx_w[x][t] /= sum;
        hx_base[x] = base;
    }
    hx_for = sw;
}

static inline u8 to_srgb(float v)
{
    if (v <= 0) return 0;
    if (v >= 1) return 255;
    return srgb[(int)(v * 1023.0f + 0.5f)];
}

bool crt_render(const u32 *src, int stride, int w, int h, u32 border, u32 *out, bool force)
{
    if (!ready) init_tables();
    if (g_crt_blur != built_level) { /* a new blur level: rebuild the tables and redraw */
        built_level = g_crt_blur;
        hx_for = vw_for = -1;
        force = true;
    }
    if (w <= 0 || h <= 0) return false;
    /* Skip the work when nothing has changed since the last frame. */
    if (!force && last_src && w == last_w && h == last_h && border == last_border) {
        bool same = true;
        for (int y = 0; y < h && same; y++) same = !memcmp(last_src + y * w, src + y * stride, w * sizeof *src);
        if (same) return false;
    }
    free(last_src);
    last_src = malloc((size_t)w * h * sizeof *src);
    if (last_src)
        for (int y = 0; y < h; y++) memcpy(last_src + y * w, src + y * stride, w * sizeof *src);
    last_w = w, last_h = h, last_border = border;

    /* The window shows the picture inside a border (16 and 12 of 640 x 480); keep the same margins. */
    int mx = (w * 16 + 304) / 608, my = (h * 12 + 228) / 456;
    int sw = w + 2 * mx, sh = h + 2 * my;
    if (sw > MAXSW || sh > MAXSH) return false;
    if (sh > hbuf_rows) {
        void *p = realloc(hbuf, (size_t)sh * sizeof *hbuf);
        if (!p) return false;
        hbuf = p;
        hbuf_rows = sh;
    }
    if (sw != hx_for) init_horizontal(sw);
    if (sh != vw_for) init_vertical(sh);

    for (int y = 0; y < sh; y++) {
        int sy = y - my;
        const u32 *line = sy >= 0 && sy < h ? src + sy * stride : NULL;
        for (int x = 0; x < CRT_W; x++) {
            float r = 0, g = 0, b = 0;
            for (int t = 0; t < taps; t++) {
                int k = hx_base[x] + t - mx;
                u32 p = (line && k >= 0 && k < w) ? line[k] : border;
                float wt = hx_w[x][t];
                r += wt * lin[(p >> 16) & 255];
                g += wt * lin[(p >> 8) & 255];
                b += wt * lin[p & 255];
            }
            hbuf[y][x][0] = r, hbuf[y][x][1] = g, hbuf[y][x][2] = b;
        }
    }

    for (int oy = 0; oy < CRT_H; oy++) {
        float t = (oy + 0.5f) * sh / CRT_H - 0.5f; /* position in scan lines, line centres at integers */
        int l0 = (int)floorf(t);
        /* The lines within reach: l0 - reach + 1 .. l0 + reach. */
        const float(*ln[2 * MAXREACH])[3];
        int dq[2 * MAXREACH], n = 0;
        for (int l = l0 - reach + 1; l <= l0 + reach; l++) {
            int d = (int)(fabsf((float)l - t) * DQ + 0.5f);
            if (l < 0 || l >= sh || d > reach * DQ) continue;
            ln[n] = hbuf[l];
            dq[n++] = d;
        }
        static float acc[CRT_W][3];
        memset(acc, 0, sizeof acc);
        for (int i = 0; i < n; i++) {
            const float(*l)[3] = ln[i];
            const float *wt = vw[dq[i]];
            for (int x = 0; x < CRT_W; x++) {
                float r = l[x][0], g = l[x][1], b = l[x][2];
                if (r + g + b == 0) continue; /* black adds nothing; most of a screen is black */
                int br = (int)(r * BQ), bg = (int)(g * BQ), bb = (int)(b * BQ);
                acc[x][0] += r * wt[br < BQ ? br : BQ - 1];
                acc[x][1] += g * wt[bg < BQ ? bg : BQ - 1];
                acc[x][2] += b * wt[bb < BQ ? bb : BQ - 1];
            }
        }
        u32 *o = out + oy * CRT_W;
        for (int x = 0; x < CRT_W; x++)
            o[x] = 0xFF000000u | (u32)to_srgb(acc[x][0]) << 16 | (u32)to_srgb(acc[x][1]) << 8 | to_srgb(acc[x][2]);
    }
    return true;
}
