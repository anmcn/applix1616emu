/* Host endpoints for the SCC channels: null, stdio, pty, tcp:PORT, file:PATH,
 * mouse (Mouse Systems) and mouse:ms (Microsoft). */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

#include "emu.h"

enum kind { K_NULL, K_STDIO, K_PTY, K_TCP, K_FILE, K_MOUSE };

struct serial_backend {
    enum kind kind;
    int in, out, listen_fd;
    char desc[96];
    struct termios saved;
    bool have_saved;
};

static void set_nonblock(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK); }

serial_backend *serial_open(const char *spec)
{
    serial_backend *s = calloc(1, sizeof *s);
    s->in = s->out = s->listen_fd = -1;
    if (!spec || !strcmp(spec, "null")) {
        s->kind = K_NULL;
        snprintf(s->desc, sizeof s->desc, "null");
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
    if (s->have_saved) tcsetattr(0, TCSANOW, &s->saved);
    if (s->kind == K_TCP || s->kind == K_PTY || s->kind == K_FILE) {
        if (s->in >= 0) close(s->in);
        if (s->out >= 0 && s->out != s->in) close(s->out);
        if (s->listen_fd >= 0) close(s->listen_fd);
    }
    free(s);
}
