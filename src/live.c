/* Live changes to the running machine: one entry point for the control
 * socket, the window's hot keys and any front end, so they all change the
 * machine the same way and g_cfg always says what is fitted now. Runs on the
 * emulator thread between instructions, like control_poll. */
#include "emu.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

live_result live_set(const char *key, const char *val, char *msg, size_t n)
{
    const cfg_setting *s = config_find(key);
    if (!s) { snprintf(msg, n, "unknown setting \"%s\"", key); return LIVE_FAILED; }
    if (!(s->flags & CFG_LIVE)) {
        snprintf(msg, n, "%s only takes effect at power on (save the settings and restart)", key);
        return LIVE_FAILED;
    }
    if (!val || !*val) { snprintf(msg, n, "%s needs a value", key); return LIVE_FAILED; }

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
    if (r == LIVE_DONE) config_copy(&g_cfg, &v, s);
    config_free(&v);
    return r;
}
