/* 6845 / 6545 CRT controller: registers plus the frame timing the OS needs
 * (a vertical sync pulse into VIA CA1 about every 20 ms).
 *
 * The emulator calls crtc_advance_line() once per scan line. A line is R0 + 1
 * characters of 533 ns (16 bits shifted out at 15 or 30 MHz), so 64 us with
 * the OS's R0 = 119 and less in MGR's high resolution modes.
 * Frame length = (R4 + 1) * (R9 + 1) + R5 lines; vsync starts at R7 * (R9 + 1)
 * and lasts 16 lines (fixed on the 6845).
 */
#include <string.h>

#include "emu.h"

static u8 regs[32];
static int sel;
static int line;
static unsigned long frames;

void crtc_reset(void) { /* registers survive a reset: the OS uses R14/R15 to detect warm resets */ line = 0; }

u8 crtc_reg(int n) { return regs[n & 31]; }
unsigned long crtc_frames(void) { return frames; }

u32 crtc_line_cycles(void)
{
    u32 chars = regs[0] + 1u;
    if (chars < 16) chars = 120; /* not programmed yet (power on): use the OS's value */
    return (u32)((u64)chars * CPU_HZ / 1875000u);
}

int crtc_frame_lines(void)
{
    int n = (regs[4] + 1) * (regs[9] + 1) + regs[5];
    return n > 0 ? n : 312;
}

u8 crtc_read(int rs)
{
    if (rs == 0) return 0; /* status register not wired up in this model */
    u8 r = (sel >= 12 && sel <= 17) ? regs[sel] : 0;
    if (g_log_io) emu_log("CRTC r R%d = %02x", sel, r);
    return r;
}

void crtc_write(int rs, u8 v)
{
    if (rs == 0) { sel = v & 31; return; }
    if (g_log_io) emu_log("CRTC w R%d <- %02x", sel, v);
    if (sel < 18) regs[sel] = v;
}

void crtc_advance_line(void)
{
    int total = crtc_frame_lines();
    int vs = regs[7] * (regs[9] + 1);
    if (++line >= total) { line = 0; frames++; }
    if (line == vs) via_set_ca2(true);
    else if (line == vs + 16 || (line == 0 && vs + 16 > total)) via_set_ca2(false);
}
