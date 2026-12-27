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
 * R9 + 1 scan lines per row (interleaved in 8 KB banks: RA0-RA2 drive A13-A15,
 * so up to 8 lines and 64 KB), and the start address R12/R13 (MA0-MA11 address
 * words within a bank). MA13 (bit 5 of R12) selects MGR mode on boards with the
 * MGR PAL at U3: the pixel clock doubles to 30 MHz and the PAL clocks each
 * palette entry out as two half pixels, so with MGR's palette (0, 3, 12, 15)
 * the RAM is one bit per pixel, 16 pixels per character, most significant bit
 * first (mgr/doc/video.doc on the MGR disks). The PAL is not dumped; the half
 * pixels' grey levels are assumed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <zlib.h>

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
    if (chars <= 0 || rows <= 0) { chars = 80; rows = 50; sl = 4; }
    u32 start = ((u32)(crtc_reg(12) & 0x3F) << 8) | crtc_reg(13);
    /* MA13 selects the 30 MHz 1-bit mode on boards with the MGR PAL at U3. Without it MA13 only drives
     * the optional EGA vsync inverter, which SSEG sets (its "EGA bit"). */
    bool mgr = g_mgr_pal && (start & 0x2000) != 0;
    bool m640 = via_mode640();
    int ppc = mgr ? 16 : m640 ? 8 : 4; /* pixels per character (one 16-bit word) */
    int ppb = ppc / 2;                 /* pixels per byte */
    int width = chars * ppc, height = rows * sl;
    if (width > max_w || height > max_h) return -1;
    const u8 *ram = obram();
    u32 base = (u32)(g_vidlatch & 15) << 15;
    for (int y = 0; y < height; y++) {
        u32 ma = start + (u32)(y / sl) * (u32)chars; /* the CRTC's address at the start of this row */
        u32 bank = base + ((u32)(y % sl & 7) << 13); /* RA0-RA2 select the 8 KB bank */
        u32 *o = px + y * max_w;
        for (int x = 0; x < width; x++) {
            /* MA0-MA11 address words within the bank; the higher MA bits do not reach the RAM. */
            u32 a = (bank + (((ma + (u32)(x / ppc)) & 0xFFF) << 1) + (u32)((x % ppc) / ppb)) & 0x7FFFF;
            u8 byte = ram[a];
            int k = x % ppb, c;
            if (mgr) {
                /* The PAL clocks the palette out at twice the rate: each 15 MHz pixel's 2 bits select a
                 * palette entry, shown as two half pixels, bits 3-2 then 1-0. MGR's palette 0, 3, 12, 15
                 * makes that one bit per pixel. A half pixel's 2 bits are drawn as grey levels (a guess). */
                static const u8 half[4] = {0, 1, 14, 15};
                int k640 = (x % ppc) / 2 % 4; /* the 15 MHz pixel within this byte */
                int p = (byte >> (6 - 2 * k640)) & 3, e = g_palette[p];
                c = half[(x & 1) ? (e & 3) : (e >> 2) & 3];
            }
            else if (m640) c = g_palette[(byte >> (6 - 2 * k)) & 3];
            else c = k ? (byte & 15) : (byte >> 4);
            o[x] = colour(c);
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

/* One PNG chunk: length, type, data, CRC of type and data. */
static void png_chunk(FILE *f, const char *type, const u8 *d, u32 n)
{
    u8 b[8] = { n >> 24, n >> 16, n >> 8, n, type[0], type[1], type[2], type[3] };
    fwrite(b, 1, 8, f);
    if (n) fwrite(d, 1, n, f);
    uLong crc = crc32(0, b + 4, 4);
    if (n) crc = crc32(crc, d, n); /* crc32() with no buffer returns the initial value */
    u8 c[4] = { crc >> 24, crc >> 16, crc >> 8, crc };
    fwrite(c, 1, 4, f);
}

/* 8-bit RGB PNG, every row with filter 0 (none), compressed by zlib. */
static bool write_png(FILE *f, const u32 *px, int stride, int w, int h)
{
    size_t rowb = 1 + (size_t)w * 3, rawn = rowb * h;
    uLongf zn = compressBound(rawn);
    u8 *raw = malloc(rawn), *z = malloc(zn);
    bool ok = raw && z;
    if (ok) {
        for (int y = 0; y < h; y++) {
            u8 *r = raw + rowb * y;
            *r++ = 0;
            for (int x = 0; x < w; x++, r += 3) {
                u32 p = px[y * stride + x];
                r[0] = p >> 16, r[1] = p >> 8, r[2] = p;
            }
        }
        ok = compress2(z, &zn, raw, rawn, 9) == Z_OK;
    }
    if (ok) {
        static const u8 sig[8] = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A }; /* \x89 PNG CR LF ^Z LF */
        u8 ihdr[13] = { w >> 24, w >> 16, w >> 8, w, h >> 24, h >> 16, h >> 8, h, 8, 2, 0, 0, 0 };
        fwrite(sig, 1, 8, f);
        png_chunk(f, "IHDR", ihdr, 13);
        png_chunk(f, "IDAT", z, zn);
        png_chunk(f, "IEND", NULL, 0);
    }
    free(raw);
    free(z);
    return ok;
}

static bool ends_with_png(const char *path)
{
    size_t n = strlen(path);
    return n >= 4 && !strcasecmp(path + n - 4, ".png");
}

/* The display as PNG when the name ends in .png, else as binary PPM. */
bool video_write_image(const char *path)
{
    enum { MW = 2048, MH = 1024 };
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
    bool ok = true;
    if (ends_with_png(path))
        ok = write_png(f, px, stride, w, h);
    else {
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                u32 p = px[y * stride + x];
                fputc((p >> 16) & 255, f);
                fputc((p >> 8) & 255, f);
                fputc(p & 255, f);
            }
    }
    ok = !ferror(f) & ok;
    ok = (fclose(f) == 0) & ok;
    free(px);
    if (!ok) remove(path);
    return ok;
}
