/* What goes to sleep while the screen is dark (see panel_power in htmlmain.c).
 *   0  nothing (backlight off, a black frame)
 *   1  the touch controller (sitronix ts_suspend), or without that driver the touch screen's input device (inhibited)
 *   2  as 1, and the panel too (DRM DPMS off)
 * DEVUI_PANEL_SLEEP 0 / 1 / 2 decides where it is set.  Unset: 1 wherever the touch screen can be quietened - with the
 * sitronix driver (5.15: its ESD monitor resets the LCD when the panel sleeps under a running touch driver) and without
 * it where the touch input can be inhibited (6.12), because DPMS on takes ~0.67 s in the panel driver and the screen
 * lights that much later.  Without the sitronix driver DEVUI_PANEL_DPMS=1 asks for 2 (the panel asleep as well).  With
 * neither way to quiet the touch screen: 0. */
#ifndef DEVUI_PANEL_POLICY_H
#define DEVUI_PANEL_POLICY_H

static inline int panel_sleep_mode(const char *env_sleep, const char *env_dpms, int have_ts_suspend, int have_inhibit)
{
    int set = env_sleep && env_sleep[0] >= '0' && env_sleep[0] <= '2';
    int mode = set ? env_sleep[0] - '0' : 1;
    if (!have_ts_suspend && !have_inhibit) return 0;
    if (!set && !have_ts_suspend && env_dpms && env_dpms[0] == '1' && !env_dpms[1]) mode = 2;
    return mode;
}

#endif
