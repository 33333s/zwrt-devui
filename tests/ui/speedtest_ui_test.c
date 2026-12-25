/*
 * speedtest_ui_test.c - the speed test page (subpages/speedtest.html) and its tile.
 *
 * Builds the real htmlmain.c (its main() renamed) with the better-speedtest paths moved into a scratch directory, so
 * nothing here touches /usr/bin, /data or the real /tmp/better-speedtest.* files (and nothing is started or killed).
 *   - the binary: /usr/bin first, then the ZTE plugin path; the 网络测速 tile on 02-functions.html only with one of them
 *   - the page in its states and the four themes: the ring, the four values, the source and node, and the start / stop
 *     button on the first screen; no two cards, rows or buttons nearer than 4 px, nothing past the 320 px screen, no text
 *     over another; the option rows each one track of equal cells on one line (no wrapped or cut label, 36..44 px tall)
 *   - speeds from 0 to four digits stay inside the ring and the halves of the result card
 *   - the log of a run, stage by stage (ping, node, the ring's level and colour), an error said in Chinese
 *   - the project named with its whole address, and its QR code
 *   - the last results shared with the web page's file: read, written once, 15 kept, three shown or all
 *   - the nodes: the list, many, long names, one chosen (--node), what may not go on a command line left out
 *   - back from the node and project pages is the speed test, where it was scrolled to
 *   - a sample is drawn over the page kept: no new layout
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
#define SPEEDTEST_HIST         ST_T "/st.hist.json"
#define SPEEDTEST_NODES        ST_T "/st.nodes.json"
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
    g_st_pick[0] = 0;
    g_st_picked = 0;
    g_st_starting = 0;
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
    g_st_ping = 18.2;    g_st_jitter = 2.4;  g_st_have_ping = 1;
    st_curves(30, 30);
}

static void st_fail(void)
{
    st_idle();
    g_st_state = ST_STATE_FAIL;
    snprintf(g_st_err, sizeof g_st_err, "连不上测速服务器");
}

static void st_long(void)
{
    st_done();
    snprintf(g_st_node, sizeof g_st_node, "Hong Kong Broadband Network Limited Data Center Tseung Kwan O <b> 香港宽频");
    snprintf(g_st_source, sizeof g_st_source, "ookla");
    g_st_multi = 4;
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

static const char *const k_cards[] = { ".subtop", ".st-gauge", ".st-res", ".st-node", ".st-actionbar", ".st-lines", ".st-options", ".st-hist", ".st-about" };
#define NCARDS (sizeof k_cards / sizeof k_cards[0])

/* no text of the page over another one, none cut by the screen's sides */
static int texts_bad(void)
{
    static struct hv_box b[512];
    int n = html_view_boxes(b, 512), bad = n < 0;
    for (int i = 0; i < n; i++) {
        if (b[i].kind != HV_TEXT) continue;
        if (b[i].x < 0 || b[i].x + b[i].w > 321) { bad++; if (getenv("ST_DEBUG")) printf("  text off the screen %d,%d %dx%d\n", b[i].x, b[i].y, b[i].w, b[i].h); }
        for (int j = i + 1; j < n; j++) {
            int ox, oy;
            if (b[j].kind != HV_TEXT) continue;
            ox = (b[i].x + b[i].w < b[j].x + b[j].w ? b[i].x + b[i].w : b[j].x + b[j].w) - (b[i].x > b[j].x ? b[i].x : b[j].x);
            oy = (b[i].y + b[i].h < b[j].y + b[j].h ? b[i].y + b[i].h : b[j].y + b[j].h) - (b[i].y > b[j].y ? b[i].y : b[j].y);
            if (ox > 1 && oy > 3) { bad++; if (getenv("ST_DEBUG")) printf("  texts %d,%d %dx%d and %d,%d %dx%d\n", b[i].x, b[i].y, b[i].w, b[i].h, b[j].x, b[j].y, b[j].w, b[j].h); }
        }
    }
    return bad;
}

static void layout_checks(drm_disp_t *d, const char *path, const char *tag)
{
    int x, y, w, h, x2, y2, w2, h2, inside = 1, loop, bad;
    char what[256], n1[16], n2[16];

    draw(d, path, 0);
    for (size_t i = 0; i + 1 < NCARDS; i++) gap_check(tag, k_cards[i], k_cards[i + 1]);
    for (size_t i = 0; i < NCARDS; i++)
        if (rect(k_cards[i], &x, &y, &w, &h) && (x < 0 || x + w > 320)) inside = 0;
    snprintf(what, sizeof what, "%s: every card inside the 320 px screen", tag);
    check(inside, what);
    bad = texts_bad();
    snprintf(what, sizeof what, "%s: %d texts over another or off the screen", tag, bad);
    check(!bad, what);

    seg_check(tag, "#stdirseg", SEG_ST_DIR);
    seg_check(tag, "#stdurseg", SEG_ST_DUR);
    seg_check(tag, "#stmultiseg", SEG_ST_MULTI);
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

    snprintf(what, sizeof what, "%s: the button at least 44 px tall, whole on the first screen", tag);
    check(rect(".stbtn", &x, &y, &w, &h) && h >= 44 && x >= 0 && x + w <= 320 && y + h <= 476, what);
    snprintf(what, sizeof what, "%s: the row of the source and node at least 44 px tall", tag);
    check(rect(".st-node", &x, &y, &w, &h) && h >= 44, what);

    /* the ring in its card, the pill in its opening: clear of the arc's ends and of the unit over it */
    check(rect("#st-gauge-dial", &x, &y, &w, &h) && rect(".st-gauge", &x2, &y2, &w2, &h2) && y >= y2 && y + 6 + 72 + 72 <= y2 + h2 + 24, "the ring is in its card");
    {
        int cx = x + w / 2, cy = y + 78, px, py, pw, ph;
        snprintf(what, sizeof what, "%s: the pill between the ends of the ring, under the unit", tag);
        check(rect(".st-pill", &px, &py, &pw, &ph) && abs(px + pw / 2 - cx) <= 1 && pw / 2 <= 51 - 5 + (py - cy - 51 > 0 ? 6 : 0) &&
              py >= cy + 34 + 4 && py + ph <= y2 + h2 - 4, what);
        if (getenv("ST_DEBUG")) printf("  pill %d,%d %dx%d ring %d,%d\n", px, py, pw, ph, cx, cy);
    }

    /* what is drawn natively fits: the speed in the ring, the value with its unit and the peak in their halves */
    {
        int up, vw, room, ok = 1;
        double v = speedtest_display_mbps(&up);
        if (v >= 0) { speedtest_num(n1, sizeof n1, v); ok = html_view_text_width_px(n1, 40) <= 2 * 67 - 12; }
        for (int k = 0; k < 2 && ok; k++) {
            double r = g_st_have_result ? (k ? g_st_ul_avg : g_st_dl_avg) : k ? st_hist_avg(g_st_ul_hist, g_st_ul_n) : st_hist_avg(g_st_dl_hist, g_st_dl_n);
            speedtest_num(n1, sizeof n1, r);
            speedtest_num(n2, sizeof n2, k ? g_st_ul_peak : g_st_dl_peak);
            ok = rect(k ? "#st-v-ul" : "#st-v-dl", &x, &y, &room, &h);
            vw = html_view_text_width_px(n1, 26) + 1 + 5 + html_view_text_width_px("Mbps", 12);
            ok = ok && vw <= room;
            snprintf(what, sizeof what, "峰值 %s", n2);
            ok = ok && rect(k ? "#st-p-ul" : "#st-p-dl", &x2, &y2, &w2, &h2) && html_view_text_width_px(what, 12) <= w2 && y2 + h2 <= y && x2 - x >= 40;
        }
        snprintf(what, sizeof what, "%s: the numbers fit the ring and the halves", tag);
        check(ok, what);
    }
    {
        int a[4], b[4], ok = html_view_rect_nth(".st-line-chart", 0, &a[0], &a[1], &a[2], &a[3]) && html_view_rect_nth(".st-line-chart", 1, &b[0], &b[1], &b[2], &b[3]);
        snprintf(what, sizeof what, "%s: the two curves side by side, apart", tag);
        check(ok && a[1] == b[1] && abs(a[2] - b[2]) <= 2 && b[0] - (a[0] + a[2]) >= 8 && b[0] + b[2] <= 300, what);
    }
}

/* the page the finger is on: what a tap in the middle of the box means */
static const char *tap_on(const char *sel, int nth)
{
    int x, y, w, h;
    return html_view_rect_nth(sel, nth, &x, &y, &w, &h) ? tap_action(x + w / 2, y + h / 2) : "";
}

static int put(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    fputs(text, f);
    return fclose(f) == 0;
}

static void log_checks(drm_disp_t *d, const char *sp)
{
#define L_START "{\"phase\":\"start\",\"msg\":\"iface=wwan0\"}\n{\"phase\":\"geo\",\"msg\":\"电信/上海/上海\"}\n"
#define L_NODE  "{\"phase\":\"node\",\"msg\":\"上海电信 5G 10.1.2.3:8080 ping=18ms 下载中\"}\n"
#define L_DL    "{\"phase\":\"download\",\"t\":1,\"mbps\":400.5,\"peak\":400.5}\n{\"phase\":\"download\",\"t\":2,\"mbps\":900.5,\"peak\":920}\n"
#define L_UL    "{\"phase\":\"node\",\"msg\":\"上海电信 5G 上传中\"}\n"
#define L_RES   "{\"phase\":\"result\",\"node\":\"AT\\u0026T \\\"5G\\\"\",\"source\":\"cnspeed\",\"carrier\":\"电信\",\"city\":\"上海\",\"dl_avg\":812.4,\"dl_peak\":955.1,\"ul_avg\":96.3,\"ul_peak\":120.8,\"dl_conns\":12,\"ul_conns\":6,\"ping\":18.24,\"jitter\":2.4}\nDONE\n"
    static const float at[] = { 0, 1, 10, 50, 100, 500, 1000, 2500, 5000, 9999 };
    int up, ok = 1, x, y, w, h;
    const char *cls;
    char what[300];
#define RUN(t) (put(SPEEDTEST_LOG, t), speedtest_poll(1), g_st_state = ST_STATE_RUNNING, g_st_err[0] = 0)
    st_idle();
    RUN(L_START);
    check(speedtest_stage() == SG_PREP && speedtest_moving() && speedtest_display_mbps(&up) < 0, "log: before a node: no speed, the ring turns");
    draw(d, sp, 0);
    RUN(L_START L_NODE);
    check(speedtest_stage() == SG_DL && g_st_have_ping && g_st_ping == 18.0 && !strcmp(g_st_run_node, "上海电信 5G"), "log: the node without its address, and the ping");
    RUN(L_START "{\"phase\":\"node\",\"msg\":\"Vodafone (Ookla) ping=7ms\"}\n");
    check(speedtest_stage() == SG_PING && g_st_ping == 7.0 && !strcmp(g_st_run_node, "Vodafone (Ookla)"), "log: the ping alone is a stage of its own");
    RUN(L_START L_NODE L_DL);
    check(speedtest_stage() == SG_DL && speedtest_display_mbps(&up) == 900.5 && !up && g_st_dl_peak == 920.0 && st_hist_avg(g_st_dl_hist, g_st_dl_n) == 650.5,
          "log: downloading: the speed now, its peak, the average so far");
    check(!strcmp(speedtest_phase_pill(&cls), "下行测速") && !strcmp(cls, "dl"), "... the pill 下行测速 in the colour of the download");
    RUN(L_START L_NODE L_DL L_UL);
    check(speedtest_stage() == SG_UL && speedtest_display_mbps(&up) == 0.0 && up && g_st_dl_peak == 920.0, "log: the upload starts from 0, the download stays");
    /* the network goes in the middle of a run: the program leaves out a speed of 0 (Progress.Mbps, omitempty) */
    {
#define L_9 L_DL "{\"phase\":\"download\",\"t\":3,\"mbps\":800,\"peak\":920}\n"
#define L_0(t) "{\"phase\":\"download\",\"t\":" t ",\"peak\":920}\n"
        double avg, r0;
        int n;
        RUN(L_START L_NODE L_9);
        g_st_ring_at = 0; r0 = speedtest_ring(); avg = st_hist_avg(g_st_dl_hist, g_st_dl_n); n = g_st_dl_n;
        RUN(L_START L_NODE L_9 L_0("4"));
        g_st_ring_at = 0;
        check(r0 > .5 && speedtest_display_mbps(&up) == 0.0 && speedtest_ring() == 0.f && speedtest_stage() == SG_DL, "log: a line without mbps: the speed and the ring go to 0");
        check(g_st_dl_n == n + 1 && g_st_dl_hist[n] == 0 && st_hist_avg(g_st_dl_hist, g_st_dl_n) < avg, "... the curve ends at 0, the average falls");
        check(g_st_dl_peak == 920.0 && g_st_cur_peak == 920.0, "... the peak stays");
        avg = st_hist_avg(g_st_dl_hist, g_st_dl_n);
        put(SPEEDTEST_LOG, L_START L_NODE L_9 L_0("4") "{\"phase\":\"download\",\"t\":5}\n");
        check(speedtest_poll(1) && st_hist_avg(g_st_dl_hist, g_st_dl_n) < avg, "... a second one is drawn too: the average falls on");
        check(g_st_dl_peak == 920.0, "... and a line without a peak keeps it");
        RUN(L_START L_NODE L_9 "{\"phase\":\"upload\",\"t\":1}\n");
        check(speedtest_stage() == SG_UL && g_st_ul_peak == 0.0 && g_st_dl_peak == 920.0 && speedtest_display_mbps(&up) == 0.0 && up, "log: an upload that starts at 0 has neither the download's speed nor its peak");
        RUN(L_START L_NODE L_9 L_0("4") "{\"phase\":\"download\",\"t\":5,\"mbps\":700,\"peak\":920}\n");
        check(speedtest_display_mbps(&up) == 700.0, "log: the network back: the speed too");
    }
    unlink(SPEEDTEST_HIST);
    put(SPEEDTEST_META, "{\"src\":\"auto\",\"dir\":\"both\",\"dur\":15,\"multi\":4}");
    put(SPEEDTEST_LOG, L_START L_NODE L_DL L_UL L_RES);
    speedtest_poll(1);
    check(g_st_state == ST_STATE_DONE && !strcmp(g_st_node, "AT&T \"5G\"") && speedtest_display_mbps(&up) == 812.4 && !speedtest_moving(), "log: the result; \\u0026 and \\\" read; the ring stands still");
    check(g_st_nruns == 1 && !strcmp(g_st_runs[0].node, "AT&T \"5G\"") && g_st_runs[0].dl == 812.4, "a finished run is written to the results and read back");
    {
        char *h1 = read_file(SPEEDTEST_HIST), sig[96], want[96];
        struct stat st;
        stat(SPEEDTEST_LOG, &st);
        snprintf(want, sizeof want, "%ld:%ld:812.40:96.30:18.24", (long)st.st_mtime, (long)st.st_size);
        check(h1 && speedtest_json_str(h1, "_sig", sig, sizeof sig) && !strcmp(sig, want) && strstr(h1, "\"multi\": 4") && strstr(h1, "\"dl_conns\": 12"),
              "... under the mark the web service gives it, with the run's parameters");
        for (int k = 0; k < 3; k++) speedtest_poll(1);
        check(g_st_nruns == 1, "... once");
        free(h1);
    }
    RUN(L_START L_NODE L_DL L_UL L_RES);
    check(speedtest_stage() == SG_DONE && !strcmp(speedtest_phase_pill(&cls), "循环测速中"), "log: the loop between two rounds keeps the result");
    put(SPEEDTEST_LOG, L_START "{\"phase\":\"error\",\"msg\":\"就近节点: Get \\\"http://x\\\": dial tcp: lookup x: no such host\"}\nDONE\n");
    speedtest_poll(1);
    draw(d, sp, 0);
    check(g_st_state == ST_STATE_FAIL && !strcmp(g_st_err, "连不上测速服务器") && rect(".st-ns.bad", &x, &y, &w, &h), "log: no network: 连不上测速服务器, on the page in red");
    {   /* the program's own errors, in a few words */
        static const char *const e[][2] = { { "Cloudflare 下载失败(URL 失效/不可达?)", "节点下载失败" }, { "x 上传失败(0字节)", "节点上传失败" },
            { "所有就近节点测速失败(见上)", "就近的节点都测不通" }, { "Speedtest.net 源获取失败: config-sdk HTTP 500", "没有取到节点" },
            { "就近节点: HTTP 502", "没有取到节点" }, { "无可用测速源", "没有可用的节点" }, { "就近节点: Get \"http://x\": EOF", "连不上测速服务器" }, { "", "测速失败" } };
        int bad = 0;
        for (size_t i = 0; i < sizeof e / sizeof e[0]; i++) bad += strcmp(speedtest_err_text(e[i][0]), e[i][1]) != 0;
        check(!bad, "errors of the program in a few words, nothing in brackets");
    }
    for (size_t i = 1; i < sizeof at / sizeof at[0]; i++) ok = ok && speedtest_level(at[i]) >= speedtest_level(at[i - 1]);
    snprintf(what, sizeof what, "the ring's level rises from 0 to 1: 10 %.2f, 100 %.2f, 1000 %.2f", speedtest_level(10), speedtest_level(100), speedtest_level(1000));
    check(ok && speedtest_level(0) == 0.f && speedtest_level(9999) == 1.f && speedtest_level(100) > .3f && speedtest_level(1000) < .85f, what);
    unlink(SPEEDTEST_LOG);
#undef RUN
}

static void hist_checks(drm_disp_t *d, const char *sp)
{
    char what[200], o[4096] = "[";
    int n;
    st_idle();
    for (int i = 0; i < 20; i++)
        snprintf(o + strlen(o), sizeof o - strlen(o), "%s{\"_sig\":\"s%d\",\"ts\":%ld,\"node\":\"%s\",\"source\":\"ookla\",\"dl_avg\":%d.5,\"ul_avg\":%d,\"ping\":9}", i ? "," : "",
                 i, 1798200000L - i, i == 1 ? "Hong Kong Broadband Network Limited Data Center {x}" : "a } b", 4321 / (i + 1), i == 2 ? 0 : 1234);
    strcat(o, "]\n");
    put(SPEEDTEST_HIST, o);
    speedtest_poll(1);
    check(g_st_nruns == ST_RUNS && !strcmp(g_st_runs[0].node, "a } b"), "results: at most 15 read, braces in a name");
    g_st_hist_all = 0;
    draw(d, sp, 0);
    n = html_view_rect_nth(".st-hr", -1, &n, &n, &n, &n);
    check(n == 3 && !strcmp(tap_on(".st-hh", 0), "act:sthist"), "results: three shown, a tap on the title shows them all");
    check(speedtest_page_act("sthist", 1), "... that tap");
    draw(d, sp, 0);
    n = html_view_rect_nth(".st-hr", -1, &n, &n, &n, &n);
    snprintf(what, sizeof what, "results: all %d, the page %d px (the scroll buffer has %d)", n, g_page_h, SCROLLMAX);
    check(n == ST_RUNS && g_page_h <= SCROLLMAX && !texts_bad(), what);
    shots(d, sp, "devui-speedtest-results");
    g_st_hist_all = 0;
    put(SPEEDTEST_HIST, "[ {\"_sig\":\"cut off");
    speedtest_hist_sync();
    check(g_st_nruns == 0, "results: a damaged file is none");
    unlink(SPEEDTEST_HIST);
    speedtest_hist_sync();
    draw(d, sp, 0);
    { int x, y, w, h; check(g_st_nruns == 0 && rect(".st-hnone", &x, &y, &w, &h), "results: none, said so"); }
}

static void nodes_checks(drm_disp_t *d, const char *sp)
{
    static char o[40000];
    char np[400], ap[400], what[200];
    int x, y, w, h, n, max;
    st_idle();
    snprintf(np, sizeof np, "%s/subpages/nodes-speedtest.html", UI_DIR);
    snprintf(ap, sizeof ap, "%s/subpages/about-speedtest.html", UI_DIR);
    strcpy(o, "[\n");
    for (int i = 0; i < 90; i++)
        snprintf(o + strlen(o), sizeof o - strlen(o), "%s  {\n    \"name\": \"%s %d\",\n    \"source\": \"%s\",\n    \"city\": \"%s\"\n  }", i ? ",\n" : "",
                 i == 3 ? "bad' ; reboot" : i % 3 ? "Hong Kong Broadband Network Limited Data Center Tseung Kwan O 香港宽频" : "上海电信", i, i % 3 == 0 ? "cnspeed" : i % 3 == 1 ? "ookla" : "cdn", "上海");
    strcat(o, "\n]\n");
    put(SPEEDTEST_NODES, o);

    draw(d, sp, 0);
    check(!strcmp(tap_on(".st-node", 0), "act:stnodes"), "a tap on the source and node opens the nodes");
    g_scroll = 120;
    check(speedtest_page_act("stnodes", 1) && !strcmp(g_subpage, "nodes-speedtest.html") && g_st_nodes_state == ST_NODES_OK, "nodes: a fresh list is used, nothing asked");
    n = 0;
    for (int i = 0; i < g_st_nnodes; i++) n += strstr(g_st_nodes[i].name, "reboot") != NULL;
    check(g_st_nnodes == ST_NODES_MAX && !n && !strcmp(g_st_nodes[0].src, "cnspeed"), "nodes: 80 at most, 全球网测 first, none with a quote or ;");
    draw(d, np, 0);
    n = html_view_rect_nth(".st-nl", -1, &x, &x, &x, &x);
    snprintf(what, sizeof what, "nodes: %d rows, the page %d px (the scroll buffer has %d), long names on two lines", n, g_page_h, SCROLLMAX);
    check(n >= 20 && n <= ST_NODES_SHOWN && g_page_h <= SCROLLMAX && !texts_bad() && html_view_rect_nth(".st-nl", n - 1, &x, &y, &w, &h) && h >= 64 && h < 80 &&
          html_view_rect_nth(".st-nl", 0, &x, &y, &w, &h) && h >= 44 && h < 60, what);
    {
        char a[700], b[700];
        check(speedtest_name_html(a, sizeof a, "Hong Kong Broadband Network Limited Data Center Tseung Kwan O 12", 14, 232) == 2 &&
              speedtest_name_html(b, sizeof b, "Hong Kong Broadband Network Limited Data Center Tseung Kwan O 13", 14, 232) == 2 &&
              strcmp(a, b) && strstr(a, " 12") && !strncmp(a, "Hong Kong Broadband Network<br>…", strlen("Hong Kong Broadband Network<br>…")), "nodes: two long names that differ at their end can be told apart, broken after a word");
        check(speedtest_name_html(a, sizeof a, "香港宽频网络有限公司将军澳数据中心第一机房测速节点<b>", 14, 232) == 2 && strstr(a, "&lt;b&gt;") && speedtest_name_html(a, sizeof a, "上海电信", 14, 232) == 1 && !strcmp(a, "上海电信"),
              "nodes: a long Chinese name on two lines, a short one on one");
    }
    seg_check("nodes", "#stsrcseg", SEG_ST_SRC);
    gap_check("nodes", ".st-options", ".st-nd");
    gap_check("nodes", ".st-nd", ".st-nlist");
    gap_check("nodes", ".st-nlist", ".st-nmore");
    gap_check("nodes", ".st-nmore", ".st-nre");
    shots(d, np, "devui-speedtest-nodes");
    check(speedtest_seg_apply(SEG_ST_SRC, 3, 1), "nodes: the source CDN");
    draw(d, np, 0);
    check(html_view_rect_nth(".st-nl", -1, &x, &x, &x, &x) < ST_NODES_SHOWN, "... only its nodes are shown");
    check(!strncmp(tap_on(".st-nl", 1), "act:stnode:", 11), "... a tap on one chooses it");
    check(speedtest_page_act(tap_on(".st-nl", 1) + 4, 1) && !strcmp(g_subpage, "speedtest.html") && g_scroll == 120, "a node chosen: back on the speed test, where it was scrolled to");
    check(!strcmp(g_st_src, "cdn") && speedtest_node_ok(g_st_pick) && !strncmp(g_st_pick, "Hong Kong", 9) && strlen(g_st_pick) > 70 && isdigit((unsigned char)g_st_pick[strlen(g_st_pick) - 1]), "... its source, its long name to the end");
    draw(d, sp, 0);
    check(!texts_bad(), "... on the page, on one line");
    {   /* the run gets it, and the web page is told */
        char *a, *m;
        put(SPEEDTEST_BIN_PRIMARY, "#!/bin/sh\nprintf '%s|' \"$@\" > " ST_T "/args\n");
        speedtest_start();
        for (int i = 0; i < 50 && access(ST_T "/args", F_OK) != 0; i++) usleep(20000);
        usleep(50000);
        a = read_file(ST_T "/args");
        m = read_file(SPEEDTEST_META);
        snprintf(what, sizeof what, "|--node|%s|", g_st_pick);
        check(a && strstr(a, "test|--json|--src|cdn|--dur|15|") && strstr(a, what), "a run with the node: --node and its name, one argument");
        snprintf(what, sizeof what, "\"node\":\"%s\"", g_st_pick);
        check(m && strstr(m, what), "... and in the parameters for the web page");
        free(a); free(m);
        unlink(SPEEDTEST_LOG);
        st_idle();
    }
    {   /* just started, its process not there yet (here: never): no failure, no 开始测速 for two seconds */
        put(SPEEDTEST_BIN_PRIMARY, "#!/bin/sh\nexit 0\n");
        speedtest_start();
        speedtest_poll(1);
        check(g_st_state == ST_STATE_RUNNING, "just started, nothing in the log: running");
        put(SPEEDTEST_LOG, L_START);
        speedtest_poll(1);
        check(g_st_state == ST_STATE_RUNNING && !g_st_err[0], "... with its first lines: running, no 测速失败");
        put(SPEEDTEST_LOG, L_START "{\"phase\":\"error\",\"msg\":\"无候选节点\"}\nDONE\n");
        speedtest_poll(1);
        check(g_st_state == ST_STATE_FAIL, "... an error is said at once");
        put(SPEEDTEST_LOG, L_START);
        g_st_start_at = millis() - ST_START_MS;
        speedtest_poll(1);
        check(g_st_state == ST_STATE_FAIL && !g_st_starting, "... two seconds on without a process: ended");
        unlink(SPEEDTEST_LOG);
        speedtest_start(); speedtest_stop(); speedtest_poll(1);
        check(g_st_state == ST_STATE_IDLE, "stopped at once: idle");
        st_idle();
    }
    snprintf(g_st_pick, sizeof g_st_pick, "x");
    g_st_multi = 4;
    snprintf(g_st_src, sizeof g_st_src, "ookla");
    check(!strstr(speedtest_node_row_html(), "多源聚合"), "a node of Ookla or CDN is tested alone: no 多源聚合 beside it");
    snprintf(g_st_src, sizeof g_st_src, "cnspeed");
    check(strstr(speedtest_node_row_html(), "多源聚合") != NULL, "... 全球网测 takes several of that name");
    g_st_multi = 1;
    speedtest_seg_apply(SEG_ST_SRC, 2, 1);
    speedtest_seg_apply(SEG_ST_SRC, 1, 1);
    check(!g_st_pick[0], "another source forgets the node");
    check(!speedtest_node_ok("a'b") && !speedtest_node_ok("$(x)") && !speedtest_node_ok("a`b") && !speedtest_node_ok("-x") && !speedtest_node_ok("") && speedtest_node_ok("AT T (Ookla)"),
          "no quote, $, ` or leading - on the command line");
    snprintf(g_st_src, sizeof g_st_src, "auto");

    /* asked for in the background */
    put(SPEEDTEST_BIN_PRIMARY, "#!/bin/sh\nsleep 0.2\necho '[{\"name\":\"n1\",\"source\":\"cdn\"}]'\n");
    speedtest_nodes_ask(1);
    check(g_st_nodes_state == ST_NODES_BUSY && !speedtest_nodes_poll(millis()), "nodes: asked for in the background");
    subpage_open("nodes-speedtest.html");
    draw(d, np, 0);
    check(rect(".st-nmsg", &x, &y, &w, &h) && !rect(".st-nre", &x, &y, &w, &h), "... 正在获取节点");
    shots(d, np, "devui-speedtest-nodes-wait");
    for (int i = 0; i < 100 && g_st_nodes_state == ST_NODES_BUSY; i++) { usleep(20000); (void)speedtest_nodes_poll(millis()); }
    check(g_st_nodes_state == ST_NODES_OK && g_st_nnodes == 1 && !strcmp(g_st_nodes[0].name, "n1"), "... and there");
    put(SPEEDTEST_BIN_PRIMARY, "#!/bin/sh\nexit 1\n");
    unlink(SPEEDTEST_NODES);
    speedtest_nodes_ask(1);
    for (int i = 0; i < 100 && g_st_nodes_state == ST_NODES_BUSY; i++) { usleep(20000); (void)speedtest_nodes_poll(millis()); }
    draw(d, np, 0);
    check(g_st_nodes_state == ST_NODES_FAIL && !strcmp(tap_on(".st-nre", 0), "act:streload"), "nodes: none came: said so, a button to ask again");
    st_running();
    subpage_open("speedtest.html");
    draw(d, sp, 0);
    check(speedtest_page_act("stnodes", 1) && !strcmp(g_subpage, "speedtest.html") && !strcmp(g_toast, "测速进行中"), "a run is on: the nodes stay closed, 测速进行中");
    g_toast[0] = 0;

    /* the project */
    st_idle();
    draw(d, sp, 0);
    max = g_page_h - 480;
    check(!strcmp(tap_on(".subr", 0), "act:stabout") && !strcmp(tap_on(".subback", 0), "act:backfunc"), "开源项目 in the title row, beside 返回");
    draw(d, sp, max);
    check(!strcmp(tap_on(".st-about", 0), "act:stabout") && rect(".st-about", &x, &y, &w, &h) && y + h <= 480 && html_view_text_width_px(SPEEDTEST_REPO, 13) <= 274,
          "better-speedtest with its whole address at the end of the page, on one line");
    g_scroll = max;
    check(speedtest_page_act("stabout", 1) && !strcmp(g_subpage, "about-speedtest.html"), "a tap on it opens the project's page");
    draw(d, ap, 0);
    shots(d, ap, "devui-speedtest-about");
    check(g_page_h <= 480 && !texts_bad() && rect("#st-qr", &x, &y, &w, &h) && x >= 0 && x + w <= 320, "the project's page: one screen");
    {   /* the code on the screen, module by module */
        static qr_t q;
        int px, x0, y0, bad = 0;
        qr_encode(&q, "https://github.com/Gaimoydev/better-speedtest");
        px = w / (q.size + 8);
        x0 = x + (w - q.size * px) / 2; y0 = y + (h - q.size * px) / 2;
        for (int r = -4; r < q.size + 4; r++)
            for (int k = -4; k < q.size + 4; k++) {
                int dark = r >= 0 && k >= 0 && r < q.size && k < q.size && q.m[r][k];
                bad += d->fb[(y0 + r * px + px / 2) * 320 + x0 + k * px + px / 2] != (dark ? 0 : 0xFFFF);
            }
        snprintf(what, sizeof what, "its QR code: the https address, %d modules of %d px, %d wrong", q.size, px, bad);
        check(q.size > 0 && px >= 6 && !bad, what);
    }
    subpage_back();
    check(!strcmp(g_subpage, "speedtest.html") && g_scroll == max, "back from it: the speed test, where it was scrolled to");
    subpage_back();
    check(!g_subpage[0], "back from the speed test: the page it was opened from");
    subpage_open("speedtest.html");
}

/* the edge drag back from the node page shows and reaches the speed test */
static void edge_back_checks(drm_disp_t *d)
{
    subpage_open("nodes-speedtest.html");
    g_st_scroll = 0;
    draw(d, g_subpage_path, 0);
    check(back_pull_ok(4) && back_pull_begin(d) && !strcmp(g_subpage, "nodes-speedtest.html"), "edge drag on the node page");
    back_pull_end(d, 200, 0);
    check(!strcmp(g_subpage, "speedtest.html"), "... let go: the speed test");
    back_pull_begin(d);
    back_pull_end(d, 200, 0);
    check(!g_subpage[0], "... again: the page it was opened from");
    subpage_open("speedtest.html");
}

/* the holiday decorations stay off these pages: nothing over a number or a button */
static void season_checks(drm_disp_t *d)
{
    static const char *const pages[] = { "speedtest.html", "nodes-speedtest.html", "about-speedtest.html" };
    static uint16_t a[320 * 480];
    char p[400];
    int was = g_season_mode, bad = 0;
    st_done();
    for (int i = 0; i < 3; i++) {
        snprintf(p, sizeof p, "%s/subpages/%s", UI_DIR, pages[i]);
        g_season_mode = SEASON_OFF; draw(d, p, 0);
        memcpy(a, d->fb, sizeof a);
        g_season_mode = SEASON_ON; draw(d, p, 0);
        bad += memcmp(a, d->fb, sizeof a) != 0;
    }
    g_season_mode = was;
    check(!bad, "the holiday decorations on: the three pages as without them");
}

static double cpu_ms(void) { struct timespec t; clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

/* a new sample is drawn over the page kept: the same picture as a page made anew, and cheaper */
static void redraw_checks(drm_disp_t *d, const char *sp)
{
    static uint16_t a[320 * 480];
    char what[200];
    double t0, full, kept;
    st_running();
    draw(d, sp, 0);
    g_st_cur_mbps = 1234.5; g_st_ul_peak = 1300; speedtest_hist_push(g_st_ul_hist, &g_st_ul_n, 1234.5);
    g_st_ring_at = 0;
    render(d, sp);
    memcpy(a, d->fb, sizeof a);
    g_st_ring_at = 0;
    draw(d, sp, 0);
    check(!memcmp(a, d->fb, sizeof a), "a sample over the page kept: the same picture as made anew");
    t0 = cpu_ms();
    for (int i = 0; i < 40; i++) { g_st_cur_mbps = 300 + i; draw(d, sp, 0); }
    full = (cpu_ms() - t0) / 40;
    t0 = cpu_ms();
    for (int i = 0; i < 40; i++) { g_st_cur_mbps = 300 + i; render(d, sp); }
    kept = (cpu_ms() - t0) / 40;
    snprintf(what, sizeof what, "a sample costs %.2f ms here, a page made anew %.2f ms", kept, full);
    check(kept < full * .7, what);
}

/* armed segments: each cell of each option row arms its control (or nothing while a run is on) */
static void arm_checks(drm_disp_t *d, const char *path, int running)
{
    static const char *const ids[] = { "#stsrcseg", "#stdirseg", "#stdurseg", "#stmultiseg" };
    char np[400], what[200];
    int bad = 0, total = 0;
    snprintf(np, sizeof np, "%s/subpages/nodes-speedtest.html", UI_DIR);
    for (int i = 0; i < 4; i++) {
        int sx, sy, sw, sh, n;
        draw(d, i ? path : np, 0);                 /* the source is on the page of the nodes */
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
        st_fail();
        snprintf(tag, sizeof tag, "failed/%s", g_themes[t].cls);
        layout_checks(&disp, sp, tag);
        st_done();
        snprintf(tag, sizeof tag, "done/%s", g_themes[t].cls);
        layout_checks(&disp, sp, tag);
        snprintf(name, sizeof name, "devui-speedtest-done-%s", g_themes[t].cls);
        shots(&disp, sp, name);
    }
    g_theme = 0;
    st_running();
    layout_checks(&disp, sp, "running");
    check(rect("#stdirseg.dis", &x, &y, &w, &h) && rect("#stmultiseg.dis", &x, &y, &w, &h), "running: the option rows dimmed (.dis)");
    check(rect(".stbtn.stop", &x, &y, &w, &h), "running: the button is 停止测速");
    shots(&disp, sp, "devui-speedtest-running");
    {   /* speeds of every length, down and up */
        static const double v[] = { 0.0, 0.4, 9.9, 99.9, 100.0, 888.8, 999.9, 1000.0, 4888.8, 9999.9 };
        for (size_t i = 0; i < sizeof v / sizeof v[0]; i++) {
            char tag[64];
            st_done();
            g_st_dl_avg = g_st_dl_peak = g_st_ul_avg = g_st_ul_peak = v[i];
            snprintf(tag, sizeof tag, "%.1f Mbps", v[i]);
            layout_checks(&disp, sp, tag);
        }
        speedtest_num(what, sizeof what, 999.96); check(!strcmp(what, "1000"), "999.96 is 1000, not 1000.0");
        speedtest_num(what, sizeof what, 99.95);  check(strlen(what) == 5 || !strcmp(what, "99.9"), "99.95 has one decimal");
    }
    st_long();
    layout_checks(&disp, sp, "a long node name, four sources");
    shots(&disp, sp, "devui-speedtest-long");
    log_checks(&disp, sp);
    hist_checks(&disp, sp);
    nodes_checks(&disp, sp);
    edge_back_checks(&disp);
    season_checks(&disp);
    redraw_checks(&disp, sp);
    mkexe(SPEEDTEST_BIN_PRIMARY);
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
