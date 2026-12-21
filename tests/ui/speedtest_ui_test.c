/*
 * speedtest_ui_test.c - the speed test page (subpages/speedtest.html) and its tile.
 *
 * Builds the real htmlmain.c (its main() renamed) with the better-speedtest paths moved into a scratch directory, so
 * nothing here touches /usr/bin, /data or the real /tmp/better-speedtest.* files (and nothing is started or killed).
 *   - the binary: /usr/bin first, then the ZTE plugin path; the 网络测速 tile on 02-functions.html only with one of them
 *   - the page in four states (idle, running with live curves, loop selected, done) and the four themes: the four option
 *     rows each one track of equal cells on one line (no wrapped or cut label, 36..44 px tall), no two cards, rows or
 *     buttons nearer than 4 px, nothing past the 320 px screen, the start / stop button at least 44 px tall, the result
 *     tiles two to a row
 *   - the options as r53 armed segments: a landing finger arms them (seg_arm_at), a vertical drag lets go with the value
 *     untouched, a tap sets the cell it landed on; while a run is on they are dimmed, never armed, and a tap only says
 *     测速进行中
 *   - the run's parameters for the web page (better-speedtest.meta.json) and st_multi kept in devui.conf
 *   - a run is a `better-speedtest test` process; the web page's `nodes` / `ip` lookups are not (its cmdline)
 * ST_SHOT_DIR=dir: the frames as PPM (02-functions, the page in each state, top, middle and end; ubus build only).
 * ST_WALLPAPER=dir: with dir/wallpaper.jpg and dir/wallpaper.conf (the glass look).
 *
 * usage: speedtest_ui_test   (run by tests/ui/ui_tests.sh)
 *
 * SPDX-License-Identifier: MIT
 */
#define ST_T "/tmp/devui-speedtest-ui-test"
#define SPEEDTEST_BIN_PRIMARY  ST_T "/usr-bin/better-speedtest"
#define SPEEDTEST_BIN_FALLBACK ST_T "/plugin/better-speedtest"
#define SPEEDTEST_LOG          ST_T "/st.log"
#define SPEEDTEST_LOOP_FLAG    ST_T "/st.loop"
#define SPEEDTEST_LOOP_PID     ST_T "/st.loop.pid"
#define SPEEDTEST_META         ST_T "/st.meta.json"
#define main devui_main
#include "../../src/htmlmain.c"
#undef main

static uint16_t g_test_fb[320 * 480];
static int g_fail, g_checks;
static const char *g_shots;

static void check(int ok, const char *what)
{
    g_checks++;
    if (!ok) g_fail++;
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
}

static void mkexe(const char *path)
{
    char dir[256], *s;
    FILE *f;
    snprintf(dir, sizeof dir, "%s", path);
    s = strrchr(dir, '/');
    if (s) *s = 0;
    mkdir(ST_T, 0755);
    mkdir(dir, 0755);
    f = fopen(path, "w");
    if (!f) return;
    fputs("#!/bin/sh\nexit 0\n", f);
    fclose(f);
    chmod(path, 0755);
}

static void shot(const drm_disp_t *d, const char *name)
{
    char path[512];
    FILE *f;
    if (!g_shots) return;
    snprintf(path, sizeof path, "%s/%s.ppm", g_shots, name);
    f = fopen(path, "wb");
    if (!f) { perror(path); return; }
    fprintf(f, "P6\n%d %d\n255\n", d->width, d->height);
    for (int i = 0; i < d->width * d->height; i++) {
        uint16_t p = d->fb[i];
        unsigned char rgb[3] = {
            (unsigned char)(((p >> 11) & 31) * 255 / 31),
            (unsigned char)(((p >> 5) & 63) * 255 / 63),
            (unsigned char)((p & 31) * 255 / 31),
        };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static void draw(drm_disp_t *d, const char *path, int scroll)
{
    g_scroll = scroll;
    invalidate_render_html_cache();
    render(d, path);
}

/* the page at its top, then (taller than the screen) in the middle and at its end */
static void shots(drm_disp_t *d, const char *path, const char *name)
{
    char n[128];
    if (!g_shots) return;
    draw(d, path, 0);
    shot(d, name);
    if (g_page_h > d->height + 8) {
        int end = g_page_h - d->height;
        draw(d, path, end / 2);
        snprintf(n, sizeof n, "%s-mid", name);
        shot(d, n);
        draw(d, path, end);
        snprintf(n, sizeof n, "%s-end", name);
        shot(d, n);
    }
    draw(d, path, 0);
}

static int page_index(const char *base)
{
    for (int i = 0; i < g_npages; i++) {
        const char *b = strrchr(g_pages[i], '/');
        if (!strcmp(b ? b + 1 : g_pages[i], base)) return i;
    }
    return -1;
}

static void st_idle(void)
{
    speedtest_clear_data();
    speedtest_hist_clear();
    g_st_installed = speedtest_binary_ready();
    g_st_state = g_st_installed ? ST_STATE_IDLE : ST_STATE_MISSING;
    snprintf(g_st_src, sizeof g_st_src, "auto");
    snprintf(g_st_dir, sizeof g_st_dir, "both");
    g_st_dur = 15;
    g_st_multi = 1;
    g_toast[0] = 0;
}

static void st_curves(int dl, int ul)
{
    for (int i = 0; i < dl; i++) speedtest_hist_push(g_st_dl_hist, &g_st_dl_n, 420.0 + 260.0 * sin(i * 0.45) + i * 9.0);
    for (int i = 0; i < ul; i++) speedtest_hist_push(g_st_ul_hist, &g_st_ul_n, 70.0 + 30.0 * cos(i * 0.6) + i * 1.5);
}

static void st_running(void)
{
    st_idle();
    g_st_state = ST_STATE_RUNNING;
    snprintf(g_st_phase, sizeof g_st_phase, "upload");
    snprintf(g_st_msg, sizeof g_st_msg, "上海电信 上传中");
    g_st_cur_mbps = 96.4;
    g_st_cur_peak = 121.7;
    st_curves(30, 14);
}

static void st_loop(void)
{
    st_idle();
    g_st_dur = 0;
    g_st_multi = 4;
}

static void st_done(void)
{
    st_idle();
    g_st_state = ST_STATE_DONE;
    g_st_have_result = 1;
    snprintf(g_st_phase, sizeof g_st_phase, "result");
    snprintf(g_st_node, sizeof g_st_node, "上海电信 5G 测速节点 (浦东)");
    snprintf(g_st_source, sizeof g_st_source, "cnspeed");
    snprintf(g_st_carrier, sizeof g_st_carrier, "中国电信");
    snprintf(g_st_city, sizeof g_st_city, "上海");
    g_st_dl_avg = 812.4; g_st_dl_peak = 955.1;
    g_st_ul_avg = 96.3;  g_st_ul_peak = 120.8;
    g_st_ping = 18.2;    g_st_jitter = 2.4;
    st_curves(30, 30);
}

/* the border box (html_view_rect gives the content box) */
static int rect(const char *sel, int *x, int *y, int *w, int *h)
{
    return html_view_rect_nth(sel, 0, x, y, w, h);
}

/* a and b (a above b) apart by at least 4 px */
static void gap_check(const char *tag, const char *sa, const char *sb)
{
    int ax, ay, aw, ah, bx, by, bw, bh;
    char what[256];
    if (!rect(sa, &ax, &ay, &aw, &ah) || !rect(sb, &bx, &by, &bw, &bh)) {
        snprintf(what, sizeof what, "%s: %s and %s laid out", tag, sa, sb);
        check(0, what);
        return;
    }
    snprintf(what, sizeof what, "%s: %s .. %s gap %d px (>= 4)", tag, sa, sb, by - (ay + ah));
    check(by - (ay + ah) >= 4, what);
}

/* one option row: a track inside the screen, n cells on one line, each label whole */
static void seg_check(const char *tag, const char *id, int which)
{
    int sx, sy, sw, sh, n, cnt, bad_line = 0, bad_h = 0, bad_fit = 0, bad_order = 0, prev_r = -1;
    const struct st_opt *opts = speedtest_seg_opts(which, &n);
    char sel[64], what[300];
    if (!rect(id, &sx, &sy, &sw, &sh)) {
        snprintf(what, sizeof what, "%s: %s laid out", tag, id);
        check(0, what);
        return;
    }
    snprintf(sel, sizeof sel, "%s .segc", id);
    cnt = html_view_rect_nth(sel, -1, &sx, &sx, &sx, &sx);
    rect(id, &sx, &sy, &sw, &sh);
    for (int k = 0; k < cnt; k++) {
        int x, y, w, h, tw;
        if (!html_view_rect_nth(sel, k, &x, &y, &w, &h)) { bad_line++; continue; }
        if (getenv("ST_DEBUG")) printf("  cell %d: %d,%d %dx%d\n", k, x, y, w, h);
        if (abs(y - sy) > 1 || abs(h - sh) > 1) bad_line++;       /* a second line would sit lower or grow the track */
        if (h < 36 || h > 44) bad_h++;
        tw = html_view_text_width_px(opts[k].lab, 14);
        if (tw + 8 > w) bad_fit++;
        if (prev_r >= 0 && x < prev_r - 1) bad_order++;
        prev_r = x + w;
    }
    snprintf(what, sizeof what, "%s: %s %dx%d at %d,%d: %d cells (want %d), %d off its line, %d outside 36..44 px, %d labels cut, %d overlaps",
             tag, id, sw, sh, sx, sy, cnt, n, bad_line, bad_h, bad_fit, bad_order);
    check(cnt == n && !bad_line && !bad_h && !bad_fit && !bad_order && sx >= 0 && sx + sw <= 320 && prev_r <= sx + sw + 1, what);
}

static void layout_checks(drm_disp_t *d, const char *path, const char *tag)
{
    static const char *const cards[] = { ".subtop", ".st-gauge", ".st-actionbar", ".st-lines", ".st-sum", ".st-options" };
    int x, y, w, h, x2, y2, w2, h2, inside = 1, loop;
    char what[256];

    draw(d, path, 0);
    for (size_t i = 0; i + 1 < sizeof cards / sizeof cards[0]; i++) gap_check(tag, cards[i], cards[i + 1]);
    for (size_t i = 0; i < sizeof cards / sizeof cards[0]; i++)
        if (rect(cards[i], &x, &y, &w, &h) && (x < 0 || x + w > 320)) inside = 0;
    snprintf(what, sizeof what, "%s: every card inside the 320 px screen", tag);
    check(inside, what);

    seg_check(tag, "#stsrcseg", SEG_ST_SRC);
    seg_check(tag, "#stdirseg", SEG_ST_DIR);
    seg_check(tag, "#stdurseg", SEG_ST_DUR);
    seg_check(tag, "#stmultiseg", SEG_ST_MULTI);
    gap_check(tag, "#stsrcseg", "#stdirseg");
    gap_check(tag, "#stdirseg", "#stdurseg");
    loop = rect(".stloop-warn", &x, &y, &w, &h);
    if (loop) {
        gap_check(tag, "#stdurseg", ".stloop-warn");
        gap_check(tag, ".stloop-warn", "#stmultiseg");
    } else {
        gap_check(tag, "#stdurseg", "#stmultiseg");
    }
    snprintf(what, sizeof what, "%s: loop warning %s", tag, loop ? "shown (循环)" : "not shown");
    check(loop == (g_st_dur == 0), what);

    if (getenv("ST_DEBUG") && rect(".stbtn", &x, &y, &w, &h)) printf("  stbtn %d,%d %dx%d\n", x, y, w, h);
    check(rect(".stbtn", &x, &y, &w, &h) && h >= 44 && x >= 0 && x + w <= 320, "start / stop button at least 44 px tall, inside the screen");
    snprintf(what, sizeof what, "%s: dial %s", tag, rect("#st-gauge-dial", &x, &y, &w, &h) && w >= 160 ? "laid out" : "missing");
    check(w >= 160, what);
    gap_check(tag, "#st-gauge-dial", ".st-pill");
    gap_check(tag, "#st-chart-dl", "#st-chart-ul");

    /* the result tiles: two to a row, apart */
    {
        int n = html_view_rect_nth(".stk", -1, &x, &x, &x, &x), ok = n == 4;
        int r[4][4];
        for (int k = 0; k < 4 && ok; k++) ok = html_view_rect_nth(".stk", k, &r[k][0], &r[k][1], &r[k][2], &r[k][3]);
        if (ok) {
            ok = r[0][1] == r[1][1] && r[2][1] == r[3][1] &&                     /* side by side (not wrapped) */
                 r[1][0] - (r[0][0] + r[0][2]) >= 4 && r[3][0] - (r[2][0] + r[2][2]) >= 4 &&
                 r[2][1] - (r[0][1] + r[0][3]) >= 4 && r[1][0] + r[1][2] <= 320 - 10;
        }
        rect(".st-sum", &x2, &y2, &w2, &h2);
        snprintf(what, sizeof what, "%s: result tiles 2 x 2, >= 4 px apart, inside the card (%d tiles)", tag, n);
        check(ok && r[1][0] + r[1][2] <= x2 + w2, what);
    }
}

/* armed segments: each cell of each option row arms its control (or nothing while a run is on) */
static void arm_checks(drm_disp_t *d, const char *path, int running)
{
    static const char *const ids[] = { "#stsrcseg", "#stdirseg", "#stdurseg", "#stmultiseg" };
    int bad = 0, total = 0;
    char what[200];
    draw(d, path, 0);
    for (int i = 0; i < 4; i++) {
        int sx, sy, sw, sh, n;
        (void)speedtest_seg_opts(SEG_ST_SRC + i, &n);
        if (!rect(ids[i], &sx, &sy, &sw, &sh)) { bad++; continue; }
        for (int k = 0; k < n; k++) {
            int which = 0, cn = 0, bx, by, bw, bh, cx = sx + sw * (2 * k + 1) / (2 * n), cy = sy + sh / 2;
            int hit = seg_arm_at(cx, cy, &which, &cn, &bx, &by, &bw, &bh);
            total++;
            if (running ? hit : !(hit && which == SEG_ST_SRC + i && cn == n &&
                                  clampi((cx - bx) * cn / bw, 0, cn - 1) == k)) bad++;
        }
    }
    snprintf(what, sizeof what, "%s: %d option cells, %d %s", running ? "running" : "idle", total, bad,
             running ? "armed (none may be)" : "not armed to their own cell");
    check(total == 13 && bad == 0, what);
}

int main(void)
{
    drm_disp_t disp = { .fd = -1, .fb = g_test_fb, .width = 320, .height = 480, .pitch = 640, .pitch_px = 320 };
    char what[256], sp[400], fp[400], conf[300];
    int x, y, w, h, fi, sx, sy, sw, sh;

    g_shots = getenv("ST_SHOT_DIR");
    if (g_shots && !g_shots[0]) g_shots = NULL;
#ifndef DEVUI_PLAIN_OPENWRT
    g_shots = NULL;            /* the frames are the U60's: plain OpenWrt (the ubus backend) */
#endif
    if (system("rm -rf " ST_T) != 0) return 1;
    mkdir(ST_T, 0755);

    paths_init();
    snprintf(g_conf_file, sizeof g_conf_file, "%s/devui.conf", ST_T);   /* never the real devui.conf */
    device_init();
    scan_pages();
    if (g_npages == 0) { fprintf(stderr, "no pages in %s\n", UI_DIR); return 1; }
    g_panel_rot = 0;
    html_view_init(disp.fb, disp.width, disp.height, disp.pitch_px, 0, resolve_ui_font());
    html_view_set_uidir(UI_DIR);
    {   /* ST_WALLPAPER=DIR: DIR/wallpaper.jpg and DIR/wallpaper.conf (the glass look) */
        const char *wd = getenv("ST_WALLPAPER");
        if (wd && wd[0]) {
            snprintf(g_wp_file, sizeof g_wp_file, "%s/wallpaper.jpg", wd);
            snprintf(g_wp_conf_file, sizeof g_wp_conf_file, "%s/wallpaper.conf", wd);
            (void)wallpaper_poll();
        }
    }
    (void)data_backend_init();
    (void)data_backend_commit_latest();
    if (device_update(data_model_tag())) scan_pages();
    fi = page_index("02-functions.html");
    check(fi >= 0, "02-functions.html is a page");
    snprintf(fp, sizeof fp, "%s", fi >= 0 ? g_pages[fi] : "");
    snprintf(sp, sizeof sp, "%s/subpages/speedtest.html", UI_DIR);

    /* ---- a run, not a lookup: argv[1] is test ---- */
    {
        static const char run[] = "/usr/bin/better-speedtest\0test\0--json\0--src\0auto\0";
        static const char nodes[] = "/usr/bin/better-speedtest\0nodes\0--src\0all\0";
        static const char ip[] = "/usr/bin/better-speedtest\0ip\0";
        static const char testx[] = "/usr/bin/better-speedtest\0testx\0";
        check(speedtest_cmdline_is_test(run, sizeof run - 1), "cmdline: better-speedtest test ... is a run");
        check(!speedtest_cmdline_is_test(nodes, sizeof nodes - 1), "cmdline: better-speedtest nodes (the web page's lookup) is not");
        check(!speedtest_cmdline_is_test(ip, sizeof ip - 1), "cmdline: better-speedtest ip is not");
        check(!speedtest_cmdline_is_test(testx, sizeof testx - 1), "cmdline: testx is not");
        check(speedtest_cmdline_is_test("/x\0test", 7) && !speedtest_cmdline_is_test("/x", 2), "cmdline: test without a trailing NUL; argv[0] alone");
    }

    /* ---- the binary and the tile ---- */
    check(speedtest_bin_path() == NULL, "no binary: none found");
    g_cur = fi;
    draw(&disp, fp, 0);
    check(!rect(".ft-speed", &x, &y, &w, &h), "no binary: no 网络测速 tile");
    mkexe(SPEEDTEST_BIN_FALLBACK);
    check(speedtest_bin_path() && !strcmp(speedtest_bin_path(), SPEEDTEST_BIN_FALLBACK), "only the plugin's: the plugin path");
    mkexe(SPEEDTEST_BIN_PRIMARY);
    check(speedtest_bin_path() && !strcmp(speedtest_bin_path(), SPEEDTEST_BIN_PRIMARY), "the package's and the plugin's: /usr/bin first");
    unlink(SPEEDTEST_BIN_FALLBACK);
    check(speedtest_bin_path() && !strcmp(speedtest_bin_path(), SPEEDTEST_BIN_PRIMARY), "only the package's: /usr/bin");
    draw(&disp, fp, 0);
    check(rect(".ft-speed", &x, &y, &w, &h) && x >= 0 && x + w <= 320, "installed: the 网络测速 tile on 02-functions.html");
    check(!strcmp(tap_action(x + w / 2, y + h / 2), "act:sub:speedtest.html"), "the tile opens subpages/speedtest.html");
    shot(&disp, "devui-02-functions");
    g_cur = 0;
    check(subpage_open("speedtest.html"), "speedtest.html opens as a second-level page");

    /* ---- the page in its states and themes ---- */
    for (int t = 0; t < NTHEMES; t++) {
        char tag[64], name[96];
        g_theme = t;
        st_idle();
        snprintf(tag, sizeof tag, "idle/%s", g_themes[t].cls);
        layout_checks(&disp, sp, tag);
        snprintf(name, sizeof name, "devui-speedtest-idle-%s", g_themes[t].cls);
        shots(&disp, sp, name);
        st_done();
        snprintf(tag, sizeof tag, "done/%s", g_themes[t].cls);
        layout_checks(&disp, sp, tag);
        snprintf(name, sizeof name, "devui-speedtest-done-%s", g_themes[t].cls);
        shots(&disp, sp, name);
    }
    g_theme = 0;
    st_running();
    layout_checks(&disp, sp, "running");
    check(rect("#stsrcseg.dis", &x, &y, &w, &h) && rect("#stmultiseg.dis", &x, &y, &w, &h), "running: the option rows dimmed (.dis)");
    check(rect(".stbtn.stop", &x, &y, &w, &h), "running: the button is 停止测速");
    shots(&disp, sp, "devui-speedtest-running");
    st_loop();
    layout_checks(&disp, sp, "loop-warn");
    check(rect(".stbtn.loop", &x, &y, &w, &h), "loop selected: the button is 开始循环测速");
    shots(&disp, sp, "devui-speedtest-loopwarn");

    /* ---- armed segments ---- */
    st_idle();
    arm_checks(&disp, sp, 0);
    check(ctrl_arm_decide(0, 14) == CTRL_RELEASE && ctrl_arm_decide(2, -12) == CTRL_RELEASE,
          "a vertical drag over an armed option row lets it go (the page scrolls)");
    check(g_st_dur == 15 && !strcmp(g_st_src, "auto"), "... and the options are untouched");
    rect("#stdurseg", &sx, &sy, &sw, &sh);
    check(!strcmp(tap_action(sx + sw * 7 / 8, sy + sh / 2), "act:stdur:0"), "a tap on 循环 is act:stdur:0");
    check(speedtest_option_act("stdur:0", 1000) && g_st_dur == 0, "a tap on 循环 sets the loop");
    draw(&disp, sp, 0);
    check(rect(".stloop-warn", &x, &y, &w, &h), "... and the loop warning shows");
    check(speedtest_seg_apply(SEG_ST_MULTI, 1, 1000) && g_st_multi == 4, "the end of a drag on 多源聚合 sets four sources");
    check(speedtest_seg_apply(SEG_ST_SRC, 3, 1000) && !strcmp(g_st_src, "cdn"), "the end of a drag on CDN sets the source");
    check(speedtest_option_act("stdir:dl", 1000) && !strcmp(g_st_dir, "dl"), "a tap on 仅下行 sets the direction");
    check(speedtest_option_act("stdir:bogus", 1000) && !strcmp(g_st_dir, "dl"), "an unknown option value changes nothing");
    check(!speedtest_option_act("netmode:x", 1000), "other actions are not the speed test's");

    /* kept in devui.conf; the run's parameters for the web page */
    save_conf();
    g_st_multi = 1; g_st_dur = 15;
    load_conf();
    check(g_st_multi == 4 && g_st_dur == 0, "st_multi and st_dur kept in devui.conf");
    snprintf(conf, sizeof conf, "%s", g_conf_file);
    speedtest_write_meta();
    {
        char *m = read_file(SPEEDTEST_META);
        snprintf(what, sizeof what, "meta: %s", m ? m : "(none)");
        if (strchr(what, '\n')) *strchr(what, '\n') = 0;
        check(m && strstr(m, "\"src\":\"cdn\"") && strstr(m, "\"dir\":\"dl\"") && strstr(m, "\"dur\":0") &&
              strstr(m, "\"multi\":4") && strstr(m, "\"node\":\"\""), what);
        free(m);
    }

    /* locked while a run is on */
    st_running();
    arm_checks(&disp, sp, 1);
    snprintf(g_st_src, sizeof g_st_src, "ookla");
    check(speedtest_option_act("stsrc:cdn", 2000) && !strcmp(g_st_src, "ookla") && !strcmp(g_toast, "测速进行中"),
          "running: a tap on an option only says 测速进行中");
    g_toast[0] = 0;
    check(!speedtest_seg_apply(SEG_ST_DUR, 0, 2000) && g_st_dur == 15 && !strcmp(g_toast, "测速进行中"),
          "running: the end of a drag changes nothing either");
    draw(&disp, sp, 0);
    check(rect(".toast", &x, &y, &w, &h), "running: the toast is on the page");
    g_toast[0] = 0;

    subpage_close();
    data_backend_close();
    if (system("rm -rf " ST_T) != 0) { /* nothing */ }
    printf("speedtest_ui_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
