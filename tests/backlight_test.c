/*
 * backlight_test.c - src/backlight.c on a directory of plain files (BL_DIR "bl"): a page that needs light gets it, and
 * the user's level is neither lost nor changed.
 *
 * SPDX-License-Identifier: MIT
 */
#include "backlight.h"
#include <stdio.h>
#include <sys/stat.h>

static int fails;
static void put(const char *p, int v) { FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%d", v); fclose(f); } }
static void is(int got, int want, const char *what) { if (got != want) { fails++; printf("FAIL %s: %d, not %d\n", what, got, want); } }

int main(void)
{
    mkdir("bl", 0755);
    put("bl/max_brightness", 255); put("bl/brightness", 40);
    backlight_init();
    backlight_least(216);
    is(backlight_hw_level(), 216, "brighter for the page");
    is(backlight_get(), 40, "the user's level as before");
    backlight_set(60);
    is(backlight_hw_level(), 216, "a lower level set meanwhile waits");
    backlight_set(240);
    is(backlight_hw_level(), 240, "a higher one shows");
    backlight_set(60);
    backlight_least(0);
    is(backlight_hw_level(), 60, "and back");
    backlight_least(216); backlight_fade_off();
    is(backlight_hw_level(), 0, "dark");
    backlight_least(0);
    is(backlight_hw_level(), 0, "over while dark: stays dark");
    backlight_fade_on();
    is(backlight_hw_level(), 60, "lit again at the user's level");
    backlight_least(216); backlight_off(); backlight_least(0); backlight_on();
    is(backlight_hw_level(), 60, "the same without the fade");
    printf("backlight_test: %d failed\n", fails);
    return fails != 0;
}
