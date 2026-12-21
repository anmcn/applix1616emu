/* Display decode. The frame buffer is ordinary on-board RAM.
 *
 * From ksrc/ssrom/grfns.as: pixel address = vidram + (y/4 * 160) + (y&3) << 13 + x/2
 * in 320 mode (even x in the high nibble), and x/4 in 640 mode (2 bits per
 * pixel, leftmost pixel in the top bits). vidram = on-board RAM base + (page << 15)
 * where page is the low nibble of the video latch; the high nibble is the
 * border colour. VIA PA3 (EN640) selects 640 mode, where the palette maps the
 * 2-bit values to colours.
 *
 * Geometry comes from the CRTC: R1 characters (16 bits each) per row, R6 rows,
 * R9 + 1 scan lines per row (interleaved in 8 KB banks).
 */
#include <stdio.h>
#include <stdlib.h>

#include "emu.h"

/* 4-bit colour: bit0 = intensity, bit1 = blue, bit2 = green, bit3 = red. */
static u32 colour(int c)
{
    int i = (c & 1) ? 0x55 : 0;
    int r = ((c & 8) ? 0xAA : 0) + i, g = ((c & 4) ? 0xAA : 0) + i, b = ((c & 2) ? 0xAA : 0) + i;
    return ((u32)r << 16) | ((u32)g << 8) | (u32)b;
}

int video_render(u32 *px, int max_w, int max_h, int *w, int *h)
{
    int chars = crtc_reg(1), rows = crtc_reg(6), sl = crtc_reg(9) + 1;
    bool m640 = via_mode640();
    if (chars <= 0 || rows <= 0 || sl <= 0 || sl > 4) { chars = 80; rows = 50; sl = 4; }
    int width = chars * (m640 ? 8 : 4), height = rows * sl;
    if (width > max_w || height > max_h) return -1;
    const u8 *ram = obram();
    u32 base = (u32)(g_vidlatch & 15) << 15;
    int stride = chars * 2;
    for (int y = 0; y < height; y++) {
        u32 line = base + (u32)(y / sl) * stride + ((u32)(y % sl) << 13);
        for (int x = 0; x < width; x++) {
            u32 a = (line + (m640 ? x / 4 : x / 2)) & 0x7FFFF;
            u8 byte = ram[a];
            int c;
            if (m640) c = g_palette[(byte >> (6 - 2 * (x & 3))) & 3];
            else c = (x & 1) ? (byte & 15) : (byte >> 4);
            px[y * max_w + x] = colour(c);
        }
    }
    *w = width;
    *h = height;
    return 0;
}

u32 video_border_rgb(void)
{
    int border = g_vidlatch >> 4;
    u32 r = (border & 8 ? 0xAA : 0) + (border & 1 ? 0x55 : 0);
    u32 g = (border & 4 ? 0xAA : 0) + (border & 1 ? 0x55 : 0);
    u32 b = (border & 2 ? 0xAA : 0) + (border & 1 ? 0x55 : 0);
    return r << 16 | g << 8 | b;
}

bool video_write_ppm(const char *path)
{
    enum { MW = 1024, MH = 512 };
    u32 *px = calloc(MW * MH, sizeof *px);
    int w, h, stride = MW;
    if (!px || video_render(px, MW, MH, &w, &h) < 0) { free(px); return false; }
    if (g_crt) {
        /* The simulated picture, border included, replaces the exact one. */
        u32 *c = malloc(CRT_W * CRT_H * sizeof *c);
        if (!c) { free(px); return false; }
        crt_render(px, MW, w, h, video_border_rgb(), c, true);
        free(px);
        px = c;
        w = stride = CRT_W, h = CRT_H;
    }
    FILE *f = fopen(path, "wb");
    if (!f) { free(px); return false; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            u32 p = px[y * stride + x];
            fputc((p >> 16) & 255, f);
            fputc((p >> 8) & 255, f);
            fputc(p & 255, f);
        }
    fclose(f);
    free(px);
    return true;
}
