/* Serial mouse on an SCC channel (--serial-a mouse or mouse:ms).
 *
 * Movement from the host (window or control socket) adds up until the SCC
 * takes the next byte; a packet is built only when the previous one has been
 * read, so movement is never lost and the 1616 sets the pace.
 *
 * Mouse Systems (MGR's and SSEG's default), 5 bytes, 8 data bits:
 *   1 0 0 0 0 L M R   buttons active low
 *   dx1, dy1, dx2, dy2   signed bytes, dy positive up; the second pair is the
 *                        movement since the first
 * Microsoft (MGR with MICROSOFTMOUSE, SSEG with MSOFTMOUSE), 3 bytes, 7 bits:
 *   1 L R Y7 Y6 X7 X6,  0 X5..X0,  0 Y5..Y0   dy positive down
 * The Microsoft mouse has two buttons; the middle button is sent as both,
 * which MGR reads as its third button.
 */
#include "emu.h"

static bool attached, microsoft;
static int acc_dx, acc_dy;             /* not yet sent; host convention, y down */
static int buttons, sent_buttons; /* bit 0 left, 1 middle, 2 right */
static u8 q[5];
static int qn, qpos;

void mouse_attach(bool ms) { attached = true, microsoft = ms; }
bool mouse_attached(void) { return attached; }
void mouse_detach(void) { attached = false; }

static int clamp(int v, int lim) { return v > lim ? lim : v < -lim ? -lim : v; }

void mouse_move(int dx, int dy)
{
    acc_dx = clamp(acc_dx + dx, 4096);
    acc_dy = clamp(acc_dy + dy, 4096);
}

void mouse_set_buttons(int b) { buttons = b & 7; }
int mouse_buttons(void) { return buttons; }

static int take(int *acc, int lim)
{
    int v = clamp(*acc, lim);
    *acc -= v;
    return v;
}

int mouse_read_byte(void)
{
    if (qpos < qn) return q[qpos++];
    if (!acc_dx && !acc_dy && buttons == sent_buttons) return -1;
    qpos = 0;
    if (microsoft) {
        bool l = buttons & 3, r = buttons & 6; /* middle presses both */
        int dx = take(&acc_dx, 127), dy = take(&acc_dy, 127);
        q[0] = (u8)(0x40 | (l ? 0x20 : 0) | (r ? 0x10 : 0) | ((dy >> 6) & 3) << 2 | ((dx >> 6) & 3));
        q[1] = (u8)(dx & 0x3F);
        q[2] = (u8)(dy & 0x3F);
        qn = 3;
    } else {
        int pressed = (buttons & 1) << 2 | (buttons & 2) | (buttons & 4) >> 2; /* L M R */
        q[0] = (u8)(0x80 | (~pressed & 7));
        int dx1 = take(&acc_dx, 127), dy1 = take(&acc_dy, 127);
        int dx2 = take(&acc_dx, 127), dy2 = take(&acc_dy, 127);
        q[1] = (u8)dx1;
        q[2] = (u8)-dy1;
        q[3] = (u8)dx2;
        q[4] = (u8)-dy2;
        qn = 5;
    }
    sent_buttons = buttons;
    return q[qpos++];
}
