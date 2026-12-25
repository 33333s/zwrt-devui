/*
 * season_none_test.c - a release without holiday decorations (include/season.h built with SEASON_NONE): nothing is drawn,
 * the system page has no card for them, and an earlier setting does no harm.
 * SPDX-License-Identifier: MIT
 */
#define SEASON_THEME 0
#define main devui_main
#include "../../src/htmlmain.c"
#undef main

#define N (320 * 480)
static uint16_t g_test_fb[N];
static int g_fail, g_checks;
static void check(int ok, const char *what) { g_checks++; if (!ok) { g_fail++; printf("FAIL %s\n", what); } }
static void put(const char *path, const char *text) { FILE *f = fopen(path, "w"); if (f) { fputs(text, f); fclose(f); } }
static int logged(const char *path, const char *what)
{
    char b[4096]; FILE *f = fopen(path, "r"); size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0;
    if (f) fclose(f);
    b[n] = 0;
    return strstr(b, what) != NULL;
}

int main(void)
{
    drm_disp_t D = { .fd = -1, .fb = g_test_fb, .width = 320, .height = 480, .pitch = 640, .pitch_px = 320 };
    static const char *const old[] = { "on", "off", "auto", "" };
    static const char *const subs[] = { "control.html", "wifi.html", "glass.html" };
    const char *dir = getenv("SEASON_TEST_DIR");
    char conf[300], log[300], uci[300], v[128];

    if (!dir) dir = "/tmp";
    snprintf(conf, sizeof conf, "%s/sdx75theme", dir); snprintf(log, sizeof log, "%s/log", dir); snprintf(uci, sizeof uci, "%s/uci", dir);
    setenv("DEVUI_SEASON_CONF", conf, 1); setenv("MOCK_LOG", log, 1); setenv("MOCK_UCI", uci, 1);
    remove(log);
    paths_init();
    g_dev = getenv("MOCK_TOPFLOW") ? DEV_TOPFLOW : DEV_U60; g_dev_forced = 1;
    scan_pages();
    g_panel_rot = 0;
    html_view_init(g_test_fb, 320, 480, 320, 0, resolve_ui_font());
    html_view_set_uidir(UI_DIR);
    data_backend_init(); data_backend_commit_latest();
    for (size_t k = 0; k < sizeof old / sizeof old[0]; k++) {
        snprintf(v, sizeof v, "sdx75theme.season.mode=%s\n", old[k]); put(uci, v);
        snprintf(v, sizeof v, "config season 'season'\n\toption mode '%s'\n", old[k]); put(conf, v);
        season_sync();
        check(!season_changed() && !season_stamp(), "an earlier setting: nothing");
        season_set(k % 2); season_sync();
        check(!logged(log, "sdx75theme") && !season_stamp(), "an old action: nothing drawn, nothing written");
        for (int i = 0; i < g_npages + 3; i++) {
            const char *p = i < g_npages ? g_pages[i] : NULL;
            if (!p) { if (!subpage_open(subs[i - g_npages])) continue; p = active_page_path(); } else g_cur = i;
            invalidate_render_html_cache(); render(&D, p);
            const char *h = page_html(p);
            check(h && !strstr(h, "season") && !strstr(h, "SEASON") && !strstr(h, "节日"), "no word of it on the page");
            int made = g_csnows;
            for (int j = 0; j < NSP; j++) made += g_spic[j].px != NULL;
            snprintf(v, sizeof v, "%.60s: no picture made, no flake strewn (%d)", strrchr(p, '/'), made);
            check(!made, v);
            if (i >= g_npages) subpage_close();
        }
        g_cur = 0;
    }
    printf("season_none_test: %d checks, %d failed\n", g_checks, g_fail);
    fflush(stdout);
    _exit(g_fail ? 1 : 0);
}
