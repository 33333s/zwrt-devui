/*
 * carrier_rows_test.c - the signal page's carrier list in 5G SA (and LTE) as the modem service
 * gives it.
 *
 * Builds the real htmlmain.c (its main() renamed, data_refresh() fed from here) and reads the
 * CARRIERS token of 01-signal.html for each case:
 *   SA 1 to 6 carriers, in use and standing by; one only QMI's band list gives; no bandwidth known
 *   NSA / EN-DC, LTE alone, no service, the high-speed-rail note, the extra figures
 * The title has the bandwidth in use only, every carrier a line of its own (band, role and bandwidth, figures, bars), what
 * stands by is grey and says so, nothing is cut off or beside its line.
 *
 * usage: carrier_rows_test   (run by tests/ui/ui_tests.sh)
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <string.h>
#include "data.h"
static devui_data_t g_case;
static int test_data_refresh(devui_data_t *d) { *d = g_case; return 1; }
#define data_refresh test_data_refresh
#define main devui_main
#include "../../src/htmlmain.c"
#undef main
#undef data_refresh

static int g_fail, g_checks;
#ifdef DEVUI_PLAIN_OPENWRT
#define BUILD "plain OpenWrt"
#else
#define BUILD "datad"
#endif

static void check(int ok, const char *what, const char *html)
{
    g_checks++;
    if (!ok) g_fail++;
    printf("%s [%s] %s\n", ok ? "ok  " : "FAIL", BUILD, what);
    if (!ok && html) printf("     CARRIERS: %s\n", html);
}

/* the CARRIERS token for the case in g_case */
static const char *carriers(void)
{
    static struct kv t[256];
    char path[300];
    int n;
    snprintf(path, sizeof path, "%s/01-signal.html", UI_DIR);
    n = build_kv(t, path);
    for (int i = 0; i < n; i++)
        if (!strcmp(t[i].k, "CARRIERS")) return t[i].v;
    return "";
}

static int count(const char *s, const char *what)
{
    int c = 0;
    for (const char *p = s; (p = strstr(p, what)) != NULL; p += strlen(what)) c++;
    return c;
}

static void sa_base(void)
{
    memset(&g_case, 0, sizeof g_case);
    snprintf(g_case.net_type, sizeof g_case.net_type, "5G SA");
    snprintf(g_case.band, sizeof g_case.band, "n78");
    snprintf(g_case.nr_band, sizeof g_case.nr_band, "n78");
    snprintf(g_case.nr_bw, sizeof g_case.nr_bw, "100");
    snprintf(g_case.nr_snr, sizeof g_case.nr_snr, "10.0");
    g_case.nr_rsrp = -92;
    g_case.nr_pci = 428;
    g_case.nr_channel = 627264;
    g_case.mcc = 454;
    g_case.mnc = 12;
}

static uint16_t g_test_fb[320 * 480];
static drm_disp_t D = { .fd = -1, .fb = g_test_fb, .width = 320, .height = 480, .pitch = 640, .pitch_px = 320 };

static int px_is(int x, int y, unsigned v)
{
    uint16_t p = g_test_fb[y * 320 + x];
    return abs((int)(p >> 11) - (int)(v >> 19 & 31)) <= 1 && abs((int)(p >> 5 & 63) - (int)(v >> 10 & 63)) <= 2 && abs((int)(p & 31) - (int)(v >> 3 & 31)) <= 1;
}

/* the page drawn at every scroll that shows a line whole: bars[i] bars in the colour of grade[i] (3 good, 2 fair, 1 poor) at the right
 * end, the texts left of them and inside the card; the page scrolls to its last line */
static void drawn(const char *what, int n, const char *bars, const char *grade)
{
    static const unsigned col[4] = { C_TXT, C_BAD, C_WARN, C_OK };
    char path[300], name[120];
    int x, y, w, h, x2, y2, w2, h2, ok = 1, seen = 0, last = -1000;
    snprintf(path, sizeof path, "%s/01-signal.html", UI_DIR);
    g_scroll = 0; invalidate_render_html_cache(); render(&D, path);
    snprintf(name, sizeof name, "%s: %d lines", what, n);
    check(html_view_rect_nth(".car", -1, &x, &y, &w, &h) == n, name, "");
    for (int i = 0; i < n; i++) {
        g_scroll = 0; html_view_set_scroll(0);
        html_view_rect_nth(".car", i, &x, &y, &w, &h);
        ok = ok && y >= last && x >= 10 && x + w <= 310;            /* one under the other, in the card */
        last = y + h;
        g_scroll = y + h > 440 ? y + h - 440 : 0;                    /* above the page dots */
        ok = ok && g_scroll <= (g_page_h > 480 ? g_page_h - 480 : 0);
        invalidate_render_html_cache(); render(&D, path);
        html_view_rect_nth(".car", i, &x, &y, &w, &h);
        for (int k = 0; k < 4; k++) {
            int on = px_is(x + w - 22 + k * 6 + 1, y + 36, col[grade[i] - '0']);
            if ((k < bars[i] - '0') != on) ok = 0;
        }
        html_view_rect_nth(".car-n", i, &x2, &y2, &w2, &h2);         /* the figures: in the line, left of the bars */
        ok = ok && y2 >= y && y2 + h2 <= y + h && x2 + w2 <= x + w - 28;
        x = x2;
        html_view_rect_nth(".car > .car-s", i, &x2, &y2, &w2, &h2);  /* role and bandwidth: one line, short of the figures */
        ok = ok && h2 <= 18 && y2 + h2 <= y + h;
        {
            const struct carrier *c = &g_cars[i];
            char t[120];
            int both = strstr(g_case.net_type, "NSA") || !strcmp(g_case.net_type, "ENDC");
            snprintf(t, sizeof t, "%s主载波%s%s", both ? "5G " : "", c->mhz ? " · 100 MHz" : "", !c->hsr ? "" : both ? " · 高铁" : " · 高铁专网");
            ok = ok && x2 + html_view_text_width_px(t, 12) + 4 <= x;
        }
        seen++;
    }
    g_scroll = 0;
    snprintf(name, sizeof name, "%s: drawn whole, its bars", what);
    check(ok && seen == n, name, "");
}

int main(void)
{
    const char *h;

    paths_init();
    device_init();
    g_panel_rot = 0;
    html_view_init(g_test_fb, 320, 480, 320, 0, resolve_ui_font());
    html_view_set_uidir(UI_DIR);
    g_wp_file[0] = g_wp_conf_file[0] = g_wp_live_file[0] = 0;
    g_sig_read = g_sig_parse = 0;

    /* SA 2CC, both active: what data_ubus makes of nr.carriers [n78 primary, n41 40MHz] */
    sa_base();
    snprintf(g_case.nrca, sizeof g_case.nrca, "1,321,-,41,504990,40,-,-96,-,12.5,-");
    h = carriers();
    check(count(h, "class='car'") == 2, "SA 2CC: two carrier lines", h);
    check(strstr(h, "'car-b'>n78</div><div class='car-s'>主载波 · 100 MHz<") != NULL, "SA 2CC: n78 primary, 100 MHz", h);
    check(strstr(h, "'car-b'>n41</div><div class='car-s'>辅载波 · 40 MHz<") != NULL, "SA 2CC: n41 secondary, 40 MHz", h);
    check(strstr(h, "正在使用 <b>140 MHz</b>") != NULL, "SA 2CC: 140 MHz in use", h);
    check(strstr(h, "-96 dBm<div class='car-s'>SINR 12.5<") != NULL, "SA 2CC: its figures", h);
    check(!strstr(h, "待命"), "SA 2CC: none standing by", h);
    drawn("SA 2CC", 2, "32", "22");

    /* n40 in use, n79 switched off by the network (state deactivated, no measurement: -140) */
    sa_base();
    snprintf(g_case.band, sizeof g_case.band, "n40"); snprintf(g_case.nr_band, sizeof g_case.nr_band, "n40");
    snprintf(g_case.nr_bw, sizeof g_case.nr_bw, "30"); snprintf(g_case.nr_snr, sizeof g_case.nr_snr, "2.5");
    g_case.nr_rsrp = -89; g_case.nr_pci = 640; g_case.nr_channel = 468010;
    snprintf(g_case.nrca, sizeof g_case.nrca, "1,474,-,79,723360,80,-,-140,-,-,-");
    h = carriers();
    check(count(h, "class='car'") == 1 && count(h, "class='car idle'") == 1, "SA deactivated SCell: still two lines, that one grey", h);
    check(strstr(h, "'car-b'>n79</div><div class='car-s'>辅载波 · 80 MHz<") != NULL, "SA deactivated SCell: n79 80 MHz listed", h);
    check(count(h, ">待命<") == 1 && !strstr(h, "-140") && count(h, "SINR") == 1, "SA deactivated SCell: 待命, no figures", h);
    check(strstr(h, "正在使用 <b>30 MHz</b>") != NULL, "SA deactivated SCell: 30 MHz, not 110", h);
    drawn("SA deactivated SCell", 2, "30", "20");

    /* deactivated, yet measured: its state counts */
    snprintf(g_case.nrca, sizeof g_case.nrca, "1,474,-,79,723360,80,off,-97,-11,8,-");
    h = carriers();
    check(strstr(h, "正在使用 <b>30 MHz</b>") && count(h, ">待命<") == 1 && !strstr(h, "-97"), "SA deactivated SCell with a measurement: standing by", h);

    /* SA, the secondary carrier only from QMI's band list (no bandwidth, PCI, signal) */
    sa_base();
    snprintf(g_case.nrca, sizeof g_case.nrca, "1,-,-,41,504990,-,-,-,-,-,-");
    h = carriers();
    check(count(h, "class='car'") == 2 && strstr(h, "'car-b'>n41</div><div class='car-s'>辅载波</div>"), "SA QMI-only SCell: listed, no bandwidth", h);
    check(count(h, "'car-n one'>—<") == 1 && !strstr(h, "待命"), "SA QMI-only SCell: no figures, not standing by", h);
    check(strstr(h, "<b>100 MHz</b>") != NULL, "SA QMI-only SCell: 100 MHz known", h);
    drawn("SA QMI-only SCell", 2, "30", "20");

    /* SA 1CC without nr.bw */
    sa_base();
    g_case.nr_bw[0] = 0;
    h = carriers();
    check(count(h, "class='car'") == 1 && strstr(h, "'car-b'>n78</div><div class='car-s'>主载波</div>"), "SA 1CC without a bandwidth: the serving carrier", h);
    check(!strstr(h, "MHz") && !strstr(h, "正在使用"), "SA 1CC without a bandwidth: no 0 MHz", h);
    drawn("SA 1CC without a bandwidth", 1, "3", "2");

    /* SA 1CC with nr.bw */
    sa_base();
    h = carriers();
    check(count(h, "class='car'") == 1 && strstr(h, "<b>100 MHz</b>") && !strstr(h, "5G 主"), "SA 1CC: 1 carrier, 100 MHz", h);
    drawn("SA 1CC", 1, "3", "2");

    /* six, two standing by; the limits of bars and grades as carriers.js */
    sa_base(); g_case.nr_rsrp = -80; snprintf(g_case.nr_snr, sizeof g_case.nr_snr, "13");
    snprintf(g_case.nrca, sizeof g_case.nrca, "1,1007,-,79,723360,80,-,-140,-,-,-;2,1007,-,41,504990,100,-,-111,-11,-12.5,-;3,1007,-,1,427250,5,-,-140,-,-,-;4,1007,-,258,2054166,100,-,-110,-13,20,-;5,1007,-,28,152650,20,-,-85,-,24.5,-");
    h = carriers();
    check(count(h, "class='car") - count(h, "class='car-") == 6 && count(h, ">待命<") == 2 && strstr(h, "<b>320 MHz</b>"), "SA 6CC: 320 MHz in 4, 2 standing by", h);
    drawn("SA 6CC", 6, "401023", "301013");

    /* the high-speed-rail note */
    sa_base(); g_case.mcc = 460; g_case.nr_channel = 627744; g_case.hsr = 1;
    h = carriers();
    check(count(h, "主载波 · 100 MHz · 高铁专网<") == 1, "high-speed rail: said on its line", h);
    drawn("high-speed rail", 1, "3", "2");

    /* the same with 4G beside it and the widest figures */
    snprintf(g_case.net_type, sizeof g_case.net_type, "5G NSA"); g_case.nr_rsrp = -108; snprintf(g_case.nr_snr, sizeof g_case.nr_snr, "-12.5");
    g_case.lte_rsrp = -93; snprintf(g_case.lteca, sizeof g_case.lteca, "0,211,0,B3,1300,20,0,-93,-9,15.5,-60");
    snprintf(g_case.lte_snr, sizeof g_case.lte_snr, "15.5");
    h = carriers();
    check(count(h, "5G 主载波 · 100 MHz · 高铁<") == 1, "high-speed rail, 4G + 5G: said on its line", h);
    drawn("high-speed rail, 4G + 5G", 2, "23", "12");

    /* 4G and 5G together: one card, one sum, the network with the role */
    for (int k = 0; k < 2; k++) {
        sa_base(); snprintf(g_case.net_type, sizeof g_case.net_type, k ? "ENDC" : "5G NSA");
        g_case.lte_rsrp = -93; snprintf(g_case.lte_snr, sizeof g_case.lte_snr, "15.5");
        snprintf(g_case.lteca, sizeof g_case.lteca, "0,211,0,B3,1300,20,0,-93,-9,15.5,-60;1,212,0,B8,3590,10,0,-140,-,-,-");
        h = carriers();
        check(strstr(h, "<b>120 MHz</b>") && count(h, ">待命<") == 1, "4G + 5G: 120 MHz in 2, 1 standing by", h);
        check(strstr(h, ">5G 主载波 · 100 MHz<") && strstr(h, ">4G 主载波 · 20 MHz<") && strstr(h, ">4G 辅载波 · 10 MHz<"), "4G + 5G: which network", h);
        drawn("4G + 5G", 3, "330", "220");
    }

    /* the extra figures where the modem tells them: one quiet line; none: no line */
    {
        struct signal_carrier_metric m;
        static char b[3000];
        signal_carrier_metric_reset(&m); m.valid = 1;
        snprintf(m.mimo, sizeof m.mimo, "4x4"); snprintf(m.dl_rb, sizeof m.dl_rb, "273"); snprintf(m.bler, sizeof m.bler, "2.1%%"); snprintf(m.ml1_rsrp, sizeof m.ml1_rsrp, "-84.5");
        g_cars_n = 0; car_add("n78", "100", "-92", "10", 1, 0, 0, &m);
        car_row(b, sizeof b, &g_cars[0], 0);
        check(strstr(b, "<div class='car-x'>MIMO 4x4 · RB 273/- · BLER 2.1% · ML1 RSRP -84.5</div>") != NULL, "the extra figures: those there are", b);
        g_cars[0].metric = NULL; car_row(b, sizeof b, &g_cars[0], 0); check(!strstr(b, "car-x"), "none: no line", b);
        check(car_row(b, 60, &g_cars[0], 0) == 0 && !b[0], "no room: no half a line", b);
    }

    /* LTE without lte.bw: the serving cell from data_ubus's fallback, bandwidth "-" */
    memset(&g_case, 0, sizeof g_case);
    snprintf(g_case.net_type, sizeof g_case.net_type, "4G LTE");
    snprintf(g_case.band, sizeof g_case.band, "B3");
    snprintf(g_case.lte_snr, sizeof g_case.lte_snr, "12.5");
    g_case.lte_rsrp = -88;
    snprintf(g_case.lteca, sizeof g_case.lteca, "0,211,0,B3,1300,-,0,-88,-9,12.5,-60");
    h = carriers();
    check(count(h, "class='car'") == 1 && strstr(h, "'car-b'>B3</div><div class='car-s'>主载波</div>"), "LTE without a bandwidth: the serving carrier", h);
    check(!strstr(h, "MHz"), "LTE without a bandwidth: no 0 MHz", h);
    drawn("LTE", 1, "3", "2");

    memset(&g_case, 0, sizeof g_case);
    h = carriers();
    check(strstr(h, "无载波") && !strstr(h, "class='car'"), "no service: no lines", h);

    printf("carrier_rows_test [%s]: %d checks, %d failed\n", BUILD, g_checks, g_fail);
    return g_fail ? 1 : 0;
}
