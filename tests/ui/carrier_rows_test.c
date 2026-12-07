/*
 * carrier_rows_test.c - the signal page's carrier list in 5G SA (and LTE) as the modem service
 * gives it.
 *
 * Builds the real htmlmain.c (its main() renamed, data_refresh() fed from here) and reads the
 * CARRIERS token of 01-signal.html for each case:
 *   SA 2CC, both active (n78 100 MHz + n41 40 MHz)
 *   SA 2CC with the secondary carrier deactivated (n79 80 MHz at the -140 floor)
 *   SA with a secondary carrier only QMI's band list gives (no bandwidth: "-")
 *   SA 1CC without a bandwidth for the serving cell
 *   LTE without a bandwidth for the serving cell
 * Every carrier gets a row; a missing bandwidth shows "-" and counts 0; the summary leaves
 * out "· 0 MHz".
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

int main(void)
{
    const char *h;

    paths_init();
    device_init();
    g_sig_read = g_sig_parse = 0;

    /* SA 2CC, both active: what data_ubus makes of nr.carriers [n78 primary, n41 40MHz] */
    sa_base();
    snprintf(g_case.nrca, sizeof g_case.nrca, "1,321,-,41,504990,40,-,-96,-,12.5,-");
    h = carriers();
    check(count(h, "class='ccd") == 2, "SA 2CC: two carrier rows", h);
    check(strstr(h, ">n78<") && strstr(h, ">n41<"), "SA 2CC: n78 and n41", h);
    check(strstr(h, " 100M<") && strstr(h, " 40M<"), "SA 2CC: 100M and 40M", h);
    check(strstr(h, "5G SA · 2 NR 载波 · 140 MHz</div>") != NULL, "SA 2CC: summary 2 NR carriers, 140 MHz", h);
    check(!strstr(h, "未激活"), "SA 2CC: none marked inactive", h);

    /* SA 2CC, the secondary carrier switched off (state deactivated: -140) */
    sa_base();
    snprintf(g_case.nrca, sizeof g_case.nrca, "1,500,-,79,723360,80,-,-140,-,-,-");
    h = carriers();
    check(count(h, "class='ccd") == 2, "SA deactivated SCell: still two rows", h);
    check(strstr(h, ">n79<") && strstr(h, " 80M<"), "SA deactivated SCell: n79 80M listed", h);
    check(count(h, "未激活") == 1 && count(h, "class='ccd off") == 1, "SA deactivated SCell: that one marked 未激活", h);
    check(strstr(h, "5G SA · 2 NR 载波 · 180 MHz</div>") != NULL, "SA deactivated SCell: summary counts it (180 MHz)", h);

    /* SA, the secondary carrier only from QMI's band list (no bandwidth, PCI, signal) */
    sa_base();
    snprintf(g_case.nrca, sizeof g_case.nrca, "1,-,-,41,504990,-,-,-,-,-,-");
    h = carriers();
    check(count(h, "class='ccd") == 2 && strstr(h, ">n41<"), "SA QMI-only SCell: listed", h);
    check(strstr(h, "<span class='cb'>n41</span><span class='cbw'> -</span>") != NULL, "SA QMI-only SCell: bandwidth -", h);
    check(strstr(h, "ARFCN 504990") != NULL, "SA QMI-only SCell: its ARFCN", h);
    check(strstr(h, "5G SA · 2 NR 载波 · 100 MHz</div>") != NULL, "SA QMI-only SCell: summary 2 carriers, 100 MHz", h);

    /* SA 1CC without nr.bw */
    sa_base();
    g_case.nr_bw[0] = 0;
    h = carriers();
    check(count(h, "class='ccd") == 1 && strstr(h, "<span class='cb'>n78</span><span class='cbw'> -</span>"),
          "SA 1CC without a bandwidth: the serving carrier, bandwidth -", h);
    check(strstr(h, "PCI 428") && strstr(h, "ARFCN 627264"), "SA 1CC without a bandwidth: PCI and ARFCN", h);
    check(strstr(h, "5G SA · 1 NR 载波</div>") != NULL && !strstr(h, " MHz"), "SA 1CC without a bandwidth: no · 0 MHz", h);

    /* SA 1CC with nr.bw: as before */
    sa_base();
    h = carriers();
    check(count(h, "class='ccd") == 1 && strstr(h, "5G SA · 1 NR 载波 · 100 MHz</div>"), "SA 1CC: 1 carrier, 100 MHz", h);

    /* LTE without lte.bw: the serving cell from data_ubus's fallback, bandwidth "-" */
    memset(&g_case, 0, sizeof g_case);
    snprintf(g_case.net_type, sizeof g_case.net_type, "4G LTE");
    snprintf(g_case.band, sizeof g_case.band, "B3");
    snprintf(g_case.lte_snr, sizeof g_case.lte_snr, "12.5");
    g_case.lte_rsrp = -88;
    snprintf(g_case.lteca, sizeof g_case.lteca, "0,211,0,B3,1300,-,0,-88,-9,12.5,-60");
    h = carriers();
    check(count(h, "class='ccd") == 1 && strstr(h, "<span class='cb'>B3</span><span class='cbw'> -</span>"),
          "LTE without a bandwidth: the serving carrier, bandwidth -", h);
    check(strstr(h, "4G LTE · 1 LTE 载波</div>") != NULL, "LTE without a bandwidth: no · 0 MHz", h);

    printf("carrier_rows_test [%s]: %d checks, %d failed\n", BUILD, g_checks, g_fail);
    return g_fail ? 1 : 0;
}
