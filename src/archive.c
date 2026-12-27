/*
 * Compressed disk images and ROMs: gzip (.gz) and zip (.zip) files, read
 * through zlib.
 *
 * A compressed disk image is unpacked into an anonymous memory file
 * (memfd_create), so the drives read and write it through a file descriptor
 * as they do an image file; the changes are lost at exit. From a zip the
 * image is its one file ending .raw or .img, or else its only file.
 *
 * A ROM (--rom) is a zip holding both halves, two files of 64 KB whose names
 * differ only in an H and an L (1616os(H) and 1616os(L), 1616oshv.044 and
 * 1616oslv.044), or a 128 KB image with the halves interleaved (high half on
 * the even bytes), as a file, a .gz or the zip's only 128 KB file.
 *
 * The zip reader takes stored and deflated entries, checks each one's CRC,
 * and refuses Zip64 and encrypted entries.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include "emu.h"

enum { ROM_HALF = 0x10000 };

struct zent {
    char name[256];
    u32 method, crc, csize, usize, off, flags;
};

static bool ends_with(const char *s, const char *suf)
{
    size_t n = strlen(s), m = strlen(suf);
    return n >= m && !strcasecmp(s + n - m, suf);
}

bool arc_compressed(const char *path) { return ends_with(path, ".gz") || ends_with(path, ".zip"); }

static u32 le16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 le32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

static bool write_all(int fd, const u8 *b, size_t n)
{
    while (n) {
        ssize_t k = write(fd, b, n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return false;
        b += k, n -= (size_t)k;
    }
    return true;
}

/* The zip's files (directories left out), or -1 with err set. */
static int zip_list(FILE *f, const char *path, struct zent **out, char *err, size_t en)
{
    *out = NULL;
    if (fseeko(f, 0, SEEK_END) < 0) { snprintf(err, en, "%s: %s", path, strerror(errno)); return -1; }
    off_t size = ftello(f);
    size_t tl = size < 65557 ? (size_t)size : 65557; /* the end record and the longest comment */
    u8 *tail = malloc(tl ? tl : 1), *cd = NULL;
    struct zent *e = NULL;
    int n = -1;
    if (!tail || fseeko(f, size - (off_t)tl, SEEK_SET) < 0 || fread(tail, 1, tl, f) != tl) {
        snprintf(err, en, "%s: cannot read", path);
        goto done;
    }
    long i = (long)tl - 22;
    while (i >= 0 && le32(tail + i) != 0x06054b50) i--;
    if (i < 0) { snprintf(err, en, "%s: not a zip file", path); goto done; }
    u32 cnt = le16(tail + i + 10), cdsize = le32(tail + i + 12), cdoff = le32(tail + i + 16);
    if (cnt == 0xFFFF || cdsize == 0xFFFFFFFF || cdoff == 0xFFFFFFFF) {
        snprintf(err, en, "%s: a Zip64 archive, which is not supported", path);
        goto done;
    }
    cd = malloc(cdsize ? cdsize : 1);
    e = calloc(cnt ? cnt : 1, sizeof *e);
    if (!cd || !e || fseeko(f, cdoff, SEEK_SET) < 0 || fread(cd, 1, cdsize, f) != cdsize) {
        snprintf(err, en, "%s: cannot read the zip directory", path);
        goto done;
    }
    int k = 0;
    for (u32 j = 0, p = 0; j < cnt; j++) {
        if (p + 46 > cdsize || le32(cd + p) != 0x02014b50) {
            snprintf(err, en, "%s: damaged zip directory", path);
            goto done;
        }
        u32 nl = le16(cd + p + 28), xl = le16(cd + p + 30), cl = le16(cd + p + 32);
        if (p + 46 + nl > cdsize) { snprintf(err, en, "%s: damaged zip directory", path); goto done; }
        struct zent z = {.flags = le16(cd + p + 8), .method = le16(cd + p + 10), .crc = le32(cd + p + 16),
                         .csize = le32(cd + p + 20), .usize = le32(cd + p + 24), .off = le32(cd + p + 42)};
        size_t cp = nl < sizeof z.name ? nl : sizeof z.name - 1;
        memcpy(z.name, cd + p + 46, cp);
        if (nl && cd[p + 46 + nl - 1] != '/') e[k++] = z;
        p += 46 + nl + xl + cl;
    }
    *out = e, e = NULL;
    n = k;
done:
    free(tail);
    free(cd);
    free(e);
    return n;
}

/* Inflate (or copy) one entry into fd and check its size and CRC. */
static bool zip_extract(FILE *f, const char *path, const struct zent *e, int fd, char *err, size_t en)
{
    u8 lh[30];
    if (e->flags & 1) { snprintf(err, en, "%s: %s is encrypted", path, e->name); return false; }
    if (e->method != 0 && e->method != 8) {
        snprintf(err, en, "%s: %s uses compression method %u (only stored and deflated are read)", path, e->name,
                 e->method);
        return false;
    }
    if (e->csize == 0xFFFFFFFF || e->usize == 0xFFFFFFFF || e->off == 0xFFFFFFFF) {
        snprintf(err, en, "%s: %s needs Zip64, which is not supported", path, e->name);
        return false;
    }
    if (fseeko(f, e->off, SEEK_SET) < 0 || fread(lh, 1, 30, f) != 30 || le32(lh) != 0x04034b50 ||
        fseeko(f, (off_t)e->off + 30 + le16(lh + 26) + le16(lh + 28), SEEK_SET) < 0) {
        snprintf(err, en, "%s: damaged entry %s", path, e->name);
        return false;
    }
    static u8 in[1 << 16], outb[1 << 16];
    z_stream z = {0};
    if (e->method == 8 && inflateInit2(&z, -MAX_WBITS) != Z_OK) {
        snprintf(err, en, "%s: zlib error", path);
        return false;
    }
    uLong crc = crc32(0, NULL, 0);
    u64 total = 0;
    u32 left = e->csize;
    int zr = Z_OK;
    bool ok = true;
    while (ok && zr != Z_STREAM_END) {
        size_t k = left < sizeof in ? left : sizeof in;
        if (!k && e->method == 0) break;
        if (k && fread(in, 1, k, f) != k) { ok = false; break; }
        left -= (u32)k;
        if (e->method == 0) {
            ok = write_all(fd, in, k);
            crc = crc32(crc, in, (uInt)k), total += k;
            continue;
        }
        if (!k) { ok = false; break; } /* the deflate stream ends after its data */
        z.next_in = in, z.avail_in = (uInt)k;
        do {
            z.next_out = outb, z.avail_out = sizeof outb;
            zr = inflate(&z, Z_NO_FLUSH);
            if (zr != Z_OK && zr != Z_STREAM_END && zr != Z_BUF_ERROR) { ok = false; break; }
            size_t got = sizeof outb - z.avail_out;
            ok = write_all(fd, outb, got);
            crc = crc32(crc, outb, (uInt)got), total += got;
        } while (ok && z.avail_out == 0 && zr != Z_STREAM_END);
    }
    if (e->method == 8) inflateEnd(&z);
    if (!ok || total != e->usize || crc != e->crc) {
        snprintf(err, en, "%s: %s is damaged (size or CRC does not match)", path, e->name);
        return false;
    }
    return true;
}

static bool gunzip_to(const char *path, int fd, char *err, size_t en)
{
    gzFile g = gzopen(path, "rb");
    if (!g) { snprintf(err, en, "%s: %s", path, strerror(errno)); return false; }
    static u8 buf[1 << 16];
    int k;
    bool ok = true;
    while (ok && (k = gzread(g, buf, sizeof buf)) > 0) ok = write_all(fd, buf, (size_t)k);
    int ze;
    const char *msg = gzerror(g, &ze);
    if (ok && ze != Z_OK && ze != Z_STREAM_END) {
        snprintf(err, en, "%s: %s", path, msg);
        ok = false;
    } else if (!ok)
        snprintf(err, en, "%s: cannot unpack into memory", path);
    gzclose(g);
    return ok;
}

static int new_memfd(char *err, size_t en)
{
    int fd = memfd_create("emu1616-image", MFD_CLOEXEC);
    if (fd < 0) snprintf(err, en, "cannot make a memory file: %s", strerror(errno));
    return fd;
}

/* The one disk image in a zip: its file ending .raw or .img, else its only file. */
static int pick_image(const struct zent *e, int n, const char *path, char *err, size_t en)
{
    int found = -1, cnt = 0;
    for (int i = 0; i < n; i++)
        if (ends_with(e[i].name, ".raw") || ends_with(e[i].name, ".img")) found = i, cnt++;
    if (cnt == 1) return found;
    if (cnt == 0 && n == 1) return 0;
    snprintf(err, en, "%s: holds %d files%s; unpack it and give the image", path, cnt ? cnt : n,
             cnt ? " ending .raw or .img" : "");
    return -1;
}

int arc_open_image(const char *path, char *err, size_t en)
{
    int fd = new_memfd(err, en);
    if (fd < 0) return -1;
    bool ok = false;
    if (ends_with(path, ".gz"))
        ok = gunzip_to(path, fd, err, en);
    else {
        FILE *f = fopen(path, "rb");
        if (!f) snprintf(err, en, "%s: %s", path, strerror(errno));
        else {
            struct zent *e;
            int n = zip_list(f, path, &e, err, en), i = n < 0 ? -1 : pick_image(e, n, path, err, en);
            ok = i >= 0 && zip_extract(f, path, &e[i], fd, err, en);
            free(n < 0 ? NULL : e);
            fclose(f);
        }
    }
    if (!ok) { close(fd); return -1; }
    return fd;
}

/* The whole of fd (a memory file) in a new buffer. */
static u8 *fd_contents(int fd, size_t *len)
{
    struct stat st;
    if (fstat(fd, &st) < 0) return NULL;
    u8 *b = malloc(st.st_size ? (size_t)st.st_size : 1);
    if (b && pread(fd, b, (size_t)st.st_size, 0) != st.st_size) { free(b); return NULL; }
    *len = (size_t)st.st_size;
    return b;
}

u8 *arc_read_file(const char *path, size_t *len, char *err, size_t en)
{
    if (arc_compressed(path)) {
        int fd = arc_open_image(path, err, en);
        if (fd < 0) return NULL;
        u8 *b = fd_contents(fd, len);
        close(fd);
        if (!b) snprintf(err, en, "%s: out of memory", path);
        return b;
    }
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(err, en, "%s: %s", path, strerror(errno)); return NULL; }
    u8 *b = NULL;
    size_t n = 0, cap = 0, k;
    do {
        if (n == cap) {
            u8 *nb = realloc(b, cap = cap ? cap * 2 : 1 << 16);
            if (!nb) { free(b); fclose(f); snprintf(err, en, "%s: out of memory", path); return NULL; }
            b = nb;
        }
        k = fread(b + n, 1, cap - n, f);
        n += k;
    } while (k);
    bool bad = ferror(f);
    fclose(f);
    if (bad) { free(b); snprintf(err, en, "%s: read error", path); return NULL; }
    *len = n;
    return b;
}

/* Two names that differ only in one place, an H in one and an L in the other. */
static int hl_pair(const char *a, const char *b)
{
    size_t n = strlen(a);
    if (n != strlen(b)) return 0;
    int diff = -1;
    for (size_t i = 0; i < n; i++)
        if (a[i] != b[i]) {
            if (diff >= 0) return 0;
            diff = (int)i;
        }
    if (diff < 0) return 0;
    char x = (char)tolower((unsigned char)a[diff]), y = (char)tolower((unsigned char)b[diff]);
    return x == 'h' && y == 'l' ? 1 : x == 'l' && y == 'h' ? -1 : 0;
}

static bool split_whole(const u8 *w, size_t len, u8 *h, u8 *l, const char *path, char *err, size_t en)
{
    if (len != 2 * ROM_HALF) {
        snprintf(err, en, "%s: %zu bytes; a whole ROM image is 131072 (the two halves interleaved)", path, len);
        return false;
    }
    for (u32 i = 0; i < ROM_HALF; i++) h[i] = w[2 * i], l[i] = w[2 * i + 1];
    return true;
}

static bool zip_entry_bytes(FILE *f, const char *path, const struct zent *e, u8 *dst, size_t want, char *err,
                            size_t en)
{
    int fd = new_memfd(err, en);
    if (fd < 0) return false;
    bool ok = zip_extract(f, path, e, fd, err, en);
    size_t len = 0;
    u8 *b = ok ? fd_contents(fd, &len) : NULL;
    close(fd);
    if (ok && (!b || len != want)) {
        snprintf(err, en, "%s: %s is %zu bytes, not %zu", path, e->name, len, want);
        ok = false;
    }
    if (ok) memcpy(dst, b, want);
    free(b);
    return ok;
}

bool arc_read_rom(const char *path, u8 *h, u8 *l, char *err, size_t en)
{
    if (!ends_with(path, ".zip")) {
        size_t len;
        u8 *w = arc_read_file(path, &len, err, en);
        bool ok = w && split_whole(w, len, h, l, path, err, en);
        free(w);
        return ok;
    }
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(err, en, "%s: %s", path, strerror(errno)); return false; }
    struct zent *e;
    int n = zip_list(f, path, &e, err, en);
    bool ok = false;
    if (n >= 0) {
        int hi = -1, lo = -1, whole = -1, nwhole = 0;
        for (int i = 0; i < n && hi < 0; i++)
            for (int j = i + 1; j < n; j++) {
                int s = hl_pair(e[i].name, e[j].name);
                if (s && e[i].usize == e[j].usize) {
                    hi = s > 0 ? i : j, lo = s > 0 ? j : i;
                    break;
                }
            }
        for (int i = 0; i < n; i++)
            if (e[i].usize == 2 * ROM_HALF) whole = i, nwhole++;
        if (hi >= 0 && e[hi].usize != ROM_HALF)
            snprintf(err, en, "%s: the halves %s and %s are %u bytes, not 65536", path, e[hi].name, e[lo].name,
                     e[hi].usize);
        else if (hi >= 0)
            ok = zip_entry_bytes(f, path, &e[hi], h, ROM_HALF, err, en) &&
                 zip_entry_bytes(f, path, &e[lo], l, ROM_HALF, err, en);
        else if (nwhole == 1) {
            u8 *w = malloc(2 * ROM_HALF);
            ok = w && zip_entry_bytes(f, path, &e[whole], w, 2 * ROM_HALF, err, en) &&
                 split_whole(w, 2 * ROM_HALF, h, l, path, err, en);
            free(w);
        } else
            snprintf(err, en, "%s: no ROM halves (two names differing only in H and L) or 128 KB image", path);
        free(e);
    }
    fclose(f);
    return ok;
}

/* Copy the whole of fd to path, through a temporary file in the same
 * directory and a rename, so a failed write leaves no partial file. An
 * existing path is refused unless force. */
bool arc_save_fd(int fd, const char *path, bool force, char *err, size_t en)
{
    struct stat st;
    if (!force && stat(path, &st) == 0) {
        snprintf(err, en, "%s exists (-f replaces it)", path);
        return false;
    }
    if (fstat(fd, &st) < 0) { snprintf(err, en, "cannot read the image: %s", strerror(errno)); return false; }
    size_t pl = strlen(path);
    char *tmp = malloc(pl + 16);
    if (!tmp) { snprintf(err, en, "out of memory"); return false; }
    snprintf(tmp, pl + 16, "%s.tmpXXXXXX", path);
    int out = mkstemp(tmp);
    if (out < 0) {
        snprintf(err, en, "%s: %s", path, strerror(errno));
        free(tmp);
        return false;
    }
    mode_t um = umask(0);
    umask(um);
    bool ok = fchmod(out, 0666 & ~um) == 0;
    static u8 b[1 << 16];
    for (off_t pos = 0; ok && pos < st.st_size;) {
        ssize_t k = pread(fd, b, sizeof b, pos);
        if (k < 0 && errno == EINTR) continue;
        ok = k > 0 && write_all(out, b, (size_t)k);
        pos += k > 0 ? k : 0;
    }
    ok = ok && fsync(out) == 0;
    ok = (close(out) == 0) && ok;
    if (ok && rename(tmp, path) < 0) ok = false;
    if (!ok) {
        snprintf(err, en, "%s: %s", path, strerror(errno));
        unlink(tmp);
    }
    free(tmp);
    return ok;
}
