/* Live changes to the running machine: one entry point for the control
 * socket, the window's hot keys and any front end, so they all change the
 * machine the same way and g_cfg always says what is fitted now. Runs on the
 * emulator thread between instructions, like control_poll. */
#include "emu.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

emu_config g_next;

void live_init(void)
{
    size_t n;
    const cfg_setting *t = config_settings(&n);
    config_defaults(&g_next);
    for (size_t i = 0; i < n; i++) config_copy(&g_next, &g_cfg, &t[i]);
}

bool live_pending(void)
{
    size_t n;
    const cfg_setting *t = config_settings(&n);
    for (size_t i = 0; i < n; i++) {
        if (t[i].flags & CFG_LIVE) continue;
        char a[1100], b[1100];
        config_format(&g_cfg, &t[i], a, sizeof a);
        config_format(&g_next, &t[i], b, sizeof b);
        if (strcmp(a, b)) return true;
    }
    return false;
}

live_result live_set(const char *key, const char *val, char *msg, size_t n)
{
    const cfg_setting *s = config_find(key);
    if (!s) { snprintf(msg, n, "unknown setting \"%s\"", key); return LIVE_FAILED; }
    if (!val) val = "";
    if (!(s->flags & CFG_LIVE)) {
        /* Hardware to change with the power off: kept for the next power cycle
         * (an empty value is the default). */
        char err[300], v[1100];
        if (!config_parse(&g_next, s, val, NULL, err, sizeof err)) { snprintf(msg, n, "%s", err); return LIVE_FAILED; }
        config_format(&g_next, s, v, sizeof v);
        snprintf(msg, n, "%s = %s at the next power cycle", key, *v ? v : "(none)");
        return LIVE_DONE;
    }
    if (!*val) { snprintf(msg, n, "%s needs a value", key); return LIVE_FAILED; }

    emu_config v; /* the new value, parsed and checked before the machine is touched */
    config_defaults(&v);
    char err[300];
    if (!config_parse(&v, s, val, NULL, err, sizeof err)) {
        snprintf(msg, n, "%s", err);
        config_free(&v);
        return LIVE_FAILED;
    }
    live_result r = LIVE_DONE;
    int unit = ssdcc_unit_number(key);
    if (unit >= 0) {
        const char *path = v.disk[unit];
        if (ssdcc_busy()) r = LIVE_WAIT; /* never split a block transfer across two images */
        else if (!ssdcc_change(unit, strcmp(path, "empty") ? path : NULL, msg, n)) r = LIVE_FAILED;
    } else if (!strncmp(key, "serial-", 7)) {
        int idx = key[7] == 'a' ? 0 : 1, ch = idx == 0 ? 1 : 0; /* SCC channel 1 is port A */
        const char *spec = v.serial[idx];
        serial_backend *nb;
        if ((!strcmp(spec, "mouse") || !strcmp(spec, "mouse:ms")) && mouse_attached())
            snprintf(msg, n, "the mouse is already plugged in"), r = LIVE_FAILED;
        else if (!(nb = serial_open(spec)))
            snprintf(msg, n, "cannot open \"%.200s\"", spec), r = LIVE_FAILED;
        else {
            serial_close(scc_plug(ch, nb));
            snprintf(msg, n, "serial %c: %s", idx ? 'B' : 'A', serial_describe(nb));
        }
    } else if (!strcmp(key, "crt-blur")) {
        if (v.crt_blur < 0) snprintf(msg, n, "crt-blur: off, sharp or soft"), r = LIVE_FAILED;
        else {
            g_crt = v.crt_blur != 0;
            g_crt_blur = v.crt_blur == 1;
            gui_display_changed();
            if (v.crt_blur && !g_crt) snprintf(msg, n, "crt-blur: the window cannot show the CRT look"), r = LIVE_FAILED;
            else snprintf(msg, n, "crt-blur: %s", val);
        }
    } else {
        snprintf(msg, n, "%s: no live handler", key); /* a table entry marked CFG_LIVE without code here */
        r = LIVE_FAILED;
    }
    if (r == LIVE_DONE) config_copy(&g_cfg, &v, s), config_copy(&g_next, &v, s);
    config_free(&v);
    return r;
}
