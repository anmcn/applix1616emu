/* Host bridge: files and commands between the host and a running 1616/OS.
 *
 * An emulator-only device at $FFD000 (docs/bridge.md). The guest's agent (an MRD
 * that starts a background process; gcc1616's lib/bridge) polls it for requests
 * that the control socket has queued ("file put|get|ls|rm|mkdir", "run"), does
 * the work with ordinary system calls, and reports back.
 *
 * Registers, byte wide, big-endian:
 *   FFD000-FFD003  mailbox. Read: "BRDG" (the agent probes with a bus error test).
 *                  Write: the address of a call block in guest RAM; the write of
 *                  the last byte makes the call, and the result is in the block.
 *
 * The call block is five longs: op, a1, a2, a3, ret.
 *   op 0 PING   ret = protocol version
 *   op 1 POLL   a1 = buffer, a2 = its size (at least 1024). ret = 1 and the next
 *               request is in the buffer, or 0 if there is none:
 *                 +0 kind  +4 id  +8 size  +12 flags  +16 path[256]  +272 arg[512]
 *   op 2 READ   a1 = buffer, a2 = size: the next bytes of the request's input
 *               (put); ret = how many, 0 at the end
 *   op 3 WRITE  a1 = buffer, a2 = length: bytes for the request's output (get,
 *               ls, run)
 *   op 4 DONE   a1 = status (0 ok, else the OS error code), a2 = a message string
 *               or 0. The request ends and its client gets the reply. */
#include "emu.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BRIDGE_LO 0xFFD000u
#define BRIDGE_HI 0xFFD004u
#define VERSION 1
#define MAXREQ 8
#define MAXPUT (64u << 20)

enum { OP_PING, OP_POLL, OP_READ, OP_WRITE, OP_DONE };

struct req {
    bool used, started;
    int kind, owner;
    unsigned id;
    char path[256], arg[512];
    u8 *data;            /* put: the file */
    size_t size, pos;
    char *dest, *tmp;    /* get: the host file, and what is written until it is whole */
    FILE *out;
    char *buf;           /* ls, run: the output */
    size_t len, cap;
};

static bool enabled, agent_seen;
static struct req reqs[MAXREQ];
static int cur = -1;
static unsigned next_id = 1;
static u8 mbox[4];

void bridge_enable(void) { enabled = true; }
bool bridge_enabled(void) { return enabled; }
bool bridge_at(u32 a) { return enabled && a >= BRIDGE_LO && a < BRIDGE_HI; }
bool bridge_agent_seen(void) { return agent_seen; }

static u32 get32(u32 a)
{
    u8 *p = bus_ram_ptr(a, 4);
    return p ? (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3] : 0;
}

static void put32(u32 a, u32 v)
{
    u8 *p = bus_ram_ptr(a, 4);
    if (p) p[0] = v >> 24, p[1] = v >> 16, p[2] = v >> 8, p[3] = v;
}

static void free_req(struct req *r)
{
    if (r->out) fclose(r->out);
    if (r->tmp) { unlink(r->tmp); free(r->tmp); }
    free(r->dest);
    free(r->data);
    free(r->buf);
    memset(r, 0, sizeof *r);
}

static void add_out(struct req *r, const u8 *p, size_t n)
{
    if (r->out) { if (fwrite(p, 1, n, r->out) != n) { /* reported at the end */ } return; }
    if (r->len + n + 1 > r->cap) {
        r->cap = (r->len + n + 1) * 2;
        r->buf = realloc(r->buf, r->cap);
    }
    memcpy(r->buf + r->len, p, n);
    r->len += n;
    r->buf[r->len] = 0;
}

static void finish(struct req *r, int status, const char *msg)
{
    char head[640];
    bool ok = status == 0;
    if (r->out) {
        if (fclose(r->out) != 0) ok = false, msg = "writing the host file failed";
        r->out = NULL;
        if (ok && r->dest && rename(r->tmp, r->dest) != 0) ok = false, msg = strerror(errno);
        if (ok) { free(r->tmp); r->tmp = NULL; }
    }
    if (ok) {
        control_complete(r->owner, "ok\n", r->buf, r->len);
    } else {
        snprintf(head, sizeof head, "error: %s (code %d)\n", msg && *msg ? msg : "the guest reported an error", status);
        control_complete(r->owner, head, NULL, 0);
    }
    free_req(r);
}

/* A string in guest RAM. */
static void guest_str(u32 a, char *out, size_t n)
{
    size_t i = 0;
    for (; i + 1 < n; i++) {
        u8 c = bus_peek8(a + (u32)i);
        if (!c) break;
        out[i] = (char)c;
    }
    out[i] = 0;
}

static void call(u32 blk)
{
    u32 op = get32(blk), a1 = get32(blk + 4), a2 = get32(blk + 8), ret = 0;
    struct req *r = cur >= 0 ? &reqs[cur] : NULL;

    agent_seen = true;
    if (g_log_io && !(op == OP_POLL && cur < 0 && !r)) /* idle polls are not worth a line */
        emu_log("bridge: op %u a1 %06x a2 %u (request %d)", op, a1, a2, cur);
    switch (op) {
    case OP_PING:
        ret = VERSION;
        break;
    case OP_POLL: {
        int best = -1;
        for (int i = 0; i < MAXREQ; i++)
            if (reqs[i].used && !reqs[i].started && (best < 0 || reqs[i].id < reqs[best].id)) best = i;
        u8 *p = a2 >= 1024 ? bus_ram_ptr(a1, 1024) : NULL;
        if (best < 0 || !p || cur >= 0) break; /* one request at a time */
        r = &reqs[best];
        cur = best;
        r->started = true;
        memset(p, 0, 1024);
        put32(a1, (u32)r->kind);
        put32(a1 + 4, r->id);
        put32(a1 + 8, (u32)r->size);
        strncpy((char *)p + 16, r->path, 255);
        strncpy((char *)p + 272, r->arg, 511);
        ret = 1;
        break;
    }
    case OP_READ: {
        if (!r || !r->data) break;
        size_t n = r->size - r->pos;
        u8 *p;
        if (n > a2) n = a2;
        if (n && (p = bus_ram_ptr(a1, (u32)n)) != NULL) {
            memcpy(p, r->data + r->pos, n);
            r->pos += n;
            ret = (u32)n;
        }
        break;
    }
    case OP_WRITE:
        if (r && a2) {
            u8 *p = bus_ram_ptr(a1, a2);
            if (p) add_out(r, p, a2);
        }
        break;
    case OP_DONE: {
        char msg[256] = "";
        if (a2) guest_str(a2, msg, sizeof msg);
        if (r) {
            struct req *rr = r;
            cur = -1;
            finish(rr, (int)a1, msg);
        }
        break;
    }
    }
    put32(blk + 16, ret);
}

bool bridge_read(u32 a, u8 *v)
{
    static const u8 sig[4] = {'B', 'R', 'G', VERSION};
    if (!bridge_at(a)) return false;
    *v = sig[a - BRIDGE_LO];
    return true;
}

bool bridge_write(u32 a, u8 v)
{
    if (!bridge_at(a)) return false;
    mbox[a - BRIDGE_LO] = v;
    if (a == BRIDGE_HI - 1) call((u32)(mbox[0] << 24 | mbox[1] << 16 | mbox[2] << 8 | mbox[3]) & 0xFFFFFF);
    return true;
}

/* Queue a request for the guest. Returns NULL if queued (the reply comes later), or a message. */
const char *bridge_submit(int kind, int owner, const char *path, const char *arg, const char *hostfile)
{
    struct req *r = NULL;
    if (!enabled) return "the bridge is off (start the emulator with --bridge)";
    for (int i = 0; i < MAXREQ && !r; i++)
        if (!reqs[i].used) r = &reqs[i];
    if (!r) return "too many requests waiting";
    memset(r, 0, sizeof *r);
    r->used = true;
    r->kind = kind;
    r->owner = owner;
    r->id = next_id++;
    snprintf(r->path, sizeof r->path, "%s", path ? path : "");
    snprintf(r->arg, sizeof r->arg, "%s", arg ? arg : "");
    if (kind == BR_PUT) {
        struct stat st;
        FILE *f = fopen(hostfile, "rb");
        if (!f || fstat(fileno(f), &st) != 0 || !S_ISREG(st.st_mode)) {
            if (f) fclose(f);
            r->used = false;
            return "cannot read that host file";
        }
        if ((unsigned long long)st.st_size > MAXPUT) { fclose(f); r->used = false; return "file too big (64 MB at most)"; }
        r->size = (size_t)st.st_size;
        r->data = malloc(r->size ? r->size : 1);
        if (!r->data || fread(r->data, 1, r->size, f) != r->size) { fclose(f); free(r->data); r->data = NULL; r->used = false; return "reading the host file failed"; }
        fclose(f);
    } else if (kind == BR_GET) {
        size_t n = strlen(hostfile);
        r->dest = strdup(hostfile);
        r->tmp = malloc(n + 8);
        snprintf(r->tmp, n + 8, "%s.part", hostfile);
        r->out = fopen(r->tmp, "wb");
        if (!r->out) { const char *m = strerror(errno); free(r->tmp); r->tmp = NULL; free(r->dest); r->dest = NULL; r->used = false; return m; }
    }
    return NULL;
}

/* A request is waiting, or running, for this client. */
bool bridge_busy(int owner)
{
    for (int i = 0; i < MAXREQ; i++)
        if (reqs[i].used && reqs[i].owner == owner) return true;
    return false;
}

/* The client has gone: forget its requests (one that is running finishes unseen). */
void bridge_forget(int owner)
{
    for (int i = 0; i < MAXREQ; i++)
        if (reqs[i].used && reqs[i].owner == owner) {
            if (i == cur) reqs[i].owner = -1;
            else free_req(&reqs[i]);
        }
}

void bridge_status(char *out, size_t n)
{
    int queued = 0;
    for (int i = 0; i < MAXREQ; i++) queued += reqs[i].used;
    snprintf(out, n, "bridge: %s, agent %s, %d request%s\n", enabled ? "on" : "off",
             agent_seen ? "running" : "not seen", queued, queued == 1 ? "" : "s");
}
