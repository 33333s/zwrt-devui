/*
 * sig_settings_test.c - the signalling switches only where they do something.
 *
 * Builds the real htmlmain.c (its main() renamed).  On plain OpenWrt (the ubus
 * backend, DEVUI_PLAIN_OPENWRT) nothing reads or decodes signalling, so: a
 * devui.conf with sig_read=1 / sig_parse=1 leaves both off, 01a-cell.html is
 * never a page (even with g_sig_parse set), the system page has no 高级设置
 * card, the functions page no 信令读取 tile, act:openmodal:sig opens nothing,
 * and a signal settings dialog is never drawn nor takes taps.  With datad all
 * of it stays as before.
 *
 * usage: SIG_TEST_UI=<copy of ui with 01a-cell.html> sig_settings_test   (run by tests/ui/ui_tests.sh)
 *
 * SPDX-License-Identifier: MIT
 */
#define main devui_main
#include "../../src/htmlmain.c"
#undef main

static uint16_t g_test_fb[320 * 480];
static int g_fail, g_checks;

#ifdef DEVUI_PLAIN_OPENWRT
#define WANT 0                  /* hidden */
#define BUILD "plain OpenWrt"
#else
#define WANT 1                  /* as before */
#define BUILD "datad"
#endif

static void check(int ok, const char *what)
{
    g_checks++;
    if (!ok) g_fail++;
    printf("%s [%s] %s\n", ok ? "ok  " : "FAIL", BUILD, what);
}

static int has_page(const char *name)
{
    for (int i = 0; i < g_npages; i++) {
        const char *b = strrchr(g_pages[i], '/');
        if (!strcmp(b ? b + 1 : g_pages[i], name)) return 1;
    }
    return 0;
}

/* the page as it is drawn (tokens filled) */
static int page_has(const char *page, const char *text)
{
    char path[300];
    snprintf(path, sizeof path, "%s/%s", UI_DIR, page);
    invalidate_render_html_cache();
    const char *html = page_html(path);
    return html && strstr(html, text) != NULL;
}

/* a tap anywhere on the screen that reaches act */
static int tap_reaches(const drm_disp_t *d, const char *act)
{
    for (int y = 0; y < d->height; y += 4)
        for (int x = 0; x < d->width; x += 4) {
            const char *a = html_view_click((float)x, (float)y);
            if (a && !strcmp(a, act)) return 1;
        }
    return 0;
}

int main(void)
{
    drm_disp_t disp = { .fd = -1, .fb = g_test_fb, .width = 320, .height = 480,
                        .pitch = 640, .pitch_px = 320 };
    const char *ui = getenv("SIG_TEST_UI");
    char path[300];

    paths_init();
    if (ui && ui[0]) snprintf(g_ui_dir, sizeof g_ui_dir, "%s", ui);
    device_init();
    g_panel_rot = 0;
    html_view_init(disp.fb, disp.width, disp.height, disp.pitch_px, 0, resolve_ui_font());
    html_view_set_uidir(UI_DIR);
    (void)data_backend_init();
    (void)data_backend_commit_latest();
    (void)device_update(data_model_tag());

    /* the switches as a devui.conf leaves them */
    snprintf(g_conf_file, sizeof g_conf_file, "%s/devui.conf.test", UI_DIR);
    FILE *f = fopen(g_conf_file, "w");
    if (!f) { perror(g_conf_file); return 1; }
    fprintf(f, "sig_read=1\nsig_parse=1\n");
    fclose(f);
    g_sig_read = g_sig_parse = 0;
    load_conf();
    remove(g_conf_file);
    check(g_sig_read == WANT && g_sig_parse == WANT,
          WANT ? "devui.conf sig_read=1 sig_parse=1: both on" : "devui.conf sig_read=1 sig_parse=1: both stay off");

    /* g_sig_parse set however it was: the page list and the decoded cards */
    snprintf(path, sizeof path, "%s/01a-cell.html", UI_DIR);
    check(access(path, R_OK) == 0, "the test ui has a 01a-cell.html");
    g_sig_read = g_sig_parse = 1;
    scan_pages();
    check(has_page("01a-cell.html") == WANT,
          WANT ? "with sig_parse 01a-cell.html is a page" : "01a-cell.html is never a page, even with g_sig_parse set");
    check(has_page("01-signal.html") && has_page("06-system.html"), "the signal and system pages are there");
    check(signal_live_enabled() == WANT,
          WANT ? "decoded signalling cards on with sig_parse" : "decoded signalling cards off (nothing decodes here)");

    /* what the pages show */
    check(page_has("06-system.html", "act:openmodal:sig") == WANT,
          WANT ? "system page: the 高级设置 card" : "system page: no 高级设置 card");
    check(!page_has("06-system.html", "{{") && !page_has("02-functions.html", "{{"), "no token left unfilled");
    check(page_has("02-functions.html", "act:sub:cell.html") == WANT,
          WANT ? "functions page: the 信令读取 tile" : "functions page: no 信令读取 tile");
    check(page_has("02-functions.html", "act:sub:sms.html") && page_has("02-functions.html", "act:sub:lock.html"),
          "functions page: the other tiles stay");

    /* the dialog */
    check(modal_for("sig") == (WANT ? 4 : 0), WANT ? "act:openmodal:sig opens the signal settings" :
                                                     "act:openmodal:sig opens nothing");
    check(modal_for("sa") == 1 && modal_for("nsa") == 2 && modal_for("lte") == 3, "the band-lock dialogs open as before");
    g_lock_state = 0;
    g_modal = 4;                                 /* set however it was */
    check(modal_visible() == WANT, WANT ? "the signal settings dialog is drawn" : "a signal settings dialog is never drawn");
    snprintf(path, sizeof path, "%s/06-system.html", UI_DIR);
    invalidate_render_html_cache();
    render(&disp, path);
    check(tap_reaches(&disp, "act:sigparse") == WANT,
          WANT ? "解析信令 takes taps in the dialog" : "no 解析信令 switch to tap (dialog hidden)");
    check(tap_reaches(&disp, "act:sigread") == WANT,
          WANT ? "读取信令 takes taps in the dialog" : "no 读取信令 switch to tap (dialog hidden)");
    g_modal = 1;
    check(modal_visible(), "a band-lock dialog is still drawn");
    g_modal = 0;

    data_backend_close();
    printf("sig_settings_test [%s]: %d checks, %d failed\n", BUILD, g_checks, g_fail);
    return g_fail ? 1 : 0;
}
