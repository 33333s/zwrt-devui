/*
 * share_test.c - the Wi-Fi as a QR code, the data plan on the home page, the note of a failed update.
 *
 * The real htmlmain.c against an in-memory framebuffer and tests/mock_ubus.sh.
 * SHARE_OUT=dir: each code as it is on screen (dir/<name>.ppm) and what it has to say (dir/<name>.txt), for a real
 * decoder; the hashes below are of codes that one has read.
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
    if (!ok) { g_fail++; printf("FAIL %s\n", what); }
}

#ifdef DEVUI_PLAIN_OPENWRT
static drm_disp_t D;

static void put(const char *path, const char *text)
{
    if (!text) { unlink(path); return; }
    FILE *f = fopen(path, "w"); if (f) { fputs(text, f); fclose(f); }
}
static void flag(const char *name, const char *text)
{
    char p[300];
    snprintf(p, sizeof p, "%s.%s", getenv("MOCK_STATE"), name);
    put(p, text);
}
static void draw(void) { invalidate_render_html_cache(); render(&D, active_page_path()); }
static void save(const char *name, const char *text)
{
    const char *dir = getenv("SHARE_OUT");
    char p[400];
    if (!dir) return;
    snprintf(p, sizeof p, "%s/%s.txt", dir, name); put(p, text);
    snprintf(p, sizeof p, "%s/%s.ppm", dir, name);
    FILE *f = fopen(p, "wb"); if (!f) return;
    fprintf(f, "P6 320 480 255\n");
    for (int i = 0; i < 320 * 480; i++) { int c = g_test_fb[i], r = c >> 11, g = c >> 5 & 63, b = c & 31; fputc(r << 3 | r >> 2, f); fputc(g << 2 | g >> 4, f); fputc(b << 3 | b >> 2, f); }
    fclose(f);
}
/* the field around the code is white, the code black, nothing in between, and the quiet zone is there */
static int clean(void)
{
    int x, y, w, h, x0 = 999, y0 = 999, x1 = -1, y1 = -1;
    if (!html_view_rect("#wifi-qr", &x, &y, &w, &h) || x < 0 || y < 28 || x + w > 320 || y + h > 480) return 0;
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) {
            uint16_t c = g_test_fb[j * 320 + i];
            if (c != 0xffff && c != 0) return 0;
            if (!c) { if (i < x0) x0 = i; if (i > x1) x1 = i; if (j < y0) y0 = j; if (j > y1) y1 = j; }
        }
    qr_t q;
    if (x1 < 0 || !qr_encode(&q, g_qr_text) || x1 - x0 != y1 - y0) return 0;
    int px = (x1 - x0 + 1) / q.size;
    return px >= 4 && px * q.size == x1 - x0 + 1 && x0 - x >= 4 * px && y0 - y >= 4 * px && x + w - 1 - x1 >= 4 * px && y + h - 1 - y1 >= 4 * px;
}
static uint32_t qr_hash(const char *text, int *size)
{
    static qr_t q;
    uint32_t h = 2166136261u;
    *size = qr_encode(&q, text) ? q.size : 0;
    for (int y = 0; y < q.size; y++) for (int x = 0; x < q.size; x++) h = (h ^ q.m[y][x]) * 16777619u;
    return h;
}

/* the page for the backend's answer json; waits until the snapshot has the name */
static int page_for(const char *json, const char *ssid)
{
    devui_data_t d;
    flag("wifijson", json);
    for (int i = 0; i < 200; i++) {
        data_backend_commit_latest();
        if (data_refresh(&d) && d.wifi_share_n && !strcmp(d.wifi_share[0].ssid, ssid)) break;
        usleep(50000);
        if (i == 199) return 0;
    }
    usleep(1300000); data_backend_commit_latest();
    subpage_close(); wifi_qr_open(); draw();
    return 1;
}

static void test_text(void)
{
    char b[700];
    qr_wifi_text(b, sizeof b, "Home", "password", 0, 0);
    check(!strcmp(b, "WIFI:T:WPA;S:Home;P:password;;"), "the usual form");
    qr_wifi_text(b, sizeof b, "a\\b;c,d:e\"f", "\\;,:\"x", 0, 0);
    check(!strcmp(b, "WIFI:T:WPA;S:a\\\\b\\;c\\,d\\:e\\\"f;P:\\\\\\;\\,\\:\\\"x;;"), "signs escaped");
    qr_wifi_text(b, sizeof b, "Cafe", "left over", 1, 0);
    check(!strcmp(b, "WIFI:T:nopass;S:Cafe;;"), "open: no password in it");
    qr_wifi_text(b, sizeof b, "Hid", "password", 0, 1);
    check(!strcmp(b, "WIFI:T:WPA;S:Hid;P:password;H:true;;"), "hidden");
    /* codes a decoder has read, one per version and level of correction that comes up */
    static const struct { int len; int size; uint32_t h; } k[] = {
#include "share_hashes.h"
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        char t[500]; int s;
        for (int j = 0; j < k[i].len; j++) t[j] = (char)('!' + (j * 7 + k[i].len) % 90);
        t[k[i].len] = 0;
        uint32_t h = qr_hash(t, &s);
        if (s != k[i].size || h != k[i].h) printf("     { %d, %d, 0x%08xu },\n", k[i].len, s, h);
        check(s == k[i].size && h == k[i].h, "the matrix as decoded");
    }
    int s; char t[500]; memset(t, 'x', sizeof t); t[425] = 0; qr_hash(t, &s); check(s == 69, "425 bytes fit");
    t[425] = 'x'; t[426] = 0; qr_hash(t, &s); check(s == 0, "426 do not"); qr_hash("", &s); check(!s, "nothing to say");
}

#define W(ssid, key, enc, more) "{\"enabled\":true,\"up\":true,\"ssid\":\"" ssid "\",\"key\":\"" key "\",\"encryption\":\"" enc "\"" more ",\"radios\":[{\"name\":\"radio0\",\"disabled\":false,\"up\":true,\"band\":\"5g\",\"stations\":0}]}"
#define K63 "\\\\;,:\\\"\\\\;,:\\\"\\\\;,:\\\"\\\\;,:\\\"\\\\;,:\\\"\\\\;,:\\\"\\\\;,:\\\"\\\\;,:\\\"\\\\;,:\\\"\\\\;,:\\\"\\\\;,:\\\"\\\\;,:\\\"\\\\;,"
static void test_page(void)
{
    static const struct { const char *name, *json, *ssid, *want, *says; } c[] = {
        { "wpa2", W("U60Pro", "example-pass", "psk2", ""), "U60Pro", "WIFI:T:WPA;S:U60Pro;P:example-pass;;", "相机扫码连接" },
        { "mixed-signs", W("My \\\"Net\\\"; a,b:c\\\\d", "p\\\\w;1,2:3\\\"4", "sae-mixed", ""), "My \"Net\"; a,b:c\\d",
          "WIFI:T:WPA;S:My \\\"Net\\\"\\; a\\,b\\:c\\\\d;P:p\\\\w\\;1\\,2\\:3\\\"4;;", "相机扫码连接" },
        { "wpa3", W("U60Pro-6G", "example-pass", "sae", ""), "U60Pro-6G", "WIFI:T:WPA;S:U60Pro-6G;P:example-pass;;", "相机扫码连接" },
        { "chinese", W("我的随身路由😀", "你好example", "sae-mixed", ""), "我的随身路由😀", "WIFI:T:WPA;S:我的随身路由😀;P:你好example;;", "我的随身路由" },
        { "open", W("Cafe", "still-here", "none", ""), "Cafe", "WIFI:T:nopass;S:Cafe;;", "未加密" },
        { "hidden", W("Quiet", "example-pass", "psk2", ",\"hidden\":true"), "Quiet", "WIFI:T:WPA;S:Quiet;P:example-pass;H:true;;", "隐藏网络" },
        { "longest", W("中文名称中文名称中;", K63, "psk2", ""), "中文名称中文名称中;", NULL, "相机扫码连接" },
    };
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        char w[100];
        snprintf(w, sizeof w, "code %s", c[i].name);
        check(page_for(c[i].json, c[i].ssid), w);
        if (c[i].want && strcmp(g_qr_text, c[i].want)) printf("     got %s\n", g_qr_text);
        check(c[i].want ? !strcmp(g_qr_text, c[i].want) : strlen(g_qr_text) > 160, "its text");
        check(clean(), "black on white with its quiet zone");
        check(strstr(page_html(active_page_path()), c[i].says) != NULL, "what the page says");
        check(g_page_h <= 486, "one screen");
        save(c[i].name, g_qr_text);
    }
    char wp[300], wc[300];
    snprintf(wp, sizeof wp, "%s.wall", getenv("MOCK_STATE")); snprintf(wc, sizeof wc, "%s.wallconf", getenv("MOCK_STATE"));
    FILE *f = fopen(wp, "wb");
    fprintf(f, "P6 320 480 255\n"); for (int i = 0; i < 320 * 480; i++) { fputc(i * 13, f); fputc(i / 320, f); fputc(255 - i % 320 / 2, f); } fclose(f);
    put(wc, "glass=90\ndim=0\ntint=1\n");
    check(page_for(c[0].json, c[0].ssid), "back to a plain one");
    static uint16_t field[292 * 292];
    for (int th = 0; th < 5; th++) {
        int x, y, w, h, same = 1; char n[32];
        if (th == 4) { snprintf(g_wp_file, sizeof g_wp_file, "%s", wp); snprintf(g_wp_conf_file, sizeof g_wp_conf_file, "%s", wc); wallpaper_poll(); check(html_view_wallpaper_on(), "a wallpaper"); }
        g_theme = th % 4; draw();
        check(clean() && html_view_rect("#wifi-qr", &x, &y, &w, &h) && w == 292, "the same field in every theme and over a wallpaper");
        for (int j = 0; j < 292; j++) {
            if (!th) memcpy(&field[j * 292], &g_test_fb[(y + j) * 320 + x], 292 * 2);
            else if (memcmp(&field[j * 292], &g_test_fb[(y + j) * 320 + x], 292 * 2)) same = 0;
        }
        check(same, "pixel for pixel");
        snprintf(n, sizeof n, "theme%d", th); save(n, g_qr_text);
    }
    put(wp, NULL); put(wc, NULL); wallpaper_poll(); g_theme = 0;

    /* nothing to show */
    char *s = strdup(c[0].json); memcpy(strstr(s, "\"enabled\":true"), "\"enabled\":null", 14);
    page_for(s, "U60Pro"); free(s);
    check(!g_qr_text[0] && strstr(page_html(active_page_path()), "Wi-Fi 已关闭"), "Wi-Fi off: no code, said so");
    page_for(W("NoKey", "", "psk2", ""), "NoKey");
    check(!g_qr_text[0] && strstr(page_html(active_page_path()), "还没有设置密码"), "a password is missing");
    { char lj[700], lk[200]; memset(lk, 'k', 140); lk[140] = 0; snprintf(lj, sizeof lj, W("U60Pro", "%s", "sae", ""), lk); page_for(lj, "U60Pro");
      check(!g_qr_text[0] && strstr(page_html(active_page_path()), "密码太长"), "a cut-off password makes no code"); }

    /* two names: a button each; one name on two bands: none */
    flag("ownwifi2", "1"); flag("wifijson", NULL);
    for (int i = 0; i < 200; i++) { devui_data_t d; data_backend_commit_latest(); if (data_refresh(&d) && d.wifi_share_n == 2) break; usleep(50000); }
    subpage_close(); wifi_qr_open(); draw();
    check(!strcmp(g_qr_text, "WIFI:T:WPA;S:U60Pro-5G;P:dual-key;;"), "the first network"); save("dual-5g", g_qr_text);
    check(strstr(page_html(active_page_path()), "act:wifiqr:1") != NULL && g_page_h <= 486, "a button for the other");
    g_qr_sel = 1; draw();
    check(!strcmp(g_qr_text, "WIFI:T:WPA;S:U60Pro;P:dual-key;;") && clean(), "the other"); save("dual-6g", g_qr_text);
    page_for("{\"enabled\":true,\"up\":true,\"ssid\":\"One\",\"key\":\"password\",\"encryption\":\"sae-mixed\",\"repeater\":{\"ssid\":\"Upstream\",\"key\":\"theirs-1\"},\"radios\":["
             "{\"band\":\"2g\",\"up\":true},{\"band\":\"6g\",\"up\":true,\"encryption\":\"sae\"}]}", "One");
    check(!strstr(page_html(active_page_path()), "act:wifiqr:") && !strcmp(g_qr_text, "WIFI:T:WPA;S:One;P:password;;"), "one name, one code; the upstream's is never it");

    /* the ways out */
    int x, y, w = 0, h = 0;
    subpage_open("wifi.html"); draw();
    check(html_view_rect("a[href=\"act:wifiqr\"]", &x, &y, &w, &h) , "its button on the Wi-Fi page");
    check(html_view_rect("a[href=\"act:revealkey\"]", &(int){0}, &(int){0}, &(int){0}, &(int){0}), "with a password: its button");
    { const char *a = html_view_click((float)(x + w / 2), (float)(y - 6)); check(a && !strcmp(a, "act:wifiqr"), "and it answers"); }
    save("wifi-page", "");
    wifi_qr_open(); check(g_qr_from_wifi == 1, "back goes to the Wi-Fi page");
    subpage_open("control.html"); draw();
    check(html_view_rect("a[href=\"act:wifiqr\"]", &x, &y, &w, &h), "in the control center"); save("control", ""); 
    check(w < 100 && y < 200 && html_view_rect("#cc-qr", &(int){0}, &(int){0}, &(int){0}, &(int){0}), "one of its four round buttons");
    { const char *p = page_html(active_page_path()); const char *a = strstr(p, "act:wifiqr"); check(a && !strstr(a + 1, "act:wifiqr") && !strstr(p, "手机扫码连接") && !strstr(p, "act:theme"), "the only entry, in the theme's place"); }
    wifi_qr_open(); check(!g_qr_from_wifi, "from there it goes home");
    draw(); check(g_qr_text[0] && !strcmp(g_subpage, "wifiqr.html"), "shown");
    enter_lock(0); draw();
    check(g_lock_state == 1 && !g_subpage[0] && !g_qr_text[0], "locking closes it");
    check(!html_view_rect("#wifi-qr", &x, &y, &w, &h), "nothing of it on the locked screen");
    g_lock_state = 0; draw(); check(strcmp(g_subpage, "wifiqr.html") != 0, "nor after unlocking");
    wifi_qr_open(); backlight_set(0); wifi_qr_tick();
    check(!g_subpage[0], "a dark screen closes it"); backlight_set(200);
    flag("ownwifi2", NULL);
}

/* OWE: encrypted without a password; the service still tells the password set before */
static void test_owe(void)
{
    const char *h;
    check(page_for(W("Free", "old-key-123", "owe", ",\"owe\":true"), "Free"), "OWE");
    h = page_html(active_page_path());
    check(!strcmp(g_qr_text, "WIFI:T:nopass;S:Free;;") && clean(), "its code: no password");
    check(strstr(h, "免密码，已加密 · 相机扫码连接") && !strstr(h, "未加密") && !strstr(h, "old-key"), "said to be encrypted"); save("owe", g_qr_text);
    subpage_open("wifi.html"); draw(); h = page_html(active_page_path());
    check(strstr(h, "OWE（加密，无密码）") && strstr(h, "无密码") && !strstr(h, "act:revealkey"), "the Wi-Fi page: no password to show");
    check(strstr(h, "act:wifienc:owe' class='segc seg-on'") && strstr(h, "seg5"), "a fifth cell, lit");
    g_show_key = 1; draw(); check(!strstr(page_html(active_page_path()), "old-key"), "nor the old one"); g_show_key = 0; save("owe-page", "");
    check(page_for(W("Quiet", "old-key-123", "owe", ",\"hidden\":true"), "Quiet") && !strcmp(g_qr_text, "WIFI:T:nopass;S:Quiet;H:true;;") &&
          strstr(page_html(active_page_path()), "隐藏网络 · 免密码，已加密"), "hidden");
    /* one name, bands that differ: what every phone can join */
    #define TWO(a, b) "{\"enabled\":true,\"up\":true,\"ssid\":\"%s\",\"key\":\"password\",\"encryption\":\"" a "\",\"radios\":[" \
        "{\"band\":\"5g\",\"up\":true,\"encryption\":\"" a "\"},{\"band\":\"6g\",\"up\":true,\"encryption\":\"" b "\"}]}"
    char j[500];
    snprintf(j, sizeof j, TWO("none", "owe"), "Mix1");
    check(page_for(j, "Mix1") && !strcmp(g_qr_text, "WIFI:T:nopass;S:Mix1;;") && strstr(page_html(active_page_path()), "未加密"), "open and OWE: open");
    snprintf(j, sizeof j, TWO("owe", "sae"), "Mix2");
    check(page_for(j, "Mix2") && !strcmp(g_qr_text, "WIFI:T:WPA;S:Mix2;P:password;;"), "OWE and WPA3: the password");
    /* a security this page does not know keeps its code */
    check(page_for(W("Other", "example-pass", "psk2+ccmp", ""), "Other") && !strcmp(g_qr_text, "WIFI:T:WPA;S:Other;P:example-pass;;"), "an unknown security: the code as before");
    subpage_open("wifi.html"); draw(); h = page_html(active_page_path());
    check(!strstr(h, "act:wifienc:owe") && !strstr(h, "wfseg'><a href='act:wifienc:none' class='segc seg-on'") && strstr(h, "psk2+ccmp"), "no cell lit, its name shown");
    subpage_close(); flag("wifijson", NULL);
}
/* names and passwords as long as they get stay in their boxes */
static void test_long(void)
{
    char j[700]; int x, y, w, h, bx, by, bw, bh;
    static const char *const nm[] = { "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW", "MyHome-WiFi-6E-LivingRoom-5G-WWW", "中文名称中文名称中文" };
    for (int i = 0; i < 3; i++) {
        snprintf(j, sizeof j, W("%s", "%s", "sae-mixed", ""), nm[i], "Ab3dEfGh1jKlMn0pQrStUvWxYz-0123456789_ABCDEFGHIJKLMNOPQRSTUVWX+");
        check(page_for(j, nm[i]) && g_page_h <= 480, "a long name: the code on one screen");
        check(html_view_rect(".qrname", &x, &y, &w, &h) && html_view_rect(".qrcap", &bx, &by, &bw, &bh) && x >= bx && x + w <= bx + bw && h <= 40, "the name in its card");
        g_show_key = 1; subpage_open("wifi.html"); draw(); g_show_key = 0;
        int n = html_view_rect_nth(".kvw .val", -1, &x, &y, &w, &h), in = n >= 3;
        for (int k = 0; k < n; k++) { html_view_rect_nth(".kvw .val", k, &x, &y, &w, &h); in = in && x >= 40 && x + w <= 306; }
        check(in, "on the Wi-Fi page too");
    }
    /* two such names, whatever has to be said under them */
    static const char *const sec[] = { "none", "owe", "sae-mixed" };
    char A[] = "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW";      /* another each time: page_for waits for the name */
    static const char B[] = "MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMM";
    for (int i = 0; i < 3; i++) {
        A[31] = "MOQ"[i];
        snprintf(j, sizeof j, "{\"enabled\":true,\"up\":true,\"ssid\":\"%s\",\"key\":\"password\",\"encryption\":\"%s\",\"radios\":["
                 "{\"name\":\"radio0\",\"disabled\":false,\"up\":true,\"band\":\"2g\",\"ssid\":\"%s\",\"stations\":0},"
                 "{\"name\":\"radio1\",\"disabled\":false,\"up\":true,\"band\":\"5g\",\"ssid\":\"%s\",\"stations\":0}]}", A, sec[i], A, B);
        check(page_for(j, A) && html_view_rect(".qrcap .seg", &x, &y, &w, &h), "two long names");
        if (g_page_h > 486) printf("     %s: %d\n", sec[i], g_page_h);
        check(g_page_h <= 486 && html_view_rect(".qrcap", &bx, &by, &bw, &bh) && by + bh <= 480 && y + h <= by + bh, "the card ends on the screen");
        check(!i == (strstr(page_html(active_page_path()), "未加密") != NULL), "the warning only where open");
    }
    flag("wifijson", NULL); subpage_close();
}

static time_t day(int y, int m, int d) { struct tm t = { .tm_year = y - 1900, .tm_mon = m - 1, .tm_mday = d, .tm_hour = 10, .tm_isdst = -1 }; return mktime(&t); }
static void plan(const char *more, const char *want1, const char *want2, const char *cls)
{
    char j[600]; devui_data_t d; double lim;
    snprintf(j, sizeof j, "{\"connected\":true,\"usage\":{\"rx\":8589934592,\"tx\":1073741824,\"today_rx\":104857600,\"today_tx\":0,\"reset_day\":1%s}}", more);
    const char *l = strstr(more, "limit\":"); lim = l ? atof(l + 7) : 0;
    char fp[300]; snprintf(fp, sizeof fp, "%s.cell.json", getenv("MOCK_STATE")); put(fp, j); flag("cellfix", fp);
    usleep(2600000);
    for (int i = 0; i < 100; i++) { data_backend_commit_latest(); if (data_refresh(&d) && d.usage_limit == lim && d.usage_rx == 8589934592.0) break; usleep(50000); }
    g_cur = 0; subpage_close(); draw();
    const char *h = page_html(g_pages[0]);
    check(strstr(h, want1) && strstr(h, want2), want1);
    check(cls[0] ? strstr(h, cls) != NULL : !strstr(h, "fwarn") && !strstr(h, "fbad"), "its colour");
    check(g_page_h <= 486, "the home page keeps its height");
}
static void test_plan(void)
{
    check(days_to_reset(day(2026, 12, 23), 1) == 9, "23 December to the 1st: 9 days");
    check(days_to_reset(day(2026, 12, 23), 24) == 1, "the day before: 1");
    check(days_to_reset(day(2026, 12, 23), 23) == 31, "on the day: a month");
    check(days_to_reset(day(2027, 1, 31), 31) == 59, "the 31st from 31 January: February has none");
    check(days_to_reset(day(2028, 2, 28), 1) == 2, "a leap year");
    check(days_to_reset(day(1970, 1, 2), 1) == 0 && days_to_reset(day(2026, 1, 2), 0) == 0, "no clock, no day: unknown");
    plan("", "本月已用", "已运行", ""); save("home-noplan", "");
    plan(",\"limit\":21474836480,\"warn_pct\":80", "剩余流量", "11.0", ""); save("home-plan", "");
    check(strstr(page_html(g_pages[0]), "距月结日") != NULL && strstr(page_html(g_pages[0]), "本日已用") != NULL, "the days, today's");
    plan(",\"limit\":10737418240,\"warn_pct\":80", "剩余流量", "1.0", "fwarn"); save("home-warn", "");
    plan(",\"limit\":10737418240,\"warn_pct\":0", "剩余流量", "1.0", "");
    plan(",\"limit\":8589934592,\"warn_pct\":80", "已超套餐", "1.0", "fbad"); save("home-over", "");
    plan(",\"limit\":8589934592,\"warn_pct\":80,\"data_off\":true", "超量已断网", "1.0", "fbad");
    flag("cellfix", NULL);
}

static void test_update(int sys)
{
    const char *f = getenv("DEVUI_LAST_UPDATE");
    static const struct { const char *t; int bad; } k[] = {
        { "{\"result\":\"failed\",\"from\":\"a\",\"to\":\"b\",\"reason\":\"no_wifi\",\"time\":1798000000}", 1 }, { "{\"result\":\"rolled_back\"}", 1 },
        { "{\"result\":\"Rollback\"}", 1 }, { "{\"result\":\"ok\",\"reason\":\"failed before\"}", 0 }, { "{\"result\":\"success\"}", 0 },
        { "{\"result\":\"\"}", 0 }, { "{\"reason\":\"failed\"}", 0 }, { "{\"resu", 0 }, { "", 0 }, { NULL, 0 } };
    (void)f;
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        put(f, k[i].t);
        datad_control("ota.check", NULL, NULL, 0, 2000);      /* asks the updater again soon */
        devui_data_t d; int ok = 0;
        for (int n = 0; n < 160 && !ok; n++) { data_backend_commit_latest(); ok = data_refresh(&d) && d.ota_rolled_back == k[i].bad; if (!ok) usleep(50000); }
        check(ok, k[i].t ? k[i].t : "no file");
        g_cur = sys; subpage_close(); draw();
        check((strstr(page_html(g_pages[sys]), "更新没有成功，已退回原版本，设置没有丢") != NULL) == k[i].bad, "the note on the system page");
        if (!i) { int x, y, w, h; if (html_view_rect(".otanote", &x, &y, &w, &h)) { g_scroll = y > 300 ? y - 200 : 0; draw(); save("update-failed", ""); g_scroll = 0; } }
    }
}
/* the guest network: in the page while it is on the air, from u60pro.clients, which is not asked all the time */
static void guest_ifn(int n, const char *idx)   /* guest0: 5 or 6 GHz, guest1: 2.4 GHz */
{
    char p[400];
    mkdir(getenv("DEVUI_NET_DIR"), 0755);
    snprintf(p, sizeof p, "%s/guest%d", getenv("DEVUI_NET_DIR"), n); mkdir(p, 0755);
    strcat(p, "/ifindex"); put(p, idx);
}
static void guest_if(const char *idx) { guest_ifn(0, idx); }
static int asked(void)
{
    char l[1024]; int n = 0;
    FILE *f = fopen(getenv("MOCK_LOG"), "r");
    while (f && fgets(l, sizeof l, f)) n += strstr(l, "u60pro.clients guest_get") != NULL;
    if (f) fclose(f);
    return n;
}
static const struct wifi_share *guest_wait(int want, const char *ssid)
{
    static devui_data_t d;
    for (int n = 0; n < 160; n++) {
        data_backend_commit_latest();
        const struct wifi_share *w = data_refresh(&d) && d.wifi_share_n ? &d.wifi_share[d.wifi_share_n - 1] : NULL;
        int is = w && !strcmp(w->band, "访客");
        if (is == want && (!is || !strcmp(w->ssid, ssid))) return w;
        usleep(50000);
    }
    return NULL;
}
#define GUEST(ssid, run) "{\"support\":{\"ok\":true},\"enabled\":true,\"running\":" run ",\"busy\":false,\"error\":null,\"ssid\":\"" ssid "\",\"key\":\"visitor123\",\"clients\":1}"
static void test_guest(void)
{
    const struct wifi_share *w;
    flag("wifijson", W("Home", "password", "psk2", ""));
    int n0 = asked();
    flag("guest", GUEST("Visitors", "true")); usleep(2500000);
    check(guest_wait(0, "") && asked() == n0, "no guest interface: no entry, its service not asked");
    guest_if("41"); w = guest_wait(1, "Visitors");
    check(w && !strcmp(w->key, "visitor123") && !w->hidden, "on the air: the last entry");
    { devui_data_t d; check(data_refresh(&d) && d.guest_clients == 1 && d.clients_wifi == 0, "its device counted apart"); }
    subpage_close(); wifi_qr_open(); draw();
    check(strstr(page_html(active_page_path()), "act:wifiqr:1' class='segc'>访客") != NULL, "its button");
    g_qr_sel = 1; draw(); save("guest", g_qr_text);
    check(!strcmp(g_qr_text, "WIFI:T:WPA;S:Visitors;P:visitor123;;") && clean(), "its code");
    n0 = asked(); usleep(4000000);
    check(asked() == n0, "not asked again within seconds");
    flag("guest", GUEST("Friends", "true")); guest_if("42");
    check(guest_wait(1, "Friends") && asked() == n0 + 1, "made anew: asked once more");
    flag("guest", GUEST("Friends", "false")); guest_if("43");
    check(guest_wait(0, "") != NULL, "not running: no entry");
    flag("guest", GUEST("Friends", "true")); guest_if("44"); check(guest_wait(1, "Friends") != NULL, "back");
    flag("guest", NULL); guest_if("46"); check(guest_wait(0, "") != NULL, "made anew, no answer: no code of the old one");
    { devui_data_t d; check(data_refresh(&d) && d.guest_clients == 1, "its device still counted"); }
    flag("guest", GUEST("Friends", "true")); n0 = asked(); usleep(5000000);
    check(asked() == n0, "not asked again at once"); usleep(4000000);
    check(guest_wait(1, "Friends") != NULL, "but well before a minute");
    guest_ifn(1, "47"); check(guest_wait(1, "Friends") != NULL, "on 2.4 GHz as well"); guest_if(NULL); usleep(2500000);
    { devui_data_t d; check(guest_wait(1, "Friends") && data_refresh(&d) && d.guest_clients == 1, "on 2.4 GHz alone: there, its device counted"); }
    guest_ifn(1, NULL); check(guest_wait(0, "") != NULL, "off: gone");
    { devui_data_t d; check(data_refresh(&d) && d.guest_clients == 0, "nobody on it"); }
    draw(); check(strstr(g_qr_text, "S:Home;") && !strstr(page_html(active_page_path()), "访客"), "the page shows the hotspot again");
    flag("guest", NULL); guest_if("45"); n0 = asked(); usleep(4000000);
    check(guest_wait(0, "") && asked() <= n0 + 1, "no such service: no entry, hardly asked");
    guest_if(NULL); flag("wifijson", NULL); g_qr_sel = 0; subpage_close();
}
/* TOPFLOW (DEVUI_MODEL_FILE, MOCK_TOPFLOW): the plan of the modem the default route goes over, on its own home page */
static void test_topflow(void)
{
    devui_data_t d; int ok = 0;
    flag("tfplan", "1");
    for (int n = 0; n < 200 && !ok; n++) { data_backend_commit_latest(); ok = data_refresh(&d) && d.usage_limit > 0; if (!ok) usleep(50000); }
    check(ok && !strcmp(d.usage_modem, "4G2") && d.usage_limit == 10737418240.0 && d.usage_reset_day == 5, "4G2's built-in card, not the other and not the 5G");
    device_update(data_model_tag()); scan_pages(); g_cur = 0; subpage_close(); draw();
    check(strstr(g_pages[0], "mu5252") != NULL, "its own home page");
    const char *h = page_html(g_pages[0]);
    check(strstr(h, "4G2 剩余 1.0") && strstr(h, "hf fwarn"), "what is left, in the warning colour");
    check(g_page_h <= 486, "in its line"); save("tf-home-plan", "");
    subpage_open("control.html"); draw(); save("tf-control", "");
    { int x, y, w, h2; check(html_view_rect("#cc-qr", &x, &y, &w, &h2) && y < 300, "the code among its round buttons"); check(!strstr(page_html(active_page_path()), "手机扫码连接"), "and no second entry"); }
    flag("tfplan", NULL); ok = 0;
    for (int n = 0; n < 200 && !ok; n++) { data_backend_commit_latest(); ok = data_refresh(&d) && d.usage_limit == 0; if (!ok) usleep(50000); }
    subpage_close(); draw();
    check(ok && !strstr(page_html(g_pages[0]), "剩余"), "without one: as it was"); save("tf-home-noplan", "");
}
static void test_waking(void)
{
    devui_data_t d; int ok = 0;
    flag("wifiwaking", "1");
    for (int n = 0; n < 160 && !ok; n++) { data_backend_commit_latest(); ok = data_refresh(&d) && d.wifi_waking; if (!ok) usleep(50000); }
    g_cur = 0; subpage_close(); draw();
    check(ok && strstr(page_html(g_pages[0]), "Wi-Fi 正在恢复"), "coming back from the idle sleep, on the home page"); save("home-waking", "");
    check(g_page_h <= 486, "in its line");
    subpage_open("wifi.html"); check(strstr(page_html(active_page_path()), "Wi-Fi 正在恢复") != NULL, "and the Wi-Fi page");
    flag("wifiwaking", NULL); ok = 0;
    for (int n = 0; n < 160 && !ok; n++) { data_backend_commit_latest(); ok = data_refresh(&d) && !d.wifi_waking; if (!ok) usleep(50000); }
    check(ok && !strstr(page_html(active_page_path()), "正在恢复"), "gone when it is up");
}
/* name, password and security changed together: one call, so one restart of the access points */
static void test_one_call(void)
{
    char act[32], err[128], l[1024]; int ok, n = 0, got = 0;
    devui_data_t d; memset(&d, 0, sizeof d);
    strcpy(d.wifi_ssid, "Old"); strcpy(d.wifi_key, "old-password"); strcpy(d.wifi_enc, "psk2");
    flag("wifijson", NULL);
    wifi_edit_load(&d, "sae", 0); subpage_open("wifiedit.html");
    strcpy(g_wf_ssid, "Fresh"); strcpy(g_wf_key, "new-password");
    wf_key("save", 5000); wf_key("save", 5100);       /* and an impatient second tap */
    for (int i = 0; i < 300 && !got; i++) { got = datad_job_result(act, 32, &ok, err, 128); usleep(20000); }
    usleep(600000);
    FILE *f = fopen(getenv("MOCK_LOG"), "r");
    while (f && fgets(l, sizeof l, f)) if (strstr(l, "u60pro.wifi set") || strstr(l, "u60pro.wifi radio") || strstr(l, "u60pro.wifi batch")) { n++; check(strstr(l, "Fresh") && strstr(l, "new-password") && strstr(l, "\"sae\""), "all three in it"); }
    if (f) fclose(f);
    check(got && ok && n == 1, "one save, one call");
    /* a WPA3 password longer than the editor holds, only the name changed: it is not cut short */
    g_wf_saving_until = 0; memset(d.wifi_key, 'k', 63); d.wifi_key[63] = 0; strcpy(d.wifi_enc, "sae");
    wifi_edit_load(&d, NULL, 0); strcpy(g_wf_ssid, "Renamed"); wf_key("save", 40000);
    for (int i = got = 0; i < 300 && !got; i++) { got = datad_job_result(act, 32, &ok, err, 128); usleep(20000); }
    f = fopen(getenv("MOCK_LOG"), "r"); n = 0;
    while (f && fgets(l, sizeof l, f)) if (strstr(l, "Renamed")) n += strstr(l, "\"key\"") ? 100 : 1;
    if (f) fclose(f);
    check(got && ok && n == 1, "an untouched long password is left alone");
}
#endif

int main(void)
{
    drm_disp_t d = { .fd = -1, .fb = g_test_fb, .width = 320, .height = 480, .pitch = 640, .pitch_px = 320 };
    paths_init(); device_init(); scan_pages();
    g_panel_rot = 0;
    html_view_init(g_test_fb, 320, 480, 320, 0, resolve_ui_font());
    html_view_set_uidir(UI_DIR);
#ifdef DEVUI_PLAIN_OPENWRT
    flag("ownwifi", "1");
#endif
    data_backend_init(); data_backend_commit_latest();
    int sys = 0;
    for (int i = 0; i < g_npages; i++) if (strstr(g_pages[i], "system")) sys = i;
#ifdef DEVUI_PLAIN_OPENWRT
    D = d;
    if (getenv("MOCK_TOPFLOW")) { test_topflow(); test_waking(); test_guest(); } else {
    test_text(); test_page(); test_owe(); test_long(); test_plan(); test_update(sys); test_waking(); test_guest(); test_one_call();
    }
#else
    check(!strstr(page_html(g_pages[sys]), "otanote\""), "the vendor firmware: no such note");
    subpage_open("wifi.html"); check(!strstr(page_html(active_page_path()), "wifiqr"), "nor the code");
    subpage_open("control.html"); check(!strstr(page_html(active_page_path()), "wifiqr"), "nor in the control center");
    check(strstr(page_html(g_pages[0]), "已运行") != NULL, "the home page as before");
    (void)d;
#endif
    printf("share_test: %d checks, %d failed\n", g_checks, g_fail);
    fflush(stdout);
    _exit(g_fail ? 1 : 0);
}
