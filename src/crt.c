/* Optional CRT look for the display (--crt).
 *
 * The frame, with a border around it in the border colour, is drawn as a
 * monitor would show it: each scan line is a horizontal beam with a Gaussian
 * profile, wider when brighter, so dark lines show gaps between them and
 * bright lines nearly fill them; along the line the beam blurs neighbouring
 * pixels a little. The sums are done in linear light and converted back to
 * sRGB. The output is always CRT_W x CRT_H (4:3). The work is done only when
 * the frame or the border changes. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "emu.h"

enum {
    MAXSW = 1100,            /* padded source width (1024 + border) */
    MAXSH = 560,             /* padded source height (512 + border) */
    DQ = 128,                /* steps of distance between a row and a scan line */
    BQ = 64,                 /* steps of brightness for the beam width */
    TAPS = 5,                /* source pixels summed for each output column */
};

/* Tuning, in source scan lines (vertical) and output columns (horizontal). */
static const float BEAM_DIM = 0.16f, BEAM_BRIGHT = 0.28f; /* beam sigma at black and at full brightness */
static const float BEAM_H = 0.75f;                        /* horizontal blur sigma, in output columns */
static const float GAMMA = 2.2f;

static float lin[256];          /* sRGB byte to linear */
static u8 srgb[1024];           /* linear (0..1 in 1024 steps) to sRGB byte */
static float vw[DQ + 1][BQ];    /* beam weight at distance d (0..1) for brightness b */
static bool ready;

static float hbuf[MAXSH][CRT_W][3]; /* each padded source line, blurred and resampled to CRT_W */
static int hx_base[CRT_W];
static float hx_w[CRT_W][TAPS];
static int hx_for = -1;             /* padded width the horizontal tables are for */

static u32 *last_src;               /* last frame seen, to skip unchanged frames */
static int last_w, last_h;
static u32 last_border;

static void init_tables(void)
{
    for (int i = 0; i < 256; i++) lin[i] = powf(i / 255.0f, GAMMA);
    for (int i = 0; i < 1024; i++) srgb[i] = (u8)lrintf(255.0f * powf(i / 1023.0f, 1.0f / GAMMA));
    for (int b = 0; b < BQ; b++) {
        float s = BEAM_DIM + (BEAM_BRIGHT - BEAM_DIM) * (b + 0.5f) / BQ;
        float norm = s * sqrtf(2.0f * (float)M_PI); /* the line's energy stays the same whatever its width */
        for (int d = 0; d <= DQ; d++) {
            float x = (float)d / DQ;
            vw[d][b] = expf(-x * x / (2 * s * s)) / norm;
        }
    }
    ready = true;
}

/* Fraction of a Gaussian (mean 0, sigma s) between a and b. */
static float gauss_area(float a, float b, float s)
{
    return 0.5f * (erff(b / (s * (float)M_SQRT2)) - erff(a / (s * (float)M_SQRT2)));
}

/* Each output column sums TAPS source pixels, each pixel a box one pixel wide. */
static void init_horizontal(int sw)
{
    float scale = (float)sw / CRT_W;
    float s = BEAM_H * scale; /* sigma in source pixels */
    for (int x = 0; x < CRT_W; x++) {
        float u = (x + 0.5f) * scale; /* source position, pixel k covers [k, k+1) */
        int base = (int)floorf(u) - TAPS / 2;
        float sum = 0;
        for (int t = 0; t < TAPS; t++) {
            float k = (float)(base + t);
            hx_w[x][t] = gauss_area(k - u, k + 1 - u, s);
            sum += hx_w[x][t];
        }
        for (int t = 0; t < TAPS; t++) hx_w[x][t] /= sum;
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
    if (sw != hx_for) init_horizontal(sw);

    for (int y = 0; y < sh; y++) {
        int sy = y - my;
        bool inside = sy >= 0 && sy < h;
        const u32 *line = inside ? src + sy * stride : NULL;
        for (int x = 0; x < CRT_W; x++) {
            float r = 0, g = 0, b = 0;
            for (int t = 0; t < TAPS; t++) {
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
        float f = t - l0;
        int d0 = (int)(f * DQ + 0.5f), d1 = DQ - d0;
        const float(*a)[3] = l0 >= 0 ? hbuf[l0] : NULL;
        const float(*c)[3] = l0 + 1 < sh ? hbuf[l0 + 1] : NULL;
        u32 *o = out + oy * CRT_W;
        for (int x = 0; x < CRT_W; x++) {
            float v[3];
            for (int ch = 0; ch < 3; ch++) {
                float s = 0;
                if (a) {
                    float e = a[x][ch];
                    int bq = (int)(e * BQ);
                    s += e * vw[d0][bq < BQ ? bq : BQ - 1];
                }
                if (c) {
                    float e = c[x][ch];
                    int bq = (int)(e * BQ);
                    s += e * vw[d1][bq < BQ ? bq : BQ - 1];
                }
                v[ch] = s;
            }
            o[x] = 0xFF000000u | (u32)to_srgb(v[0]) << 16 | (u32)to_srgb(v[1]) << 8 | to_srgb(v[2]);
        }
    }
    return true;
}

