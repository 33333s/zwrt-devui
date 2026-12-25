/*
 * lock_overlay_test.c - locking leaves no dialog over the lock screen.
 *
 * Builds the real htmlmain.c (its main() renamed, as tests/ui/preview_host.c
 * does) against an in-memory framebuffer.  For a message dialog, a band-lock
 * dialog and the signal settings dialog: open it on page 1, lock (enter_lock(0)
 * as the power key, screen off and the idle minute do), and check that the
 * dialog state is gone, that the locked preview is drawn exactly as with
 * nothing open ("长按解锁" visible), and that the PIN pad gets its taps.
 * Also: a dialog left set by anything else is still never drawn over the lock
 * screen, a pulled sheet closes while an ordinary subpage stays, and armed
 * taps are disarmed.
 *
 * usage: lock_overlay_test   (run by tests/ui/ui_tests.sh)
 *
 * SPDX-License-Identifier: MIT
 */
#define main devui_main
#include "../../src/htmlmain.c"
#undef main

#define SBAR_ROWS 28   /* the status bar (clock) is left out of the comparisons */

static uint16_t g_test_fb[320 * 480];
static uint16_t g_ref[320 * 480], g_got[320 * 480], g_plain[320 * 480];
static int g_fail, g_checks;

static void check(int ok, const char *what)
{
    g_checks++;
    if (!ok) g_fail++;
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
}

static void snap(const drm_disp_t *d, uint16_t *buf)
{
    memcpy(buf, d->fb + (size_t)SBAR_ROWS * d->pitch_px,
           (size_t)(d->height - SBAR_ROWS) * d->pitch_px * sizeof(uint16_t));
}

static int same(const drm_disp_t *d, const uint16_t *a, const uint16_t *b)
{
    return !memcmp(a, b, (size_t)(d->height - SBAR_ROWS) * d->pitch_px * sizeof(uint16_t));
}

static void draw(drm_disp_t *d, const char *path, uint16_t *buf)
{
    invalidate_render_html_cache();
    render(d, path);
    snap(d, buf);
}

/* nothing open, nothing armed (what a clean start looks like) */
static void clear_all(void)
{
    g_lock_state = 0; g_lock_hold = 0; g_pin[0] = 0;
    g_modal = 0; g_sms_open = -1; g_sms_scroll = g_sms_scroll_max = 0;
#ifdef DEVUI_PLAIN_OPENWRT
    g_sms_del_armed = -1;
#endif
    g_pwr_confirm = 0; g_ota_confirm_until = 0; g_st_home_open = 0;
    subpage_close();
    g_cur = 0; g_scroll = 0;
}

/* the locked preview with nothing ever opened (page 1, lock glyph, "长按解锁") */
static void locked_reference(drm_disp_t *d, uint16_t *buf)
{
    clear_all();
    g_lock_state = 1;
    draw(d, g_pages[0], buf);
}

/* render the locked preview now and compare with a fresh reference (twice, in
 * case a data refresh or the clock moved in between) */
static int locked_matches_reference(drm_disp_t *d)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        draw(d, g_pages[0], g_got);
        int lock = g_lock_state, modal = g_modal;
        long sms = g_sms_open;
        locked_reference(d, g_ref);
        g_lock_state = lock; g_modal = modal; g_sms_open = sms;
        if (same(d, g_got, g_ref)) return 1;
    }
    return 0;
}

/* a tap anywhere on the PIN pad that reaches a digit key */
static int pad_takes_taps(drm_disp_t *d, const char *lock_path)
{
    invalidate_render_html_cache();
    render(d, lock_path);
    for (int y = SBAR_ROWS; y < d->height; y += 6)
        for (int x = 0; x < d->width; x += 6) {
            const char *a = html_view_click((float)x, (float)y);
            if (a && !strncmp(a, "act:pin:", 8) && a[8] >= '0' && a[8] <= '9') return 1;
        }
    return 0;
}

static void open_sms(void)
{
    snprintf(g_sms_num, sizeof g_sms_num, "10086");
    snprintf(g_sms_date, sizeof g_sms_date, "12-07 09:30");
    snprintf(g_sms_text, sizeof g_sms_text, "您的验证码是 123456，5 分钟内有效。");
    g_sms_open = 100003;
#ifdef DEVUI_PLAIN_OPENWRT
    g_sms_del_armed = 100003;      /* delete asked once */
    g_sms_del_until = millis() + 4000;
#endif
}

static void lock_case(drm_disp_t *d, const char *lock_path, const char *name, int modal)
{
    char what[160];

    /* page 1 unlocked, plain and with the dialog: the dialog is really drawn */
    clear_all();
    draw(d, g_pages[0], g_plain);
    if (modal) g_modal = modal; else open_sms();
    draw(d, g_pages[0], g_got);
    snprintf(what, sizeof what, "%s: the dialog is drawn over page 1 unlocked", name);
    check(!same(d, g_plain, g_got), what);

    /* the screen locks */
    g_pwr_confirm = 2;
    g_st_home_open = 1;
    g_ota_confirm_until = millis() + 4000;
    enter_lock(0);
    snprintf(what, sizeof what, "%s: enter_lock(0) clears the dialog state", name);
    check(g_lock_state == 1 && g_modal == 0 && g_sms_open == -1 && g_sms_scroll == 0 &&
#ifdef DEVUI_PLAIN_OPENWRT
          g_sms_del_armed == -1 &&
#endif
          g_pwr_confirm == 0 && g_st_home_open == 0 && g_ota_confirm_until == 0, what);
    snprintf(what, sizeof what, "%s: the locked preview is drawn as with nothing open (\"长按解锁\")", name);
    check(locked_matches_reference(d), what);

    /* with a PIN, a swipe opens the pad (as the touch loop does): its keys take the taps */
    clear_all();
    snprintf(g_pin, sizeof g_pin, "1234");
    if (modal) g_modal = modal; else open_sms();
    enter_lock(0);
    g_lock_state = 3; g_pin_entry[0] = 0; g_lock_err = 0; g_scroll = 0;
    snprintf(what, sizeof what, "%s: after locking, the PIN pad's keys take the taps", name);
    check(pad_takes_taps(d, lock_path), what);
    g_pin[0] = 0;
}

/* a dialog set some other way while locked is still not drawn and takes no taps */
static void guard_case(drm_disp_t *d, const char *lock_path, const char *name, int modal)
{
    char what[160];

    locked_reference(d, g_ref);
    g_lock_state = 1;
    if (modal) g_modal = modal; else open_sms();
    draw(d, g_pages[0], g_got);
    snprintf(what, sizeof what, "%s set while locked: not drawn over the locked preview", name);
    check(same(d, g_got, g_ref), what);

    snprintf(g_pin, sizeof g_pin, "1234");
    g_lock_state = 3;
    snprintf(what, sizeof what, "%s set while locked: the PIN pad still takes the taps", name);
    check(pad_takes_taps(d, lock_path), what);
    clear_all();
}

static int pin(const char *digits, uint32_t t)      /* 1 when the last one started it over */
{
    char k[2] = ""; int r = 0;
    for (; *digits; digits++, t += 400) { k[0] = *digits; r = pin_key(k, t); }
    return r;
}
/* setting a PIN takes it twice; unlocking is as it was */
static void pin_cases(drm_disp_t *d, const char *lock_path)
{
    snprintf(g_lockpin_file, sizeof g_lockpin_file, "/dev/null");
    clear_all(); enter_lock(1);
    check(strstr(page_html(lock_path), "设置锁屏密码") != NULL, "a new PIN is asked for");
    check(pin("2580", 1000) == 1 && g_lock_state == 2 && !g_pin[0] && !g_pin_entry[0], "typed once: not taken yet");
    invalidate_render_html_cache(); check(strstr(page_html(lock_path), "再输一次") != NULL, "asked once more");
    check(pin_key("0", 1000 + 3 * 400 + 100) == 0 && !g_pin_entry[0], "the last digit bouncing is not the first of the next time");
    pin("25", 4000); pin_key("del", 5000); check(!strcmp(g_pin_entry, "2") && g_pin_first[0], "delete takes one digit back");
    pin_key("del", 5100);
    check(pin("2581", 6000) == 1 && g_lock_state == 2 && !g_pin[0] && !g_pin_first[0], "not the same: from the start");
    invalidate_render_html_cache(); check(strstr(page_html(lock_path), "两次不一致，重新设置") != NULL, "and said");
    invalidate_render_html_cache(); render(d, lock_path); check(pad_takes_taps(d, lock_path), "with the pad in place");
    pin("1", 9000); check(!g_pin_miss, "until the next digit"); pin_key("del", 9100);
    pin("1234", 10000); check(pin("1234", 13000) == 1 && g_lock_state == 0 && !strcmp(g_pin, "1234") && !g_pin_first[0] && !g_pin_entry[0], "twice the same: set, nothing left behind");
    g_lock_state = 3; pin("1111", 20000);
    check(g_lock_state == 3 && g_lock_err, "unlocking: a wrong one");
    pin("1234", 23000); check(g_lock_state == 0, "unlocking: once is enough");
    clear_all(); enter_lock(1); pin("4321", 30000); enter_lock(1);
    check(!g_pin_first[0] && !g_pin_entry[0], "left half way: forgotten");
    clear_all();
}

int main(void)
{
    drm_disp_t disp = { .fd = -1, .fb = g_test_fb, .width = 320, .height = 480,
                        .pitch = 640, .pitch_px = 320 };
    char lock_path[300];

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
    {
        static aux_sample_t a;
        aux_collect(&a, millis());
        g_aux = a;
        g_aux_gen++;
        aux_apply();
    }
    snprintf(lock_path, sizeof lock_path, "%s/lockscreen.html", UI_DIR);

    /* the reference itself: the lock glyph and its hint are drawn, the pad takes taps */
    clear_all();
    draw(&disp, g_pages[0], g_plain);
    locked_reference(&disp, g_ref);
    check(!same(&disp, g_plain, g_ref), "the locked preview differs from page 1 unlocked (lock glyph)");
    clear_all();
    snprintf(g_pin, sizeof g_pin, "1234");
    g_lock_state = 3;
    check(pad_takes_taps(&disp, lock_path), "the PIN pad takes taps with nothing open");
    clear_all();

    lock_case(&disp, lock_path, "message dialog", 0);
    lock_case(&disp, lock_path, "5G SA band dialog", 1);
    lock_case(&disp, lock_path, "LTE band dialog", 3);
    if (SIG_SETTINGS)                     /* no signal settings dialog on plain OpenWrt (sig_settings_test) */
        lock_case(&disp, lock_path, "signal settings dialog", 4);

    guard_case(&disp, lock_path, "message dialog", 0);
    guard_case(&disp, lock_path, "band dialog", 2);

    /* sheets and subpages */
    clear_all();
    if (subpage_open("sms.html")) {
        g_sheet = SHEET_SMS;           /* pulled up from the bottom edge */
        enter_lock(0);
        check(!g_subpage[0] && !g_sheet, "a pulled sheet (messages) is closed by locking");
    }
    clear_all();
    if (subpage_open("wifi.html")) {
        enter_lock(0);
        check(!strcmp(g_subpage, "wifi.html") && !g_sheet, "an ordinary subpage stays and comes back on unlock");
    }
    clear_all();
    enter_lock(1);
    check(g_lock_state == 2, "enter_lock(1) still opens the PIN setup pad");
    if (dev_is_tf()) {
        snprintf(g_lockpin_file, sizeof g_lockpin_file, "/dev/null");
        check(pin("2580", 1000) == 1 && !g_lock_state && !strcmp(g_pin, "2580"), "TOPFLOW: a new PIN once, as before");
        clear_all();
    } else pin_cases(&disp, lock_path);
#ifdef DEVUI_PLAIN_OPENWRT
    clear_all(); enter_lock(0); home_wifi_tap();
    check(g_lock_state == 1 && !g_subpage[0], "locked: the devices on the home page lead nowhere");
    clear_all();
    {   /* the unlock button: clear of the cards above it */
        int x, y, w, h;
        render(&disp, g_pages[0]);
        check(html_view_rect_nth(".home-fact", 0, &x, &y, &w, &h) > 0 && y + h <= 440, "the unlock button is clear of the cards");
    }
#endif
    clear_all();

    data_backend_close();
    printf("lock_overlay_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
