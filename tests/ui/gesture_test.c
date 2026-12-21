/*
 * gesture_test.c - which drag does what on the 320 x 480 touch screen.
 *
 * Builds the real htmlmain.c (its main() renamed, as tests/ui/preview_host.c
 * does) and checks the pure gesture rules the touch loop uses:
 *   gesture_classify   a sheet opens only from its edge strip (control center
 *                      from the status bar at the top, SMS list from the dot
 *                      strip at the bottom); a drag in the middle of a page
 *                      scrolls, swipes or does nothing; a diagonal drag is no
 *                      sheet; a drag inside the slop has not decided yet;
 *                      an open sheet closes by the reverse pull anywhere at its
 *                      scroll end (the SMS list also from the status bar);
 *                      a tall sheet scrolls first, from anywhere
 *   queued_sheet_ok    a stroke seen only after the release: stricter
 *   sheet_pull_decide  release: position, flick, pulled back from the deepest
 *                      point (cancel, as iOS Control Center)
 *   vel_get            release velocity over the last 90 ms, 0 after a rest
 *   ctrl_arm_decide    a slider / segmented control landed on is only armed:
 *                      horizontal takes it, vertical scrolls past it
 * and on the real pages: the back pill's tap band (about 80 x 46 px, near
 * misses go back, real links still win, none in a pulled sheet) and the
 * slider's touch band.
 *
 * usage: gesture_test   (run by tests/ui/ui_tests.sh)
 *
 * SPDX-License-Identifier: MIT
 */
#define main devui_main
#include "../../src/htmlmain.c"
#undef main

static uint16_t g_test_fb[320 * 480];
static int g_fail, g_checks;

static void check(int ok, const char *what)
{
    g_checks++;
    if (!ok) g_fail++;
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
}

#define HH 480

/* a top-level page (5 pages), scroll range maxs, at scroll */
static struct gesture_ctx top(int scroll, int maxs)
{
    struct gesture_ctx c = { HH, 0, 0, scroll, maxs, 5, 0 };
    return c;
}

static struct gesture_ctx in_sheet(int sheet, int scroll, int maxs)
{
    struct gesture_ctx c = { HH, sheet, 1, scroll, maxs, 5, 0 };
    return c;
}

static void classify_cases(void)
{
    struct gesture_ctx c;

    /* opening the control center: only from the top strip */
    c = top(0, 0);
    check(gesture_classify(10, 0, 40, &c) == GES_SHEET, "home: down from the status bar opens the control center");
    check(gesture_classify(40, 3, 40, &c) == GES_SHEET, "home: down from just under the status bar (y 40) opens it");
    check(gesture_classify(60, 0, 60, &c) == GES_NONE, "home: down from y 60 is no sheet");
    check(gesture_classify(240, 0, 120, &c) == GES_NONE, "home: down from the middle is no sheet (was: anywhere)");
    check(gesture_classify(400, 2, 50, &c) == GES_NONE, "home: down from the bottom is no sheet");

    c = top(0, 600);
    check(gesture_classify(240, 0, 60, &c) == GES_SCROLL, "scrolling page at its top: down in the middle scrolls (no sheet)");
    check(gesture_classify(12, 0, 60, &c) == GES_SHEET, "scrolling page at its top: down from the status bar opens it");
    c = top(200, 600);
    check(gesture_classify(12, 0, 60, &c) == GES_SHEET, "scrolled page: the status bar itself still opens it");
    check(gesture_classify(36, 0, 60, &c) == GES_SCROLL, "scrolled page: page content under the status bar scrolls");

    /* opening the SMS list: only from the bottom strip, at the end of the page */
    c = top(0, 0);
    check(gesture_classify(470, 0, -60, &c) == GES_SHEET, "home: up from the dot strip opens the SMS list");
    check(gesture_classify(300, 0, -60, &c) == GES_NONE, "home: up from the middle is no sheet (was: anywhere)");
    c = top(100, 600);
    check(gesture_classify(470, 0, -60, &c) == GES_SCROLL, "long page mid-way: up from the bottom scrolls, no sheet");
    c = top(600, 600);
    check(gesture_classify(470, 0, -60, &c) == GES_SHEET, "long page at its end: up from the dot strip opens it");
    check(gesture_classify(300, 0, -60, &c) == GES_SCROLL, "long page at its end: up from the middle stays a scroll, no sheet");

    /* axis lock */
    c = top(0, 0);
    check(gesture_classify(10, 30, 40, &c) == GES_NONE, "diagonal drag (37 deg) from the status bar: no sheet, no swipe");
    check(gesture_classify(10, 22, 40, &c) == GES_NONE, "29 deg off vertical: still no sheet");
    check(gesture_classify(10, 18, 40, &c) == GES_SHEET, "24 deg off vertical: a sheet");
    check(gesture_classify(10, 40, 20, &c) == GES_PAGE, "slanted horizontal drag from the status bar: page swipe");
    check(gesture_classify(240, -40, 30, &c) == GES_PAGE, "37 deg off horizontal in the middle: page swipe");
    check(gesture_classify(240, -40, 36, &c) == GES_NONE, "42 deg: neither swipe nor sheet");
    check(gesture_classify(10, 3, 5, &c) == GES_PENDING, "inside the slop (6 px): not decided yet");
    check(gesture_classify(10, 0, 7, &c) == GES_PENDING, "7 px straight down: not decided yet");
    c = top(0, 600);
    check(gesture_classify(240, 20, 30, &c) == GES_SCROLL, "34 deg off vertical on a long page: a scroll");

    /* closing */
    c = in_sheet(SHEET_CONTROL, 0, 0);
    check(gesture_classify(240, 0, -60, &c) == GES_SHEET, "control center: up anywhere closes it");
    check(gesture_classify(240, 0, 60, &c) == GES_NONE, "control center: down does nothing");
    check(gesture_classify(240, -40, 10, &c) == GES_NONE, "control center: no page swipe inside a sheet");
    c = in_sheet(SHEET_CONTROL, 0, 200);
    check(gesture_classify(240, 0, -60, &c) == GES_SCROLL, "tall control center not at its end: up scrolls");
    check(gesture_classify(470, 0, -60, &c) == GES_SCROLL, "tall control center at its top: up from the bottom scrolls it (no close)");
    c = in_sheet(SHEET_CONTROL, 200, 200);
    check(gesture_classify(240, 0, -60, &c) == GES_SHEET, "tall control center at its end: up anywhere closes it");
    c = in_sheet(SHEET_SMS, 0, 400);
    check(gesture_classify(240, 0, 60, &c) == GES_SHEET, "SMS list at its top: down anywhere closes it");
    c = in_sheet(SHEET_SMS, 150, 400);
    check(gesture_classify(240, 0, 60, &c) == GES_SCROLL, "SMS list scrolled: down in the middle scrolls");
    check(gesture_classify(10, 0, 60, &c) == GES_SHEET, "SMS list scrolled: down from the status bar closes it");
    check(gesture_classify(34, 0, 60, &c) == GES_SCROLL, "SMS list scrolled: down from its first content rows scrolls");

    /* second-level pages */
    c = (struct gesture_ctx){ HH, 0, 1, 0, 0, 5, 1 };
    check(gesture_classify(10, 0, 60, &c) == GES_NONE, "subpage: down from the status bar opens no sheet");
    check(gesture_classify(200, 30, 4, &c) == GES_BACK, "subpage, from the left edge: right swipe goes back");
    check(gesture_classify(200, -30, 4, &c) == GES_NONE, "subpage: left swipe is nothing");
    c.back_ok = 0;
    check(gesture_classify(200, 30, 4, &c) == GES_NONE, "subpage, not from the edge: right swipe is nothing");
    /* a key pressed with a sideways wobble on a second-level page (wifiedit / smsnew / simpin keyboards) */
    check(gesture_classify(300, 10, 3, &c) == GES_NONE && tap_still_possible(10, 3),
          "subpage: a 10 px sideways wobble is no drag and still a tap (r52 kept it)");
    check(!tap_still_possible(14, 3), "past the 14 px tap radius it is no longer a tap");
}

static void queued_cases(void)
{
    check(queued_sheet_ok(10, 10, 80, HH, 0, 0, 0, 0), "queued stroke: 80 px straight down from the status bar opens");
    check(!queued_sheet_ok(10, 30, 80, HH, 0, 0, 0, 0), "queued stroke: 20 deg off vertical does not");
    check(!queued_sheet_ok(10, 0, 60, HH, 0, 0, 0, 0), "queued stroke: 60 px is too short");
    check(!queued_sheet_ok(240, 0, 120, HH, 0, 0, 0, 0), "queued stroke: from the middle does not");
    check(queued_sheet_ok(470, 0, -90, HH, 0, 0, 0, 0), "queued stroke: up from the dot strip opens the SMS list");
    check(queued_sheet_ok(240, 0, -90, HH, SHEET_CONTROL, 1, 0, 0), "queued stroke: up anywhere closes the control center");
}

static void decide_cases(void)
{
    check(sheet_pull_decide(200, 200, 0.f, HH), "release: held at 200 px (42%): opens");
    check(!sheet_pull_decide(100, 100, 0.f, HH), "release: held at 100 px (21%): springs back (was: 60 px opened)");
    check(sheet_pull_decide(100, 100, 700.f, HH), "release: 100 px with a flick on: opens");
    check(!sheet_pull_decide(16, 16, 900.f, HH), "release: a 16 px twitch is no flick");
    check(sheet_pull_decide(130, 130, 200.f, HH), "release: 130 px still moving: projected past 30%, opens");
    check(!sheet_pull_decide(300, 300, -700.f, HH), "release: 300 px but flicked back: cancels");
    check(!sheet_pull_decide(300, 340, -50.f, HH), "release: pulled to 340 then 40 px back: cancels (iOS)");
    check(!sheet_pull_decide(300, 340, 0.f, HH), "release: pulled back then held: cancels");
    check(sheet_pull_decide(300, 310, 0.f, HH), "release: a 10 px wobble at 300 px: opens");
    check(sheet_pull_decide(300, 340, 300.f, HH), "release: pulled back but going on again: opens");
}

static void velocity_cases(void)
{
    struct vel_track v;
    float s;
    vel_reset(&v);
    check(vel_get(&v, 100) == 0.f, "velocity: no samples, 0");
    for (int i = 0; i <= 10; i++) vel_push(&v, 1000 + i * 10, i * 5);   /* 5 px / 10 ms */
    s = vel_get(&v, 1100);
    check(s > 450.f && s < 550.f, "velocity: 5 px every 10 ms is 500 px/s");
    s = vel_get(&v, 1100 + VEL_STALE_MS + 1);
    check(s == 0.f, "velocity: a finger that rested before letting go has none");
    vel_reset(&v);
    for (int i = 0; i <= 20; i++) vel_push(&v, 2000 + i * 10, i < 15 ? i * 10 : 140 - (i - 14) * 15);
    s = vel_get(&v, 2200);
    check(s < -300.f, "velocity: the last 90 ms decide (a pull turned back is negative)");
    vel_reset(&v);
    vel_push(&v, 3000, 0);
    vel_push(&v, 3000, 30);
    check(vel_get(&v, 3000) == 0.f, "velocity: one timestamp is no velocity");
    /* the touch loop pushes every tick (2 ms), moved or not */
    vel_reset(&v);
    for (int t = 0; t <= 100; t += 2) vel_push(&v, 4000 + t, (t / 10) * 5);   /* the finger moves 5 px every 10 ms */
    s = vel_get(&v, 4100);
    check(s > 400.f && s < 600.f, "velocity: pushed every 2 ms tick, moving 5 px / 10 ms: about 500 px/s (the ring spans real time)");
    for (int t = 102; t <= 300; t += 2) vel_push(&v, 4000 + t, 50);       /* then rests 200 ms */
    check(vel_get(&v, 4300) == 0.f, "velocity: pushed every tick while resting 200 ms: none (stale)");
}

static void ctrl_cases(void)
{
    check(ctrl_arm_decide(3, 2) == CTRL_WAIT, "armed slider: 4 px: waits");
    check(ctrl_arm_decide(10, 3) == CTRL_TAKE, "armed slider: horizontal 10 px takes it");
    check(ctrl_arm_decide(-8, -8) == CTRL_TAKE, "armed slider: 45 deg takes it");
    check(ctrl_arm_decide(3, 12) == CTRL_RELEASE, "armed slider: vertical 12 px scrolls past it, value untouched");
    check(ctrl_arm_decide(0, -12) == CTRL_RELEASE, "armed segment: an upward drag scrolls past it");
}

static void page_cases(drm_disp_t *d)
{
    int bx, by, bw, bh;
    char what[200];

    subpage_close();
    g_scroll = 0;
    check(subpage_open("wifi.html"), "wifi.html opens as a second-level page");
    invalidate_render_html_cache();
    render(d, active_page_path());
    check(html_view_rect(".subback", &bx, &by, &bw, &bh), "the back pill is laid out");
    snprintf(what, sizeof what, "back pill %dx%d at %d,%d; tap band %dx%d",
             bw, bh, bx, by, bx + bw + SUBBACK_SLOP_X, by + bh + SUBBACK_SLOP_Y - DEVUI_EXT_STATUSBAR_H);
    check(bx + bw + SUBBACK_SLOP_X >= 72 && by + bh + SUBBACK_SLOP_Y - DEVUI_EXT_STATUSBAR_H >= 44, what);
    check(!strcmp(tap_action(bx + bw / 2, by + bh / 2), "act:backfunc"), "a tap on the pill goes back");
    check(!strcmp(tap_action(2, DEVUI_EXT_STATUSBAR_H + 2), "act:backfunc"), "a tap in the corner above-left of the pill goes back");
    check(!strcmp(tap_action(bx + bw + 8, by + bh + 2), "act:backfunc"), "a tap just right of / below the pill goes back");
    check(strcmp(tap_action(bx + bw / 2, 8), "act:backfunc") != 0, "a tap on the status bar does not");
    check(strcmp(tap_action(200, 300), "act:backfunc") != 0, "a tap in the page does not");
    check(strcmp(tap_action(bx + bw + SUBBACK_SLOP_X + 4, by + bh / 2), "act:backfunc") != 0, "a tap on the title does not");

    subpage_close();
    check(subpage_open("control.html"), "control.html opens");
    g_sheet = SHEET_CONTROL;            /* pulled out as a sheet: no back pill */
    invalidate_render_html_cache();
    render(d, active_page_path());
    check(strcmp(tap_action(20, 40), "act:backfunc") != 0, "pulled sheet: the corner is not a back button");
    check(html_view_rect("#bright-bar", &bx, &by, &bw, &bh), "the brightness slider is laid out");
    snprintf(what, sizeof what, "brightness slider %d px tall, touch band %d px", bh, bh + 2 * CTRL_HIT_PX);
    check(bh + 2 * CTRL_HIT_PX >= 36, what);
    check(html_view_rect(".sheet-hint .grab", &bx, &by, &bw, &bh) && bw >= 30, "pulled control center shows its grabber pill");
    subpage_close();

    check(subpage_open("sms.html"), "sms.html opens");
    g_sheet = SHEET_SMS;
    invalidate_render_html_cache();
    render(d, active_page_path());
    check(html_view_rect(".subtop .grab", &bx, &by, &bw, &bh) && by < TOP_PULL_ZONE_PX,
          "pulled SMS list shows its grabber pill in the top strip that closes it");
    subpage_close();
    g_sheet = 0;
    invalidate_render_html_cache();
    render(d, g_pages[0]);
}

int main(void)
{
    drm_disp_t disp = { .fd = -1, .fb = g_test_fb, .width = 320, .height = 480,
                        .pitch = 640, .pitch_px = 320 };

    classify_cases();
    queued_cases();
    decide_cases();
    velocity_cases();
    ctrl_cases();

    paths_init();
    device_init();
    scan_pages();
    if (g_npages == 0) { fprintf(stderr, "no pages in %s\n", UI_DIR); return 1; }
    g_panel_rot = 0;
    html_view_init(disp.fb, disp.width, disp.height, disp.pitch_px, 0, resolve_ui_font());
    html_view_set_uidir(UI_DIR);
    (void)data_backend_init();
    (void)data_backend_commit_latest();
    if (device_update(data_model_tag())) scan_pages();
    page_cases(&disp);

    data_backend_close();
    printf("gesture_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
