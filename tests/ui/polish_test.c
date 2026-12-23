/*
 * polish_test.c - the details of the built-in look: near misses of small controls, the header's second button, spelling.
 * SPDX-License-Identifier: MIT
 */
#define main devui_main
#include "../../src/htmlmain.c"
#undef main

static uint16_t g_test_fb[320 * 480];
static int g_fail, g_checks;
static void check(int ok, const char *what) { g_checks++; if (!ok) { g_fail++; printf("FAIL %s\n", what); } }
static int is(int x, int y, const char *act) { const char *a = tap_action(x, y); if (strcmp(a, act)) printf("     %d,%d: %s, not %s\n", x, y, a, act); return !strcmp(a, act); }

#ifdef DEVUI_PLAIN_OPENWRT
/* the MU5252's own pages (MOCK_TOPFLOW, DEVUI_MODEL_FILE), from the same program */
static void topflow(drm_disp_t *D)
{
    devui_data_t d;
    int x, y, w, h, n, link = -1;
    for (int i = 0; i < 100; i++) { data_backend_commit_latest(); if (data_refresh(&d) && d.modem_n == 3) break; usleep(50000); }
    check(!strcmp(d.model_tag, "MU5252") && d.modem_n == 3 && device_update(data_model_tag()) && dev_is_tf(), "a TOPFLOW by its model file");
    scan_pages();
    for (int i = 0; i < g_npages; i++) { render(D, g_pages[i]); check(!strstr(page_html(g_pages[i]), "{{"), g_pages[i]); if (strstr(g_pages[i], "03-link")) link = i; }
    check(link >= 0 && strstr(g_pages[0], "mu5252"), "its own pages");
    for (int k = 0; k < 2; k++) {
        if (k) { subpage_open("mu5252.html"); render(D, active_page_path()); } else { g_cur = link; render(D, g_pages[link]); }
        n = html_view_rect_nth(".seg", -1, &x, &y, &w, &h);
        check(n >= (k ? 4 : 2), "its segments");
        for (int i = 0; i < n; i++) { html_view_rect_nth(".seg", i, &x, &y, &w, &h); check(h >= 40 && w >= 270, "a segment 40 px high"); }
        n = html_view_rect_nth("a.segc", -1, &x, &y, &w, &h);
        html_view_rect_nth("a.segc", 0, &x, &y, &w, &h);
        const char *a = tap_action(x + w / 2, y + h / 2); char want[80]; snprintf(want, sizeof want, "%s", a);
        check(n > 3 && !strncmp(want, k ? "act:tfcard:" : "act:fan:", k ? 11 : 8) && is(x + w / 2, y - 1, want) && is(x + w / 2, y + h + 1, want), "answering 44 px");
        check(!strstr(page_html(k ? active_page_path() : g_pages[link]), "WiFi"), "one spelling");
    }
    subpage_open("wifiedit.html"); render(D, active_page_path());
    check(html_view_rect_nth("a.subr", 0, &x, &y, &w, &h) > 0 && w > 0 && y >= 26 && is(x + w / 2, y + h / 2, "act:wfrand"), "随机密码 there too");
}
#endif

int main(void)
{
    drm_disp_t D = { .fd = -1, .fb = g_test_fb, .width = 320, .height = 480, .pitch = 640, .pitch_px = 320 };
    int x, y, w, h, bx, by, bw, bh;
    paths_init(); g_dev = DEV_U60; g_dev_forced = 1; scan_pages();
    g_panel_rot = 0;
    html_view_init(g_test_fb, 320, 480, 320, 0, resolve_ui_font());
    html_view_set_uidir(UI_DIR);
    data_backend_init(); data_backend_commit_latest();
#ifdef DEVUI_PLAIN_OPENWRT
    if (getenv("MOCK_TOPFLOW")) {
        g_dev_forced = 0; topflow(&D);
        printf("polish_test (TOPFLOW): %d checks, %d failed\n", g_checks, g_fail); fflush(stdout); _exit(g_fail ? 1 : 0);
    }
    check(!strstr(page_html(g_pages[0]), "mu5252") && !strstr(page_html(active_page_path()), "act:sub:mu5252.html"), "nothing of the TOPFLOW's on a U60");
    for (int i = 0; i < g_npages; i++) check(!strstr(page_html(g_pages[i]), "act:sub:mu5252.html") && !strstr(g_pages[i], ".mu5252."), "nor on its pages");
#endif
    int sys = 0;
    for (int i = 0; i < g_npages; i++) if (strstr(g_pages[i], "system")) sys = i;

    subpage_open("wifi.html"); render(&D, active_page_path());
    check(!strstr(page_html(active_page_path()), "WiFi "), "one spelling: Wi-Fi");
    check(html_view_rect_nth("a.sw", 0, &x, &y, &w, &h) > 0 && w > 0, "the main switch");
    check(is(x + w / 2, y + h / 2, "act:wifi") && is(x + w / 2, y - 7, "act:wifi") && is(x + w / 2, y + h + 6, "act:wifi"), "a switch answers 44 px");
    check(!strcmp(tap_action(60, y + h / 2), html_view_click(60, (float)(y + h / 2))), "its label does not switch it");
    check(html_view_rect_nth("a.rev", 0, &x, &y, &w, &h) > 0 && is(x + w / 2, y + h + 8, "act:revealkey"), "显示密码 answers a near miss");
    check(is(8, 40, "act:backfunc"), "the back pill as before");

    subpage_open("control.html"); render(&D, active_page_path());
    check(html_view_rect("#bright-bar", &x, &y, &w, &h) && is(x + w / 2, y - 10, "act:bright"), "the brightness bar above its line");
    check(html_view_rect_nth("a.valrow", -1, &x, &y, &w, &h) > 0, "rows");
    int n = html_view_rect_nth("a.valrow", -1, &x, &y, &w, &h);
    html_view_rect_nth("a.valrow", n - 1, &x, &y, &w, &h);
    check(h >= 44 && y + h < 480, "电源 44 px, on the first screen");
    check(strncmp(tap_action(x + w / 2, y - 4), "act:", 4), "no near miss for the power row");

    render(&D, g_pages[sys]); subpage_close(); render(&D, g_pages[sys]);
#ifdef DEVUI_PLAIN_OPENWRT
    {   /* an update on offer: the line on the home page opens its card; the accent, red only for the factory reset */
        devui_data_t d;
        for (int i = 0; i < 100; i++) { data_backend_commit_latest(); if (data_refresh(&d) && !strcmp(d.ota_state, "available")) break; usleep(50000); }
        g_cur = 0; render(&D, g_pages[0]);
        check(strstr(page_html(g_pages[0]), "act:update") != NULL && html_view_rect_nth("a.hf", 0, &x, &y, &w, &h) > 0, "有新固件 on the home page is a link");
        check(is(x + w / 2, y + h / 2, "act:update") && is(x + w / 2, y - 10, "act:update") && is(x + w / 2, y + h + 9, "act:update"), "answering 44 px");
        g_ota_confirm_until = 0;
        check(update_card_open(&D) && g_cur == sys && !g_subpage[0], "it opens the system page");
        render(&D, active_page_path());
        check(html_view_rect_nth("a.updbtn", 0, &x, &y, &w, &h) > 0 && y > 40 && y + h < 440 && is(x + w / 2, y + h / 2, "act:otaupdate"), "with the card on the screen");
        check(g_ota_confirm_until == 0, "nothing is asked of the updater by that");
        g_scroll = 0; render(&D, g_pages[sys]);
        int n = html_view_rect_nth("a.resetbtn2", -1, &x, &y, &w, &h);
        check(n == 1, "red: the factory reset alone");
    }
    {
        char t[32];
        fmt_uptime_s(t, sizeof t, 93784); check(!strcmp(t, "1天2小时"), t);
        fmt_uptime_s(t, sizeof t, 7500); check(!strcmp(t, "2小时5分"), t);
        fmt_uptime_s(t, sizeof t, 59); check(!strcmp(t, "0分"), t);
    }
#endif
    const char *html = page_html(g_pages[sys]);
#ifdef DEVUI_PLAIN_OPENWRT
    check(strstr(html, "act:sub:factory.html") && !strstr(html, "act:factory"), "恢复出厂 opens its page, never resets");
    subpage_open("wifiedit.html"); render(&D, active_page_path());
    check(html_view_rect_nth("a.subr", 0, &x, &y, &w, &h) > 0 && w > 0, "随机密码 is there");
    check(html_view_rect_nth(".card", 0, &bx, &by, &bw, &bh) > 0 && y + h <= by && y >= 26 && x + w <= 311, "in the header, clear of the card");
    check(is(x + w / 2, y + h / 2, "act:wfrand") && is(x + w / 2, y - 4, "act:wfrand") && is(x + w / 2, y + h + 3, "act:wfrand"), "and answers");
    check(is(160, 45, ""), "the title does nothing");
#else
    (void)html; (void)bx; (void)by; (void)bw; (void)bh;
#endif
    subpage_close();
    for (int i = 0; i < 1; i++) {
        char p[300]; snprintf(p, sizeof p, "%s/lockscreen.html", UI_DIR);
        g_lock_state = 3; render(&D, p);
        check(html_view_rect_nth("a.pin-del", 0, &x, &y, &w, &h) > 0 && html_view_rect_nth(".ring", 0, &bx, &by, &bw, &bh) > 0 &&
              abs((2 * y + h) - (2 * by + bh)) <= 4 && is(x + w / 2, y + h / 2, "act:pin:del"), "删除 level with the dots");
        g_lock_state = 0;
    }
    printf("polish_test: %d checks, %d failed\n", g_checks, g_fail);
    fflush(stdout);
    _exit(g_fail ? 1 : 0);
}
