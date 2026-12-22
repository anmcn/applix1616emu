/* Host directory listing (hostdir.h), POSIX. */
#define _GNU_SOURCE
#include "hostdir.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int order(const void *a, const void *b)
{
    const hostdir_entry *x = a, *y = b;
    bool xu = !strcmp(x->name, ".."), yu = !strcmp(y->name, "..");
    if (xu != yu) return xu ? -1 : 1;
    if (x->dir != y->dir) return x->dir ? -1 : 1;
    return strcmp(x->name, y->name);
}

int hostdir_list(const char *dir, hostdir_entry **out)
{
    DIR *d = opendir(dir);
    if (!d) return -1;
    int n = 0, cap = 64;
    hostdir_entry *e = malloc(cap * sizeof *e);
    struct dirent *de;
    while (e && (de = readdir(d))) {
        bool up = !strcmp(de->d_name, "..");
        if (de->d_name[0] == '.' && !(up && strcmp(dir, "/"))) continue;
        char p[PATH_MAX];
        struct stat st;
        snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
        if (stat(p, &st) != 0) continue; /* a dangling link */
        if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode) && !S_ISBLK(st.st_mode)) continue;
        if (n == cap) {
            hostdir_entry *g = realloc(e, (cap *= 2) * sizeof *e);
            if (!g) break;
            e = g;
        }
        e[n].name = strdup(de->d_name);
        e[n].dir = S_ISDIR(st.st_mode);
        e[n].size = e[n].dir ? 0 : (long long)st.st_size;
        if (e[n].name) n++;
    }
    closedir(d);
    if (!e) return -1;
    qsort(e, (size_t)n, sizeof *e, order);
    *out = e;
    return n;
}

void hostdir_free(hostdir_entry *e, int n)
{
    for (int i = 0; i < n; i++) free(e[i].name);
    free(e);
}

bool hostdir_abs(const char *path, char *buf, size_t n)
{
    char tmp[PATH_MAX];
    if (realpath(path, tmp)) return (size_t)snprintf(buf, n, "%s", tmp) < n;
    if (path[0] == '/') return (size_t)snprintf(buf, n, "%s", path) < n;
    if (!getcwd(tmp, sizeof tmp)) return false;
    return (size_t)snprintf(buf, n, "%s/%s", tmp, path) < n;
}

static bool is_dir(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

void hostdir_start(const char *cur, char *buf, size_t n)
{
    char d[PATH_MAX];
    if (cur && *cur && strcmp(cur, "empty")) {
        snprintf(d, sizeof d, "%s", cur);
        char *s = strrchr(d, '/');
        if (s) *s = 0;
        else snprintf(d, sizeof d, ".");
        if (s == d) snprintf(d, sizeof d, "/");
        if (is_dir(d) && hostdir_abs(d, buf, n)) return;
    }
    const char *lib = getenv("APPLIX_DISKS");
    if (lib && is_dir(lib) && hostdir_abs(lib, buf, n)) return;
    if (!hostdir_abs(".", buf, n)) snprintf(buf, n, "/");
}

void hostdir_join(const char *dir, const char *name, char *buf, size_t n)
{
    if (!strcmp(name, "..")) {
        snprintf(buf, n, "%s", dir);
        char *s = strrchr(buf, '/');
        if (s && s != buf) *s = 0;
        else snprintf(buf, n, "/");
        return;
    }
    snprintf(buf, n, "%s%s%s", dir, strcmp(dir, "/") ? "/" : "", name);
}
