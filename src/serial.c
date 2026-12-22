/* Host endpoints for the SCC channels: null, stdio, pty, tcp:PORT, file:PATH,
 * tty:DEVICE[,local] (a host serial port), mouse (Mouse Systems), mouse:ms
 * (Microsoft) and unplugged (no cable: no data, DCD and CTS off).
 *
 * Only a tty follows the line settings and modem lines the 1616 programs into
 * the SCC: the others carry bytes and report DCD and CTS as asserted. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

#include "emu.h"

enum kind { K_NULL, K_STDIO, K_PTY, K_TCP, K_FILE, K_MOUSE, K_TTY, K_UNPLUGGED };

struct serial_backend {
    enum kind kind;
    int in, out, listen_fd;
    char desc[160];
    struct termios saved;
    bool have_saved;
    bool local;    /* tty: ignore the port's DCD and CTS, report them asserted */
    bool lines_ok; /* tty: TIOCMGET and TIOCMSET work (not on a pty) */
    long baud;     /* tty: the rate set, for serial_describe and the log */
};

static void set_nonblock(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK); }

static serial_backend *open_tty(serial_backend *s, const char *arg)
{
    char path[128];
    snprintf(path, sizeof path, "%s", arg);
    char *opt = strchr(path, ',');
    if (opt) {
        *opt++ = 0;
        if (!strcmp(opt, "local")) s->local = true;
        else { fprintf(stderr, "tty: unknown option '%s' (only ,local)\n", opt); free(s); return NULL; }
    }
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) { perror(path); free(s); return NULL; }
    struct termios t;
    if (tcgetattr(fd, &t) < 0) { fprintf(stderr, "%s: not a terminal device\n", path); close(fd); free(s); return NULL; }
    s->saved = t;
    s->have_saved = true;
    cfmakeraw(&t);
    t.c_cflag |= CLOCAL | CREAD; /* DCD is read by the 1616, not by the kernel */
    t.c_cflag &= ~(CRTSCTS | HUPCL);
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    cfsetispeed(&t, B9600);
    cfsetospeed(&t, B9600);
    tcsetattr(fd, TCSANOW, &t);
    s->kind = K_TTY;
    s->in = s->out = fd;
    s->baud = 9600;
    int m;
    s->lines_ok = ioctl(fd, TIOCMGET, &m) == 0;
    snprintf(s->desc, sizeof s->desc, "tty %s%s", path, s->local ? " (local: DCD and CTS on)" : "");
    if (!s->lines_ok && !s->local)
        fprintf(stderr, "%s: no modem lines on this device; DCD and CTS read as on\n", path);
    else if (!s->local && (!(m & TIOCM_CAR) || !(m & TIOCM_CTS)))
        fprintf(stderr, "%s: %s%s%s off now; 1616/OS ignores input without DCD and holds output "
                "without CTS (use tty:%s,local for a cable without them)\n", path,
                !(m & TIOCM_CAR) ? "DCD" : "", !(m & TIOCM_CAR) && !(m & TIOCM_CTS) ? " and " : "",
                !(m & TIOCM_CTS) ? "CTS" : "", path);
    return s;
}

serial_backend *serial_open(const char *spec)
{
    serial_backend *s = calloc(1, sizeof *s);
    s->in = s->out = s->listen_fd = -1;
    if (!spec || !strcmp(spec, "null")) {
        s->kind = K_NULL;
        snprintf(s->desc, sizeof s->desc, "null");
    } else if (!strcmp(spec, "unplugged")) {
        s->kind = K_UNPLUGGED;
        snprintf(s->desc, sizeof s->desc, "unplugged");
    } else if (!strcmp(spec, "mouse") || !strcmp(spec, "mouse:ms")) {
        bool ms = spec[5] == ':';
        s->kind = K_MOUSE;
        mouse_attach(ms);
        snprintf(s->desc, sizeof s->desc, "%s mouse", ms ? "Microsoft" : "Mouse Systems");
    } else if (!strcmp(spec, "stdio")) {
        s->kind = K_STDIO;
        s->in = 0;
        s->out = 1;
        if (isatty(0) && tcgetattr(0, &s->saved) == 0) {
            struct termios raw = s->saved;
            cfmakeraw(&raw);
            raw.c_oflag |= OPOST; /* keep newline translation on output */
            tcsetattr(0, TCSANOW, &raw);
            s->have_saved = true;
        }
        snprintf(s->desc, sizeof s->desc, "stdio");
    } else if (!strcmp(spec, "pty")) {
        int m = posix_openpt(O_RDWR | O_NOCTTY);
        if (m < 0 || grantpt(m) < 0 || unlockpt(m) < 0) { perror("pty"); free(s); return NULL; }
        struct termios t;
        if (tcgetattr(m, &t) == 0) { cfmakeraw(&t); tcsetattr(m, TCSANOW, &t); }
        set_nonblock(m);
        s->kind = K_PTY;
        s->in = s->out = m;
        snprintf(s->desc, sizeof s->desc, "pty %s", ptsname(m));
    } else if (!strncmp(spec, "tty:", 4)) {
        return open_tty(s, spec + 4);
    } else if (!strncmp(spec, "tcp:", 4)) {
        int port = atoi(spec + 4);
        int l = socket(AF_INET, SOCK_STREAM, 0), one = 1;
        struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        if (bind(l, (struct sockaddr *)&a, sizeof a) < 0 || listen(l, 1) < 0) { perror("tcp"); free(s); return NULL; }
        set_nonblock(l);
        s->kind = K_TCP;
        s->listen_fd = l;
        snprintf(s->desc, sizeof s->desc, "tcp 127.0.0.1:%d", port);
    } else if (!strncmp(spec, "file:", 5)) {
        s->kind = K_FILE;
        s->out = open(spec + 5, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (s->out < 0) { perror(spec + 5); free(s); return NULL; }
        snprintf(s->desc, sizeof s->desc, "file %s", spec + 5);
    } else {
        fprintf(stderr, "unknown serial spec '%s'\n", spec);
        free(s);
        return NULL;
    }
    return s;
}

const char *serial_describe(serial_backend *s) { return s->desc; }

bool serial_is_tty(serial_backend *s) { return s && s->kind == K_TTY; }

/* The standard rate nearest to baud: the SCC's divider rarely gives an exact
 * one (9600 from 3.75 MHz is 9615). */
static speed_t nearest_speed(long baud, long *got)
{
    static const struct { long b; speed_t s; } tab[] = {
        { 50, B50 }, { 75, B75 }, { 110, B110 }, { 134, B134 }, { 150, B150 }, { 200, B200 },
        { 300, B300 }, { 600, B600 }, { 1200, B1200 }, { 1800, B1800 }, { 2400, B2400 },
        { 4800, B4800 }, { 9600, B9600 }, { 19200, B19200 }, { 38400, B38400 },
        { 57600, B57600 }, { 115200, B115200 }, { 230400, B230400 },
    };
    int best = 0;
    double bestr = 1e9;
    for (int i = 0; i < (int)(sizeof tab / sizeof *tab); i++) {
        double r = baud > tab[i].b ? (double)baud / tab[i].b : (double)tab[i].b / (baud > 0 ? baud : 1);
        if (r < bestr) bestr = r, best = i;
    }
    *got = tab[best].b;
    return tab[best].s;
}

void serial_config(serial_backend *s, long baud, int bits, int parity, bool stop2)
{
    if (!s || s->kind != K_TTY) return;
    struct termios t;
    if (tcgetattr(s->in, &t) < 0) return;
    speed_t sp = nearest_speed(baud, &s->baud);
    cfsetispeed(&t, sp);
    cfsetospeed(&t, sp);
    t.c_cflag &= ~(CSIZE | PARENB | PARODD | CSTOPB);
    t.c_cflag |= bits == 5 ? CS5 : bits == 6 ? CS6 : bits == 7 ? CS7 : CS8;
    if (parity) t.c_cflag |= PARENB | (parity == 1 ? PARODD : 0);
    if (stop2) t.c_cflag |= CSTOPB;
    tcsetattr(s->in, TCSADRAIN, &t);
    if (g_log_io)
        emu_log("%s: %ld baud (SCC %ld), %d%c%d", s->desc, s->baud, baud, bits,
                parity == 0 ? 'N' : parity == 1 ? 'O' : 'E', stop2 ? 2 : 1);
}

void serial_set_lines(serial_backend *s, bool dtr, bool rts, bool brk)
{
    if (!s || s->kind != K_TTY) return;
    if (s->lines_ok) {
        int m = 0;
        ioctl(s->in, TIOCMGET, &m);
        m = (m & ~(TIOCM_DTR | TIOCM_RTS)) | (dtr ? TIOCM_DTR : 0) | (rts ? TIOCM_RTS : 0);
        ioctl(s->in, TIOCMSET, &m);
    }
    ioctl(s->in, brk ? TIOCSBRK : TIOCCBRK);
}

void serial_get_lines(serial_backend *s, bool *dcd, bool *cts)
{
    *dcd = *cts = !(s && s->kind == K_UNPLUGGED);
    if (!s || s->kind != K_TTY || s->local || !s->lines_ok) return;
    int m;
    if (ioctl(s->in, TIOCMGET, &m) < 0) return;
    *dcd = m & TIOCM_CAR;
    *cts = m & TIOCM_CTS;
}

bool serial_tx_busy(serial_backend *s)
{
    if (!s || s->kind != K_TTY) return false;
    int n = 0;
    return ioctl(s->out, TIOCOUTQ, &n) == 0 && n > 16;
}

static void tcp_accept(serial_backend *s)
{
    if (s->in >= 0 || s->listen_fd < 0) return;
    int c = accept(s->listen_fd, NULL, NULL);
    if (c >= 0) { set_nonblock(c); s->in = s->out = c; }
}

int serial_read(serial_backend *s)
{
    if (s->kind == K_MOUSE) return mouse_read_byte();
    if (s->kind == K_TCP) tcp_accept(s);
    if (s->in < 0 || s->kind == K_FILE) return -1;
    struct pollfd p = { .fd = s->in, .events = POLLIN };
    if (poll(&p, 1, 0) <= 0 || !(p.revents & (POLLIN | POLLHUP))) return -1;
    u8 b;
    ssize_t n = read(s->in, &b, 1);
    if (n == 1) return b;
    if (n == 0 && s->kind == K_TCP) { close(s->in); s->in = s->out = -1; }
    return -1;
}

void serial_write(serial_backend *s, u8 c)
{
    if (s->kind == K_TCP) tcp_accept(s);
    if (s->out < 0) return;
    ssize_t r = write(s->out, &c, 1);
    (void)r; /* a full pty or closed peer drops the byte, like an unplugged cable */
}

void serial_close(serial_backend *s)
{
    if (!s) return;
    if (s->kind == K_MOUSE) mouse_detach();
    if (s->have_saved) tcsetattr(s->kind == K_TTY ? s->in : 0, TCSANOW, &s->saved);
    if (s->kind == K_TCP || s->kind == K_PTY || s->kind == K_FILE || s->kind == K_TTY) {
        if (s->in >= 0) close(s->in);
        if (s->out >= 0 && s->out != s->in) close(s->out);
        if (s->listen_fd >= 0) close(s->listen_fd);
    }
    free(s);
}
