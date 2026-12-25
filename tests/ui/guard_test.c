/*
 * guard_test.c - "再点一次": what cuts devices or the link off waits for a second tap on the U60, and only that.
 *
 * The real htmlmain.c against an in-memory framebuffer and tests/mock_ubus.sh; the commands are read from its log.
 *   the wait itself     4 s, a bouncing finger, a third tap, the clock's wrap, one at a time, everything that ends it
 *   Wi-Fi off           asked with devices on it (hotspot or guest network) and nothing left on the air; never to turn on
 *   SIM card, open      the first tap sends nothing, the second exactly one command
 *   TOPFLOW             (MOCK_TOPFLOW, DEVUI_MODEL_FILE) all of it at once, as before
 *
 * SPDX-License-Identifier: MIT
 */
#define main devui_main
#include "../../src/htmlmain.c"
#undef main

static int g_fail, g_checks;
static void check(int ok, const char *what) { g_checks++; if (!ok) { g_fail++; printf("FAIL %s\n", what); } }

#ifdef DEVUI_PLAIN_OPENWRT
static uint16_t g_test_fb[320 * 480];
static drm_disp_t D = { .fd = -1, .fb = g_test_fb, .width = 320, .height = 480, .pitch = 640, .pitch_px = 320 };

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
static int log_has(const char *s)
{
    char l[2048]; int n = 0;
    FILE *f = fopen(getenv("MOCK_LOG"), "r");
    while (f && fgets(l, sizeof l, f)) n += strstr(l, s) != NULL;
    if (f) fclose(f);
    return n;
}
/* the commands sent so far that change something (what is under way arrives first) */
static int sent(void)
{
    usleep(700000);
    return log_has("u60pro.wifi set") + log_has("u60pro.wifi radio") + log_has("u60pro.cell control");
}
/* the hotspot and the guest network with that many devices, that encryption; waits until the screen knows */
static int g_guest_ap;      /* 0: guest0 (5 or 6 GHz), 1: guest1 (2.4 GHz) */
static int world(int stations, int guests, const char *enc, const char *key)
{
    char j[700]; devui_data_t d;
    snprintf(j, sizeof j, "{\"enabled\":true,\"up\":true,\"ssid\":\"Home\",\"key\":\"%s\",\"encryption\":\"%s\",\"radios\":["
             "{\"name\":\"radio0\",\"disabled\":false,\"up\":true,\"band\":\"5g\",\"stations\":%d}]}", key, enc, stations);
    flag("wifijson", j);
    snprintf(j, sizeof j, "{\"support\":{\"ok\":true},\"enabled\":true,\"running\":true,\"ssid\":\"Visitors\",\"key\":\"visitor123\",\"clients\":%d}", guests);
    flag("guest", guests ? j : NULL);
    char p[400]; static int idx = 50;
    mkdir(getenv("DEVUI_NET_DIR"), 0755);
    snprintf(p, sizeof p, "%s/guest%d", getenv("DEVUI_NET_DIR"), g_guest_ap); mkdir(p, 0755); strcat(p, "/ifindex");
    if (guests) { char n[12]; snprintf(n, sizeof n, "%d", idx++); put(p, n); } else put(p, NULL);
    for (int i = 0; i < 200; i++) {
        data_backend_commit_latest();
        if (data_refresh_live(&d) && d.clients_wifi == stations && d.guest_clients == guests &&
            !strcmp(d.wifi_enc, enc) && !strcmp(d.wifi_key, key)) return 1;
        usleep(50000);
    }
    printf("     has %d + %d, %s\n", d.clients_wifi, d.guest_clients, d.wifi_enc);
    return 0;
}
static const char *page(const char *sub)
{
    subpage_open(sub); invalidate_render_html_cache(); render(&D, active_page_path());
    return page_html(active_page_path());
}
static const char *again(void) { invalidate_render_html_cache(); render(&D, active_page_path()); return page_html(active_page_path()); }
static void bands(int w24, int w5, int w6) { g_w24 = w24; g_w5 = w5; g_w6 = w6; g_arm.act[0] = g_arm.done[0] = 0; }

static void test_wait(void)
{
    uint32_t t = 0xffffff00u;          /* the clock wraps within the wait */
    check(!arm_ask("a", t) && arm_is("a", t) && arm_is("a", t + 3999), "the first tap waits, 4 s");
    check(!arm_is("a", t + 4000) && arm_held("a"), "then its time is over");
    check(!arm_ask("a", t + ARM_DUP_MS - 1) && arm_is("a", t + 3999), "a bounce is no second tap, and wins no time");
    check(arm_ask("a", t + ARM_DUP_MS) && !g_arm.act[0], "the second tap runs it, across the clock's wrap");
    check(arm_bounce("a", t + 2 * ARM_DUP_MS - 1) && !arm_bounce("a", t + 2 * ARM_DUP_MS) && !arm_bounce("b", t + ARM_DUP_MS), "a third one at once is dropped, only of that button");
    check(!arm_ask("a", t) && !arm_ask("a", t + 4000) && arm_is("a", t + 7000), "too late: it asks anew");
    check(!arm_ask("b", t + 4500) && !arm_is("a", t + 4500) && arm_is("b", t + 4500), "one at a time");
    check(!arm_tick(t + 8499) && arm_tick(t + 8500) && !g_arm.act[0] && !arm_tick(t + 8501), "the end of the wait: drawn again once");

    /* a page slow to draw: the times count from when it is on the screen */
    arm_clear(); arm_ask("a", 1000); arm_shown(1600);
    check(!arm_ask("a", 1610) && arm_held("a") && arm_is("a", 5599) && !arm_is("a", 5600), "a bounce while the page was drawn is no second tap");
    arm_shown(1700); check(arm_is("a", 5599) && !arm_is("a", 5600), "drawn again: no longer wait");
    check(arm_ask("a", 2000), "the second tap"); arm_shown(2700); check(arm_bounce("a", 2710) && !arm_bounce("a", 3050), "a bounce while the answer was drawn is dropped");
    arm_clear(); g_arm.done[0] = 0;

    #define ENDS(call, what) do { arm_ask("x", 1000); call; check(!g_arm.act[0], what); } while (0)
    ENDS(subpage_open("wifi.html"), "another page ends it");
    ENDS(subpage_close(), "closing the page ends it");
    ENDS(enter_lock(0), "locking ends it"); g_lock_state = 0;
    ENDS(function_page_open("none.html"), "a function page ends it");
    ENDS(update_card_open(&D), "the updater's card ends it");
    strcpy(g_wf_ssid, "x"); g_wf_field = 0;
    ENDS(wf_key("xy", 1000), "typing ends it");
    subpage_open("wifi.html"); arm_ask("wifi", 1000);
    back_pull_begin(&D);
    check(arm_held("wifi") && !strcmp(g_subpage, "wifi.html"), "a pull that may come back keeps it"); g_back.active = 0;
    subpage_close(); g_cur = 0; g_scroll = 0; arm_clear();
}

static void test_wifi(int tf)
{
    uint32_t t = 100000;
    int n;
    check(world(0, 0, "sae-mixed", "example-pass"), "nobody on the Wi-Fi");
    check(wifi_devices() == 0, "a device on USB is not counted");
    bands(1, 1, -1); n = sent();
    wifi_master_tap(t);
    check(g_w5 == 0 && g_w24 == 0 && !g_arm.act[0] && sent() == n + 1, "nobody on it: off at once");
    wifi_master_tap(t + 5000);
    check(g_w5 == 1 && sent() == n + 2, "on: never asked");

    check(world(2, 0, "sae-mixed", "example-pass"), "two devices");
    bands(1, 1, -1); n = sent();
    if (tf) {
        wifi_master_tap(t); check(g_w5 == 0 && !g_arm.act[0] && sent() == n + 1, "TOPFLOW: off at once");
        bands(0, 1, -1); wifi_band_tap("wifi5", t); check(g_w5 == 0 && sent() == n + 2, "TOPFLOW: a band too");
        check(!strstr(page("wifi.html"), "再点一次"), "TOPFLOW: nothing yellow");
        return;
    }
    wifi_master_tap(t); wifi_master_tap(t + 100);
    check(g_w5 == 1 && arm_held("wifi") && sent() == n, "devices on it: the first tap sends nothing, nor a bounce");
    { const char *h; g_sheet = 0; subpage_open("wifi.html"); arm_ask("wifi", millis()); h = again();
      check(strstr(h, "再点一次，2 台会断网") && strstr(h, "sw on ask"), "said with how many"); }
    { int x, y, w, h; subpage_open("control.html"); arm_ask("wifi", millis()); const char *p = again();
      check(strstr(p, "ccb on ask") && strstr(p, ">再点一次</span>") && html_view_rect(".ccb", &x, &y, &w, &h), "on the control center as well"); }
    bands(1, 1, -1); wifi_master_tap(t); wifi_master_tap(t + 1000);
    check(g_w5 == 0 && g_w24 == 0 && sent() == n + 1, "the second tap: one command");
    wifi_master_tap(t + 1200);
    check(g_w5 == 0 && sent() == n + 1, "a third at once does not turn it on again");
    wifi_master_tap(t + 3000);
    check(g_w5 == 1 && sent() == n + 2, "later it does");

    bands(1, 1, -1); n = sent(); wifi_master_tap(t); bands(0, 0, -1); snprintf(g_arm.act, sizeof g_arm.act, "wifi"); g_arm.at = t;
    wifi_master_tap(t + 1000);
    check(g_w5 == 0 && !g_arm.act[0] && sent() == n, "went off by itself while it waited: the tap does not turn it on");
    snprintf(g_arm.act, sizeof g_arm.act, "wifi"); g_arm.at = t; wifi_master_tap(t + 4100);
    check(g_w5 == 0 && sent() == n, "not even just after the wait");

    bands(1, 1, -1); n = sent(); wifi_band_tap("wifi5", t);
    check(g_w5 == 0 && !g_arm.act[0] && sent() == n + 1, "another band is on: off at once");
    bands(0, 1, -1); n = sent(); wifi_band_tap("wifi5", t);
    check(g_w5 == 1 && arm_held("wifi5") && sent() == n, "the last band asks");
    wifi_band_tap("wifi5", t + 900);
    check(g_w5 == 0 && sent() == n + 1, "and goes with the second tap");
    bands(0, 0, 1); wifi_band_tap("wifi6", t); check(g_w6 == 1 && arm_held("wifi6"), "so does 6 GHz");
    { arm_ask("wifi6", millis()); subpage_open("wifi.html"); arm_ask("wifi6", millis()); const char *h = again(); check(strstr(h, "act:wifi6\" class=\"sw on ask") != NULL || strstr(h, "act:wifi6' class='sw on ask") != NULL, "its row yellow"); }
    bands(0, 0, 0); n = sent(); wifi_band_tap("wifi6", t); check(g_w6 == 1 && sent() == n + 1, "on: never asked");

    check(world(0, 3, "sae-mixed", "example-pass") && wifi_devices() == 3, "only on the guest network");
    bands(0, 1, -1); wifi_master_tap(t); check(g_w5 == 1 && arm_held("wifi"), "they count");
    check(world(0, 0, "sae-mixed", "example-pass"), "nobody again"); g_guest_ap = 1;
    check(world(0, 3, "sae-mixed", "example-pass") && wifi_devices() == 3, "a guest network on 2.4 GHz alone");
    bands(1, 0, -1); n = sent(); wifi_master_tap(t); check(g_w24 == 1 && arm_held("wifi") && sent() == n, "they count too");
    check(world(0, 0, "sae-mixed", "example-pass"), "and gone"); g_guest_ap = 0;
}

static void test_open(int tf)
{
    uint32_t t = 200000; int n;
    check(world(0, 0, "sae-mixed", "example-pass"), "a password");
    n = sent(); g_wf_saving_until = 0; arm_clear();
    wifi_enc_tap("none", t);
    if (tf) { check(sent() == n + 1 && log_has("{\"encryption\":\"none\"}") == 1, "TOPFLOW: open at once"); g_wf_saving_until = 0; }
    else {
        check(sent() == n && arm_held("wifienc:none"), "open: the first tap sends nothing");
        subpage_open("wifi.html"); arm_ask("wifienc:none", millis());
        { const char *h = again(); check(strstr(h, "act:wifienc:none' class='segc seg-ask'>再点一次") && strstr(h, "act:wifienc:sae-mixed' class='segc seg-on'"), "its cell yellow, the present one lit"); }
        g_arm.at = t; wifi_enc_tap("sae-mixed", t + 500);
        check(!g_arm.act[0] && sent() == n, "back on the present one: called off");
        wifi_enc_tap("none", t + 1000); wifi_enc_tap("none", t + 2000); wifi_enc_tap("none", t + 2100);
        check(sent() == n + 1 && log_has("{\"encryption\":\"none\"}") == 1, "the second: one command, none after it");
        g_wf_saving_until = 0;
        wifi_enc_tap("sae", t + 3000); check(sent() == n + 2 && log_has("{\"encryption\":\"sae\"}") == 1, "another password security: at once");
        g_wf_saving_until = 0;
    }
    wifi_enc_tap("owe", t + 4000); wifi_enc_tap("wep", t + 5000); n = sent();
    check(!log_has("owe") && !log_has("wep"), "OWE is never sent");

    /* the edit page: at 保存 */
    devui_data_t d; data_refresh(&d);
    wifi_edit_load(&d, NULL, 0); subpage_open("wifiedit.html");
    wifi_edit_tap("wfenc:none", t); strcpy(g_wf_ssid, "Cafe");
    wf_key("save", t + 6000);
    if (tf) { check(sent() == n + 1 && log_has("{\"ssid\":\"Cafe\",\"encryption\":\"none\"}") == 1, "TOPFLOW: saved at once"); g_wf_saving_until = 0; return; }
    check(sent() == n && arm_held("wfkb:save"), "saved as open: asked");
    g_arm.at = millis(); check(strstr(again(), "class='kk kgo ask'") || strstr(again(), "kk kgo ask"), "the key yellow");
    g_arm.at = t + 6000; wf_key("a", t + 6500); check(!g_arm.act[0], "a letter calls it off"); wf_key("bs", t + 6600); wf_key("del", t + 6700); strcpy(g_wf_ssid, "Cafe");
    wf_key("save", t + 7000); wf_key("save", t + 8000);
    check(sent() == n + 1 && log_has("{\"ssid\":\"Cafe\",\"encryption\":\"none\"}") == 1, "then one command");
    g_wf_saving_until = 0;
    check(world(0, 0, "none", "example-pass"), "open already"); data_refresh(&d); n = sent();
    wifi_edit_load(&d, NULL, 0); strcpy(g_wf_ssid, "Cafe2"); wf_key("save", t + 20000);
    check(sent() == n + 1 && log_has("Cafe2") == 1, "it was open before: not asked"); g_wf_saving_until = 0;
    subpage_close();
}

static void test_sim(int tf)
{
    uint32_t t = 300000; int n = sent();
    static const char slots[] = "{\"connected\":true,\"sim\":{\"slot\":1,\"state\":\"ready\"},"
        "\"sim_slots\":{\"dual_sim\":true,\"active_slot\":1,\"slots\":[{\"slot\":1,\"present\":true},{\"slot\":2,\"present\":false}]}}";
    char p[300]; devui_data_t d;
    snprintf(p, sizeof p, "%s.cell.json", getenv("MOCK_STATE")); put(p, slots); flag("cellfix", p);
    for (int i = 0; i < 200; i++) { data_backend_commit_latest(); if (data_refresh(&d) && d.sim1_present && !d.sim2_present) break; usleep(50000); }
    check(strstr(page("control.html"), tf ? "segc\">卡 2 · 无卡" : "segc seg-nil\">卡 2 · 无卡") != NULL, "a slot without a card: paler (not on the TOPFLOW), still a button");
    g_sim_dual = 1; g_sim_slot = 1; g_simslot_pending = 0; arm_clear();
    sim_slot_tap(1, t); check(sent() == n && !g_arm.act[0], "the card in use: nothing");
    sim_slot_tap(2, t);
    if (tf) { check(sent() == n + 1 && g_simslot_pending == 2, "TOPFLOW: at once"); g_simslot_pending = 0; return; }
    check(sent() == n && arm_held("simslot:2") && !g_simslot_pending, "the other card: the first tap sends nothing");
    sim_slot_tap(2, t + 200); check(sent() == n, "nor a bounce");
    subpage_open("control.html"); arm_ask("simslot:2", millis());
    { const char *h = again(); check(strstr(h, "切换会断网") && strstr(h, "segc seg-ask\">再点一次"), "said on the control center"); check(g_page_h <= 480 || !g_sheet, "one screen"); }
    g_arm.at = t; sim_slot_tap(1, t + 500); check(!g_arm.act[0] && sent() == n, "back on the card in use: called off");
    sim_slot_tap(2, t + 1000); sim_slot_tap(2, t + 2000); sim_slot_tap(2, t + 2100); sim_slot_tap(1, t + 3000);
    check(sent() == n + 1 && log_has("{\"slot\":2}") == 1 && g_simslot_pending == 2, "the second: one command, none while it switches; the slot without a card can be taken");
    g_simslot_pending = 0;
    subpage_close();
}
#endif

int main(void)
{
#ifdef DEVUI_PLAIN_OPENWRT
    int tf = getenv("MOCK_TOPFLOW") != NULL;
    paths_init(); device_init(); scan_pages();
    g_panel_rot = 0;
    html_view_init(g_test_fb, 320, 480, 320, 0, resolve_ui_font());
    html_view_set_uidir(UI_DIR);
    check(wifi_devices() == 0, "nothing known yet: not asked");
    flag("ownwifi", "1");
    data_backend_init(); data_backend_commit_latest();
    for (int i = 0; tf && i < 100 && !dev_is_tf(); i++) { data_backend_commit_latest(); if (device_update(data_model_tag())) scan_pages(); usleep(50000); }
    check(dev_is_tf() == tf, "the device");
    if (tf) check(arm_ask("a", 5) && !g_arm.act[0], "TOPFLOW: nothing waits");
    else test_wait();
    test_wifi(tf);
    test_open(tf);
    test_sim(tf);
    printf("guard_test%s: %d checks, %d failed\n", tf ? " (TOPFLOW)" : "", g_checks, g_fail);
#else
    check(arm_ask("a", 1000) == 0 && arm_ask("a", 2000) == 1, "the wait");
    printf("guard_test: %d checks, %d failed\n", g_checks, g_fail);
#endif
    fflush(stdout);
    _exit(g_fail ? 1 : 0);
}
