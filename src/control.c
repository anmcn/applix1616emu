/* Control socket: change disk images and reset a running emulator.
 *
 * --control PATH opens a Unix stream socket at PATH (mode 0600). A client
 * connects, sends one command line and reads the reply until the emulator
 * closes the connection. The reply's first line is "ok" or "error: REASON";
 * more lines may follow. tools/emu1616ctl is the client.
 *
 * Commands:
 *   status                 emulated time and each SSDCC unit
 *   insert UNIT PATH       UNIT is fd0 or fd1; PATH should be absolute
 *   eject UNIT
 *   reset [cold]           reset button, or power cycle (clears RAM; restarts
 *                          the emulator if power-on settings were changed)
 *   type TEXT              type on the keyboard; \n is Return, \\ a backslash, bytes 1-26 Ctrl+A-Z
 *   mouse DX DY [BUTTONS]  move the serial mouse
 *   serial a|b SPEC|unplug plug a device into a serial port, or pull the cable
 *   get [KEY]              settings as "key = value" lines (config.h), or one
 *   set KEY VALUE          change a live setting (fd0, fd1, serial-a/b, crt-blur)
 *                          at once; any other at the next power cycle
 *   save PATH              write the current settings as a config file
 *   save-image [-f] UNIT PATH  write a unit's image (fd0, fd1, scsiN) to a plain
 *                          file and use that file from then on: keeps the
 *                          changes to an image unpacked from a .gz or .zip;
 *                          -f replaces an existing file
 *   panel open|close       show or hide the window's settings panel
 *   help
 *
 * insert, eject and serial are set fd0.., set serial-a.. under other names.
 *
 * The socket is polled once per emulated frame from the main loop, so commands
 * run between instructions with no locking. A disk change waits while the card
 * is in the middle of a command, so a block transfer never spans two images. */
#define _GNU_SOURCE /* accept4 */
#include "config.h"
#include "emu.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define MAXCLIENTS 4
#define LINEMAX 1024

static int lfd = -1;
static char sock_path[sizeof(((struct sockaddr_un *)0)->sun_path)];
static struct client {
    int fd; /* -1 = free */
    char buf[LINEMAX];
    size_t len;
    bool waiting; /* a bridge request is running for this client; the reply comes later */
} clients[MAXCLIENTS] = {[0 ... MAXCLIENTS - 1] = {.fd = -1}};

bool control_open(const char *path)
{
    struct sockaddr_un sa = {.sun_family = AF_UNIX};
    if (strlen(path) >= sizeof sa.sun_path) { fprintf(stderr, "--control: path too long\n"); return false; }
    strcpy(sa.sun_path, path);

    /* A socket left by an emulator that has gone may be replaced; a live one or any other file may not. */
    struct stat st;
    if (lstat(path, &st) == 0) {
        if (!S_ISSOCK(st.st_mode)) { fprintf(stderr, "--control: %s exists and is not a socket\n", path); return false; }
        int t = socket(AF_UNIX, SOCK_STREAM, 0);
        bool live = t >= 0 && connect(t, (struct sockaddr *)&sa, sizeof sa) == 0;
        if (t >= 0) close(t);
        if (live) { fprintf(stderr, "--control: another emulator is listening on %s\n", path); return false; }
        unlink(path);
    }
    lfd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (lfd < 0) { perror("--control: socket"); return false; }
    mode_t old = umask(077); /* owner only: the socket can change disks and reset the machine */
    int r = bind(lfd, (struct sockaddr *)&sa, sizeof sa);
    umask(old);
    if (r < 0 || listen(lfd, MAXCLIENTS) < 0) {
        fprintf(stderr, "--control: %s: %s\n", path, strerror(errno));
        close(lfd);
        lfd = -1;
        return false;
    }
    strcpy(sock_path, path);
    fprintf(stderr, "control socket: %s\n", path);
    return true;
}

void control_close(void)
{
    if (lfd < 0) return;
    for (int i = 0; i < MAXCLIENTS; i++)
        if (clients[i].fd >= 0) close(clients[i].fd);
    close(lfd);
    unlink(sock_path);
    lfd = -1;
}

static void reply(struct client *c, const char *text)
{
    /* Replies are short; the socket buffer takes them whole. */
    size_t n = strlen(text);
    while (n) {
        ssize_t w = write(c->fd, text, n);
        if (w <= 0) break;
        text += w;
        n -= (size_t)w;
    }
    close(c->fd);
    c->fd = -1;
    c->len = 0;
    c->waiting = false;
}

/* The bridge has finished a request: send the client head and body and close. The
 * socket is made blocking for this, since output (run, ls) can be larger than its buffer. */
void control_complete(int owner, const char *head, const char *body, size_t len)
{
    if (owner < 0 || owner >= MAXCLIENTS || clients[owner].fd < 0) return;
    struct client *c = &clients[owner];
    fcntl(c->fd, F_SETFL, fcntl(c->fd, F_GETFL) & ~O_NONBLOCK);
    for (int part = 0; part < 2; part++) {
        const char *p = part ? body : head;
        size_t n = part ? len : strlen(head);
        while (p && n) {
            ssize_t w = write(c->fd, p, n);
            if (w <= 0) break;
            p += w;
            n -= (size_t)w;
        }
    }
    close(c->fd);
    c->fd = -1;
    c->len = 0;
    c->waiting = false;
}

/* Returns false if the command must wait (card busy). */
static bool run_command(struct client *c, char *line)
{
    char out[2048], msg[600];
    char *verb = strtok(line, " \t");
    char *unit = verb ? strtok(NULL, " \t") : NULL;
    char *rest = unit ? strtok(NULL, "") : NULL; /* the path may contain spaces */
    while (rest && (*rest == ' ' || *rest == '\t')) rest++;

    if (!verb || !strcmp(verb, "help")) {
        reply(c, "ok\nstatus\ninsert fd0|fd1 PATH\neject fd0|fd1\nreset [cold]\ntype TEXT\n"
                 "mouse DX DY [BUTTONS]\nserial a|b SPEC|unplug\nget [KEY]\nset KEY VALUE\nsave PATH\nsave-image [-f] UNIT PATH\npanel open|close\nleds\n"
                 "file put HOST GUEST\nfile get GUEST HOST\nfile ls|rm|mkdir GUEST\nrun COMMAND\n");
    } else if (!strcmp(verb, "status")) {
        int n = snprintf(out, sizeof out, "ok\nversion: %s\ntime: %.3f s\nkeys queued: %zu\n", emu_version,
                         (double)emu_now() / CPU_HZ, emu_keys_queued());
        ssdcc_status(out + n, sizeof out - (size_t)n);
        n = strlen(out);
        if (bridge_enabled()) bridge_status(out + n, sizeof out - n);
        reply(c, out);
    } else if (!strcmp(verb, "insert") || !strcmp(verb, "eject")) {
        bool ins = verb[0] == 'i';
        int u = unit ? ssdcc_unit_number(unit) : -1;
        if (u < 0) { reply(c, "error: unit must be fd0 or fd1 (hard disks change with the power off: set scsiN)\n"); return true; }
        if (ins && (!rest || !*rest)) { reply(c, "error: insert needs a path\n"); return true; }
        if (!ins && rest && *rest) { reply(c, "error: eject takes only a unit\n"); return true; }
        live_result r = live_set(unit, ins ? rest : "empty", msg, sizeof msg);
        if (r == LIVE_WAIT) return false;
        snprintf(out, sizeof out, r == LIVE_DONE ? "ok\n%s\n" : "error: %s\n", msg);
        reply(c, out);
    } else if (!strcmp(verb, "file") || !strcmp(verb, "run")) {
        /* Requests for the guest's bridge agent: the reply comes when it has done the work. */
        int kind = 0;
        char *a1 = NULL, *a2 = NULL;
        char guest[256] = "", cmd[LINEMAX] = "";
        const char *host = "", *err;
        if (!strcmp(verb, "run")) {
            const char *p = c->buf + 3;
            while (*p == ' ' || *p == '\t') p++;
            size_t n = strcspn(p, "\r\n");
            if (!n) { reply(c, "error: run needs a command\n"); return true; }
            memcpy(cmd, p, n);
            cmd[n] = 0;
            kind = BR_RUN;
        } else {
            a1 = rest ? strtok(rest, " \t") : NULL;
            a2 = a1 ? strtok(NULL, " \t") : NULL;
            bool two = unit && (!strcmp(unit, "put") || !strcmp(unit, "get"));
            kind = !unit ? 0 : !strcmp(unit, "put") ? BR_PUT : !strcmp(unit, "get") ? BR_GET : !strcmp(unit, "ls") ? BR_LS
                 : !strcmp(unit, "rm") ? BR_RM : !strcmp(unit, "mkdir") ? BR_MKDIR : 0;
            if (!kind || !a1 || (two && !a2)) {
                reply(c, "error: file put HOST GUEST | get GUEST HOST | ls|rm|mkdir GUEST\n");
                return true;
            }
            host = kind == BR_PUT ? a1 : kind == BR_GET ? a2 : "";
            snprintf(guest, sizeof guest, "%s", kind == BR_PUT ? a2 : a1);
        }
        err = bridge_submit(kind, (int)(c - clients), guest, cmd, host);
        if (err) {
            snprintf(out, sizeof out, "error: %s\n", err);
            reply(c, out);
        } else {
            c->waiting = true;
        }
    } else if (!strcmp(verb, "type")) {
        /* Everything after "type " is the text, spaces included. */
        const char *text = c->buf + 5;
        if (strncmp(c->buf, "type ", 5)) { reply(c, "error: type needs text\n"); return true; }
        char t[LINEMAX];
        size_t n = strcspn(text, "\r\n");
        memcpy(t, text, n);
        t[n] = 0;
        reply(c, emu_type(t) ? "ok\n" : "error: keyboard buffer full\n");
    } else if (!strcmp(verb, "mouse")) {
        /* Movement (x right, y down) and optionally the buttons: bit 0 left, 1 middle, 2 right. */
        char *dys = unit ? strtok(rest ? rest : "", " \t") : NULL, *bs = dys ? strtok(NULL, " \t") : NULL, *e1, *e2, *e3;
        long dx = unit ? strtol(unit, &e1, 10) : 0, dy = dys ? strtol(dys, &e2, 10) : 0, b = bs ? strtol(bs, &e3, 10) : 0;
        if (!mouse_attached()) { reply(c, "error: no mouse (start with --serial-a mouse)\n"); return true; }
        if (!unit || !dys || *e1 || *e2 || (bs && (*e3 || b < 0 || b > 7))) {
            reply(c, "error: mouse DX DY [BUTTONS 0-7]\n");
            return true;
        }
        mouse_move((int)dx, (int)dy);
        if (bs) mouse_set_buttons((int)b);
        reply(c, "ok\n");
    } else if (!strcmp(verb, "serial")) {
        /* Plug a device into serial A or B, or pull the cable ("unplug"). */
        int ch = unit && !strcmp(unit, "a") ? 1 : unit && !strcmp(unit, "b") ? 0 : -1;
        if (ch < 0 || !rest || !*rest) { reply(c, "error: serial a|b SPEC|unplug\n"); return true; }
        const char *spec = !strcmp(rest, "unplug") ? "unplugged" : rest;
        live_result r = live_set(ch ? "serial-a" : "serial-b", spec, msg, sizeof msg);
        snprintf(out, sizeof out, r == LIVE_DONE ? "ok\n%s\n" : "error: %s\n", msg);
        reply(c, out);
    } else if (!strcmp(verb, "get")) {
        size_t n, len = (size_t)snprintf(out, sizeof out, "ok\n");
        const cfg_setting *t = config_settings(&n);
        if (unit && !config_find(unit)) {
            snprintf(out, sizeof out, "error: unknown setting \"%.100s\"\n", unit);
            reply(c, out);
            return true;
        }
        static char big[16384]; /* every setting with its value */
        memcpy(big, out, len + 1);
        for (size_t i = 0; i < n; i++) {
            if (unit && strcmp(unit, t[i].key)) continue;
            char v[1100];
            char nv[1100];
            config_format(&g_cfg, &t[i], v, sizeof v);
            config_format(&g_next, &t[i], nv, sizeof nv);
            len += (size_t)snprintf(big + len, sizeof big - len, strcmp(v, nv) ? "%s = %s  # next power cycle: %s\n"
                                                                              : "%s = %s\n", t[i].key, v, nv);
            if (len >= sizeof big) { len = sizeof big - 1; break; }
        }
        reply(c, big);
    } else if (!strcmp(verb, "set")) {
        if (!unit) { reply(c, "error: set KEY VALUE\n"); return true; }
        live_result r = live_set(unit, rest ? rest : "", msg, sizeof msg);
        if (r == LIVE_WAIT) return false;
        snprintf(out, sizeof out, r == LIVE_DONE ? "ok\n%s\n" : "error: %s\n", msg);
        reply(c, out);
    } else if (!strcmp(verb, "save-image")) {
        /* save-image [-f] UNIT PATH; the path is the rest of the line. */
        bool force = unit && !strcmp(unit, "-f");
        if (force) {
            unit = rest ? strtok(rest, " \t") : NULL;
            rest = unit ? strtok(NULL, "") : NULL;
            while (rest && (*rest == ' ' || *rest == '\t')) rest++;
        }
        if (!unit || !rest || !*rest) { reply(c, "error: save-image [-f] fd0|fd1|scsiN PATH\n"); return true; }
        int fu = ssdcc_unit_number(unit);
        if (fu == 0 || fu == 1) {
            if (ssdcc_busy()) return false; /* not in the middle of a block transfer */
            int fd = ssdcc_image_fd(fu);
            if (fd < 0) { snprintf(out, sizeof out, "error: no image in %s\n", unit); reply(c, out); return true; }
            if (!arc_save_fd(fd, rest, force, msg, sizeof msg)) {
                snprintf(out, sizeof out, "error: %s\n", msg);
                reply(c, out);
                return true;
            }
            live_result r = live_set(unit, rest, msg, sizeof msg); /* the same contents, now from the file */
            snprintf(out, sizeof out, r == LIVE_DONE ? "ok\n%s saved to %.900s, which it uses from now on\n"
                                                     : "error: saved, but cannot switch to it: %s\n",
                     r == LIVE_DONE ? unit : msg, rest);
            reply(c, out);
        } else if (!strncmp(unit, "scsi", 4) && unit[4] >= '0' && unit[4] <= '7' && !unit[5]) {
            if (ncr_busy()) return false;
            bool ok = ncr_save_image(unit[4] - '0', rest, force, msg, sizeof msg);
            if (ok) {
                char err[300];
                config_parse(&g_cfg, config_find(unit), rest, NULL, err, sizeof err);
                config_parse(&g_next, config_find(unit), rest, NULL, err, sizeof err);
            }
            snprintf(out, sizeof out, ok ? "ok\n%s\n" : "error: %s\n", msg);
            reply(c, out);
        } else
            reply(c, "error: save-image takes fd0, fd1 or scsi0 to scsi7\n");
    } else if (!strcmp(verb, "save")) {
        /* The path is the rest of the line, spaces included. */
        char p[LINEMAX];
        snprintf(p, sizeof p, "%s%s%s", unit ? unit : "", rest && *rest ? " " : "", rest ? rest : "");
        if (!*p) { reply(c, "error: save PATH\n"); return true; }
        bool ok = config_save(&g_next, p, msg, sizeof msg);
        snprintf(out, sizeof out, ok ? "ok\nsettings written to %.900s\n" : "error: %s\n", ok ? p : msg);
        reply(c, out);
    } else if (!strcmp(verb, "leds")) {
        int n = snprintf(out, sizeof out, "ok\n");
        for (int i = 0; i < NLEDS; i++)
            if (led_fitted(i))
                n += snprintf(out + n, sizeof out - (size_t)n, "%s %s %u\n", led_name(i),
                              led_is_on(i, emu_now()) ? "on" : "off", led_edges(i));
        reply(c, out);
    } else if (!strcmp(verb, "panel")) {
        bool open = unit && !strcmp(unit, "open");
        if (!unit || (!open && strcmp(unit, "close"))) { reply(c, "error: panel open|close\n"); return true; }
        reply(c, gui_panel(open) ? "ok\n" : "error: no settings panel (headless, --no-panel or make PANEL=none)\n");
    } else if (!strcmp(verb, "reset")) {
        bool cold = unit && !strcmp(unit, "cold");
        if (unit && !cold) { reply(c, "error: reset takes \"cold\" or nothing\n"); return true; }
        if (cold && live_pending() && !config_check(&g_next, msg, sizeof msg)) {
            snprintf(out, sizeof out, "error: new settings: %s\n", msg);
            reply(c, out);
            return true;
        }
        emu_request_reset(cold);
        reply(c, !cold ? "ok\nwarm reset\n" : live_pending() ? "ok\npower cycle with the new settings\n"
                                                             : "ok\ncold reset\n");
    } else {
        snprintf(out, sizeof out, "error: unknown command \"%.100s\" (try help)\n", verb);
        reply(c, out);
    }
    return true;
}

void control_poll(void)
{
    if (lfd < 0) return;
    for (;;) {
        int fd = accept4(lfd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) break;
        struct client *c = NULL;
        for (int i = 0; i < MAXCLIENTS; i++)
            if (clients[i].fd < 0) { c = &clients[i]; break; }
        if (!c) {
            static const char busy[] = "error: too many connections\n";
            if (write(fd, busy, sizeof busy - 1) < 0) { /* nothing more to do */ }
            close(fd);
            continue;
        }
        c->fd = fd;
        c->len = 0;
    }
    for (int i = 0; i < MAXCLIENTS; i++) {
        struct client *c = &clients[i];
        if (c->fd < 0) continue;
        if (c->waiting) { /* only watch for the client going away */
            char b;
            if (recv(c->fd, &b, 1, MSG_PEEK | MSG_DONTWAIT) == 0) {
                bridge_forget(i);
                close(c->fd);
                c->fd = -1;
                c->waiting = false;
            }
            continue;
        }
        char *nl = memchr(c->buf, '\n', c->len);
        if (!nl) {
            ssize_t r = read(c->fd, c->buf + c->len, sizeof c->buf - 1 - c->len);
            if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
                close(c->fd);
                c->fd = -1;
                continue;
            }
            if (r > 0) c->len += (size_t)r;
            nl = memchr(c->buf, '\n', c->len);
            if (!nl && c->len >= sizeof c->buf - 1) { reply(c, "error: line too long\n"); continue; }
            if (!nl) continue;
        }
        char line[LINEMAX];
        size_t n = (size_t)(nl - c->buf);
        memcpy(line, c->buf, n);
        line[n] = 0;
        if (n && line[n - 1] == '\r') line[n - 1] = 0;
        if (!run_command(c, line)) continue; /* card busy: try again next frame, line kept */
    }
}
