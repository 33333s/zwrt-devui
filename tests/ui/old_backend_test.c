/*
 * old_backend_test.c - the screen program over services older than itself (tests/mock_ubus_old.sh).
 *
 * Each system in a process of its own: dev SEQ 29 (u60pro-hw r35, u60pro-cell r49, u60pro-base r13), an older one with
 * most of the newer fields and methods missing, and one with none of the own services.  Every page is drawn; what the
 * services cannot do has no entry or is refused with a word; nothing is asked that SEQ 29 does not have.
 *
 * SPDX-License-Identifier: MIT
 */
#include <sys/wait.h>
#define main devui_main
#include "../../src/htmlmain.c"
#undef main

static uint16_t g_test_fb[320 * 480];
static int g_fail, g_checks;
static const char *g_era = "";
static void check(int ok, const char *what)
{
    g_checks++;
    if (!ok) { g_fail++; printf("FAIL %s: %s\n", g_era, what); }
}

#ifdef DEVUI_PLAIN_OPENWRT
static drm_disp_t D = { .fd = -1, .fb = g_test_fb, .width = 320, .height = 480, .pitch = 640, .pitch_px = 320 };

static int log_has(const char *what)
{
    char l[1024]; int n = 0;
    FILE *f = fopen(getenv("MOCK_LOG"), "r");
    if (!f) return 0;
    while (fgets(l, sizeof l, f)) if (strstr(l, what)) { n++; if (!strncmp(what, "MISSING", 7)) printf("     %s", l); }
    fclose(f);
    return n;
}
static int answer(char *act, int *ok, char *err)
{
    for (int i = 0; i < 500; i++) {
        if (datad_job_result(act, 32, ok, err, 128)) return 1;
        usleep(20000);
    }
    return 0;
}
static const char *sub(const char *page)
{
    if (!subpage_open(page)) return "";
    render(&D, active_page_path());
    return page_html(active_page_path());
}
static uint32_t ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }

static int era(const char *name)
{
    static const char *const subs[] = { "wifi.html", "wifiedit.html", "wifiqr.html", "control.html", "lock.html", "sms.html", "smsnew.html",
        "simpin.html", "factory.html", "glass.html", "speedtest.html" };
    int seq29 = !strcmp(name, "seq29"), bare = !strcmp(name, "bare"), none = !strcmp(name, "none"), sys = 0, ok = 0;
    char p[300], act[32] = "", err[128] = "";
    devui_data_t d;
    uint32_t t0;

    g_era = name;
    snprintf(p, sizeof p, "%s.era", getenv("MOCK_STATE"));
    FILE *f = fopen(p, "w"); fputs(name, f); fclose(f);
    unlink(getenv("MOCK_LOG"));
    paths_init(); g_dev = DEV_U60; g_dev_forced = 1; scan_pages();
    g_panel_rot = 0;
    html_view_init(g_test_fb, 320, 480, 320, 0, resolve_ui_font());
    html_view_set_uidir(UI_DIR);
    data_backend_init(); data_backend_commit_latest();
    memset(&d, 0, sizeof d);
    for (int i = 0; i < 150; i++) { data_backend_commit_latest(); if (data_refresh(&d) && (none || (d.net_select[0] && d.wifi_ssid[0]))) break; usleep(20000); }

    /* every page is drawn, with nothing left unfilled, and never waits for a service */
    t0 = ms();
    for (int i = 0; i < g_npages; i++) {
        render(&D, g_pages[i]);
        check(!strstr(page_html(g_pages[i]), "{{"), g_pages[i]);
        if (strstr(g_pages[i], "system")) sys = i;
    }
    for (size_t i = 0; i < sizeof subs / sizeof subs[0]; i++) { const char *h = sub(subs[i]); check(h[0] && !strstr(h, "{{"), subs[i]); }
    check(ms() - t0 < 3000, "pages do not wait for the services");
    check(!d.wifi_waking && !d.ota_rolled_back, "no idle sleep, no result of an update: no word about them");
    check(!strstr(page_html(g_pages[0]), "正在恢复") && !strstr(page_html(g_pages[sys]), "更新没有成功"), "nor on the pages");

    /* the switches a service does not have are not there */
    const char *h = sub("wifi.html");
    check(!!strstr(h, "act:nfc") == seq29, "the NFC row where the service has it");
    check(!strstr(h, "act:wifienc:owe"), "no OWE");
    if (!none) check(d.guest_clients == 0, "no guest service: nobody counted");
    h = sub("control.html");
    check(!!strstr(h, "反向充电") == seq29, "control center: reverse charging where the service has it");
    h = page_html(g_pages[sys]);
    check(!!strstr(h, "act:usbmode:") == seq29, "the USB mode where there is its service");

    /* network modes */
    h = sub("lock.html");
    if (seq29) {
        check(g_nm_n == 6 && g_nm_cur == 2, "six modes, SA lit");
        netmode_pick("nsa", 1000); usleep(500000);
        check(log_has("network.set_mode") == 1 && log_has("\"rats\":\"4g,nsa\"") == 1, "asked for as r49 takes it");
    } else if (bare) {
        check(g_nm_n == 3 && g_nm_cur == 1, "no list from the service: its three old modes");
        netmode_pick("lte", 1000); usleep(500000);
        check(log_has("{\"mode\":\"lte\"}") == 1 && !log_has("\"rats\""), "asked for by the old name");
    } else {
        int x, y, w, hh, n = 0, which = 0;
        check(strstr(h, "基带未就绪") && !strstr(h, "act:net:"), "no modem service: no mode to tap");
        check(!seg_arm_at(160, 130, &which, &n, &x, &y, &w, &hh), "nor to drag");
    }

    /* the QR code: this hotspot's name, not the repeater's, not marked hidden */
    h = sub("wifiqr.html");
    if (none) check(!g_qr_text[0] && strstr(h, "没有可分享的 Wi-Fi"), "no Wi-Fi service: no code");
    else check(strstr(g_qr_text, "S:Demo-WiFi;") && !strstr(g_qr_text, "H:true"), "the hotspot's code");

    /* a guest interface without its service: no entry, and not asked again and again */
    if (!none) check(!strstr(h, "访客") && d.wifi_share_n == 1, "no guest network");
    check(log_has("u60pro.clients") == !none, "asked for once");

    /* Wi-Fi changes: what r13 takes, else a refusal */
    datad_control_async("wifi.config.set", "{\"ssid\":\"New\",\"key\":\"example-pass2\",\"encryption\":\"sae-mixed\"}", NULL);
    check(answer(act, &ok, err) && !strcmp(act, "wifi.config.set") && ok == !none, "name and password: saved, or refused where there is no service");
    if (!seq29) {
        datad_control_async("nfc.set", "{\"enabled\":true}", NULL);
        check(answer(act, &ok, err) && !strcmp(act, "nfc.set") && !ok, "NFC refused");
        check(!log_has("\"nfc\""), "and not sent");
    }

    /* factory reset: SEQ 29 refuses with its code; a service without the method: refused, nothing else tried, the page free again */
    sub("factory.html");
    hc_reset(&g_fr); g_fr.st = HC_CONFIRM; hc_confirm(&g_fr, 1000);
    datad_control_async("device.factory_reset", NULL, NULL);
    check(answer(act, &ok, err) && !strcmp(act, "device.factory_reset") && !ok, "reset refused");
    check(!strcmp(factory_refusal(err), seq29 ? "新固件尚未确认，稍后再试" : "恢复出厂未执行"), "told why, or that nothing was done");
    hc_answer(&g_fr, ok, 2000);
    check(g_fr.st == HC_IDLE, "back to the start of the hold");
    check(!log_has("system reboot") && !log_has("power_reset") && !log_has("firstboot"), "no restart, no vendor reset");
    if (seq29) check(!log_has("MISSING"), "nothing asked that SEQ 29 does not have");
    printf("old_backend_test %s: %d checks, %d failed\n", name, g_checks, g_fail);
    fflush(stdout);
    return g_fail;
}
#endif

int main(void)
{
    int bad = 0;
#ifdef DEVUI_PLAIN_OPENWRT
    static const char *const eras[] = { "seq29", "bare", "none" };
    for (int i = 0; i < 3; i++) {
        int st = 0;
        if (!i && getenv("MOCK_TOPFLOW")) { printf("old_backend_test seq29: the U60's services, not run for TOPFLOW\n"); fflush(stdout); continue; }
        pid_t c = fork();
        if (!c) _exit(era(eras[i]) ? 1 : 0);
        waitpid(c, &st, 0);
        if (!WIFEXITED(st) || WEXITSTATUS(st)) { bad = 1; if (!WIFEXITED(st)) printf("FAIL %s: died, signal %d\n", eras[i], WTERMSIG(st)); }
    }
#else
    printf("old_backend_test: the ubus backend only\n");
    (void)check; (void)g_test_fb;
#endif
    fflush(stdout);
    _exit(bad);
}
