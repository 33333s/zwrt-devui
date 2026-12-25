/*
 * settings_test.c - the settings changed on the screen: factory reset, network mode, Wi-Fi password, NFC.
 *
 * The real htmlmain.c against an in-memory framebuffer.  The factory reset is only ever answered by tests/mock_ubus.sh:
 * nothing here restarts or erases anything.  On the datad backend (vendor firmware) it checks that none of it is offered.
 *
 * usage: settings_test   (run by tests/ui/ui_tests.sh, which sets MOCK_LOG and MOCK_STATE)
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
static touch_input_t T;
static drm_disp_t D;
static int nr;                  /* need_render of the calls */
static uint32_t clk = 100000;   /* the loop's clock */
static int f_down, f_x, f_y, f_prev;

/* the finger as touch_input_read latches it */
static void finger(int down, int x, int y)
{
    if (down && !f_down) { T.press_x = x; T.press_y = y; T.in_tap = 1; }
    if (!down && f_down && T.in_tap) {
        int dx = x - T.press_x, dy = y - T.press_y;
        T.strokeq_x0[T.strokeq_tail] = T.press_x; T.strokeq_y0[T.strokeq_tail] = T.press_y;
        T.strokeq_x1[T.strokeq_tail] = x; T.strokeq_y1[T.strokeq_tail] = y;
        T.strokeq_tail = (T.strokeq_tail + 1) % TOUCH_INPUT_QUEUE_LEN;
        if (dx * dx + dy * dy <= 14 * 14) {
            T.tapq_x[T.tapq_tail] = T.press_x; T.tapq_y[T.tapq_tail] = T.press_y;
            T.tapq_tail = (T.tapq_tail + 1) % TOUCH_INPUT_QUEUE_LEN;
        }
        T.in_tap = 0;
    }
    f_down = down; f_x = x; f_y = y;
}

static int last_set(char *l, size_t cap)          /* the last "u60pro.wifi set" of the log, how many there are */
{
    char b[2048]; int n = 0;
    FILE *f = fopen(getenv("MOCK_LOG"), "r");
    l[0] = 0;
    while (f && fgets(b, sizeof b, f)) if (strstr(b, "u60pro.wifi set")) { n++; snprintf(l, cap, "%s", b); }
    if (f) fclose(f);
    return n;
}

/* one turn of the main loop on the factory page; live as the loop works it out */
static void turn(uint32_t dt, int live)
{
    clk += dt;
    nr = 0;
    if (live) factory_touch(&T, f_x, f_y, f_down, f_prev, clk, &nr);
    f_prev = f_down;
    factory_tick(live && !g_lock_state && !strcmp(g_subpage, "factory.html"), clk, &nr);
    if (nr && !strcmp(g_subpage, "factory.html") && !g_lock_state) render(&D, active_page_path());
}

static int bx, by, bw, bh;
static void open_page(void)
{
    finger(0, f_x, f_y); f_prev = 0;
    touch_input_clear_taps(&T);
    hc_reset(&g_fr);
    g_lock_state = 0; g_toast[0] = 0;
    subpage_open("factory.html");
    render(&D, active_page_path());
}
static void hold_ms(int ms) { for (int t = 0; t < ms; t += 20) turn(20, 1); }
static void press_hold(void)
{
    check(html_view_rect("#frhold", &bx, &by, &bw, &bh), "the hold button is on the page");
    finger(1, bx + bw / 2, by + bh / 2);
    turn(8, 1);
    check(g_fr.st == HC_HOLD, "a finger on it starts the hold");
}
static int btn(const char *sel, int *x, int *y)
{
    int a, b, w, h;
    if (!html_view_rect(sel, &a, &b, &w, &h)) return 0;
    *x = a + w / 2; *y = b + h / 2;
    return 1;
}
static void tap(int x, int y) { finger(1, x, y); turn(8, 1); finger(0, x, y); turn(8, 1); }
static void to_confirm(void)
{
    open_page(); press_hold();
    hold_ms(HC_HOLD_MS + 40);
    check(g_fr.st == HC_LIFT, "held to the end: lift first");
    finger(0, f_x, f_y); turn(8, 1);
    check(g_fr.st == HC_CONFIRM, "finger lifted: the question");
}

static int log_has(const char *what)
{
    char l[1024]; int n = 0;
    FILE *f = fopen(getenv("MOCK_LOG"), "r");
    if (!f) return 0;
    while (fgets(l, sizeof l, f)) if (strstr(l, what)) n++;
    fclose(f);
    return n;
}
static void flag(const char *name, const char *text)
{
    char p[300];
    snprintf(p, sizeof p, "%s.%s", getenv("MOCK_STATE"), name);
    if (!text) { unlink(p); return; }
    FILE *f = fopen(p, "w"); if (f) { fputs(text, f); fclose(f); }
}
/* the next answer of a job, as the main loop takes it */
static int answer(char *act, int *ok, char *err)
{
    for (int i = 0; i < 300; i++) {
        if (datad_job_result(act, 32, ok, err, 128)) return 1;
        usleep(20000);
    }
    return 0;
}

static void test_machine(void)
{
    hold_confirm_t h;
    uint32_t t = 0xfffff000u;    /* across the wrap of the clock */
    hc_reset(&h);
    hc_press(&h, t);
    for (int i = 0; i < 49; i++) { t += 100; hc_finger(&h, 1, 1, t); }
    check(h.st == HC_HOLD, "4.9 s is not enough");
    t += 100; hc_finger(&h, 1, 1, t);
    check(h.st == HC_LIFT, "5 s is, across the clock's wrap");
    check(!hc_confirm(&h, t), "no confirm while the finger is still down");
    hc_reset(&h); hc_press(&h, t); t += 60000; hc_finger(&h, 1, 1, t);
    check(h.st == HC_HOLD && h.held == HC_STEP_MAX_MS, "a loop that stood still for a minute is 0.1 s of holding");
    hc_reset(&h); h.st = HC_CONFIRM; h.at = t;
    check(hc_confirm(&h, t + HC_GUARD_MS) == 1 && hc_confirm(&h, t + HC_GUARD_MS + 1) == 0, "confirmed once only");
    check(!hc_cancel(&h) && h.st == HC_SENT, "what was sent is not taken back");
    check(hc_tick(&h, t + HC_GUARD_MS + HC_SENT_MS) == HC_SENT && h.st == HC_IDLE, "no answer: over");
}

static void test_factory(void)
{
    int x, y, ok; char act[32], err[128];
    test_machine();

    open_page(); press_hold(); hold_ms(2500);
    check(hc_percent(&g_fr) >= 48 && hc_percent(&g_fr) <= 52, "half way after half the time");
    finger(0, f_x, f_y); turn(8, 1);
    check(g_fr.st == HC_IDLE && !g_fr.held, "let go half way: cancelled");
    press_hold(); hold_ms(3000);
    check(g_fr.st == HC_HOLD, "the next hold starts from nothing");
    finger(1, bx - 6, f_y); turn(8, 1);
    check(g_fr.st == HC_IDLE, "slipped off the button: cancelled");
    finger(1, bx + 20, f_y); hold_ms(6000);
    check(g_fr.st == HC_IDLE, "sliding back on does not go on");

    open_page(); press_hold(); hold_ms(4000);
    finger(0, f_x, f_y); finger(1, f_x, f_y);         /* between two polls */
    turn(20, 1);
    check(g_fr.st == HC_IDLE, "a touch in between seen only in the queue: cancelled");

    open_page(); press_hold(); hold_ms(4000);
    enter_lock(0); turn(8, 0);
    check(g_fr.st == HC_IDLE, "locked (screen off, power key) during the hold: cancelled");
    hold_ms(0); for (int i = 0; i < 300; i++) turn(20, 0);
    check(g_fr.st == HC_IDLE, "nothing goes on under the lock");
    open_page(); press_hold(); hold_ms(4000); turn(8, 0);
    check(g_fr.st == HC_IDLE, "a page or dialog of another program on top: cancelled");

    to_confirm();
    check(btn(".frgo", &x, &y), "the confirm button is there");
    check(y < by - 40, "well above the place held");
    tap(x, y);
    check(g_fr.st == HC_CONFIRM, "a tap at once is not meant for it");
    enter_lock(0); turn(8, 0);
    check(g_fr.st == HC_IDLE, "locked at the question: cancelled");
    to_confirm(); hold_ms(HC_CONFIRM_MS + 40);
    check(g_fr.st == HC_IDLE, "no answer to the question: cancelled");
    to_confirm(); hold_ms(800); btn(".frb", &x, &y); tap(x, y);
    check(g_fr.st == HC_IDLE, "取消");
    to_confirm(); hold_ms(800); btn(".frgo", &x, &y);
    finger(1, x, y); turn(8, 1); finger(0, x, y - 60); turn(8, 1);
    check(g_fr.st == HC_CONFIRM, "a drag off the confirm button is no tap");
    btn(".subback", &x, &y); tap(x, y);
    check(!g_subpage[0] && g_fr.st == HC_IDLE, "返回 leaves and cancels");
    check(log_has("factory_reset") == 0, "nothing was sent so far");

    /* refused, no answer, accepted: all from the mock */
    flag("frcode", "update");
    to_confirm(); hold_ms(800); btn(".frgo", &x, &y); tap(x, y); tap(x, y); tap(x, y);
    check(g_fr.st == HC_SENT, "confirmed: sent");
    check(answer(act, &ok, err) && !strcmp(act, "device.factory_reset") && !ok && !strcmp(err, "update"), "the refusal with its code");
    hc_answer(&g_fr, ok, clk);
    check(g_fr.st == HC_IDLE && !strcmp(factory_refusal(err), "正在更新固件，稍后再试"), "back to the start, said in words");
    check(log_has("u60pro.hw factory_reset") == 1, "three quick taps sent it once");
    flag("frcode", "silent");
    to_confirm(); hold_ms(800); btn(".frgo", &x, &y); tap(x, y);
    check(answer(act, &ok, err) && !ok, "no answer is a failure");
    hc_answer(&g_fr, ok, clk);
    check(g_fr.st == HC_IDLE, "and ends it");
    flag("frcode", NULL);
    to_confirm(); hold_ms(800); btn(".frgo", &x, &y); tap(x, y);
    check(answer(act, &ok, err) && ok, "accepted");
    hc_answer(&g_fr, ok, clk); turn(8, 1);
    check(g_fr.st == HC_DONE && !html_view_rect("#frhold", &x, &y, &bw, &bh), "waits for the restart, nothing left to press");
    check(log_has("power_reset") == 0 && log_has("zwrt") == 0, "the vendor's reset event is never sent");
    hc_reset(&g_fr);

    devui_data_t d;
    memset(&d, 0, sizeof d);
    check(factory_blocked(&d) != NULL, "no state yet: not offered");
    d.valid = 1; d.bat_percent = 19;
    check(factory_blocked(&d) != NULL, "battery low: not offered");
    d.charger_connect = 1;
    check(factory_blocked(&d) == NULL, "on the charger it is");
    d.charger_connect = 0; d.bat_percent = 20;
    check(factory_blocked(&d) == NULL, "20 % is enough");
    const char *busy[] = { "downloading", "installing", "rebooting" };
    for (int i = 0; i < 3; i++) { snprintf(d.ota_state, sizeof d.ota_state, "%s", busy[i]); check(factory_blocked(&d) != NULL, busy[i]); }
    d.ota_state[0] = 0; strcpy(d.ota_pending, "u60-1");
    check(factory_blocked(&d) != NULL, "a firmware waiting for its restart");
}

static void mode_is(int all, const char *want)
{
    netmode_t m[NNETMODES_MAX]; char got[80] = "";
    int n = netmode_list(all, m);
    for (int i = 0; i < n; i++) { strcat(got, i ? " " : ""); strcat(got, m[i].id); }
    if (strcmp(got, want)) printf("     got %s\n", got);
    check(!strcmp(got, want), want);
}

static void test_modes(void)
{
    enum { G3 = DEVUI_RAT_3G, G4 = DEVUI_RAT_4G, SA = DEVUI_RAT_SA, NSA = DEVUI_RAT_NSA };
    char act[32], err[128]; int ok;
    devui_data_t d;
    mode_is(G3 | G4 | SA | NSA, "auto 5g sa nsa lte 3g");
    mode_is(G4 | SA | NSA, "auto sa nsa lte");
    mode_is(G4 | SA, "auto sa lte");
    mode_is(G4 | NSA, "auto lte");
    mode_is(G4, "auto");
    mode_is(0, "auto nr lte");

    check(data_refresh(&d) && d.net_rats == SA && d.net_rats_all == (G3 | G4 | SA | NSA), "net_rats read from the service");
    netmode_sync(&d);
    check(g_nm_n == 6 && g_nm_cur == 2, "SA lit");
    d.net_rats = G3 | SA; netmode_sync(&d);
    check(g_nm_cur == -1, "a mix made on the web page lights none");
    d.net_rats = SA; netmode_sync(&d);

    subpage_open("lock.html"); render(&D, active_page_path());
    int cw = 0, x, y, w, h, n = 4, which = 0;
    check(html_view_rect_nth("#netseg a", -1, &x, &y, &w, &h) == 6, "six cells drawn");
    for (int i = 0; i < 6; i++) { check(html_view_rect_nth("#netseg a", i, &x, &y, &w, &h) && h < 44, "a cell on one line"); if (i) check(abs(w - cw) <= 2, "cells alike"); cw = w; }
    check(seg_arm_at(x + w / 2, y + h / 2, &which, &n, &x, &y, &w, &h) && which == 1 && n == 6, "the drag knows six");

    netmode_pick("sa", 1000);
    check(!g_nm_pend[0], "the mode that is set: nothing to do");
    netmode_pick("nsa", 1000);
    check(!strcmp(g_nm_pend, "nsa"), "asked for NSA");
    netmode_pick("lte", 1100);
    check(!strcmp(g_nm_pend, "nsa"), "one at a time");
    render(&D, active_page_path());
    check(!seg_arm_at(x + w / 2, y + h / 2, &which, &n, &x, &y, &w, &h), "no drag meanwhile");
    usleep(400000);
    check(log_has("\"rats\":\"4g,nsa\"") == 1 && log_has("\"rats\":\"4g\"") == 0, "NSA with its 4G anchor, once");
    netmode_sync(&d);
    check(g_nm_pend[0] && !netmode_expired(2000), "waits for the modem");
    d.net_rats = G4 | NSA; netmode_sync(&d);
    check(!g_nm_pend[0] && g_nm_cur == netmode_find("nsa"), "read back: done");
    d.net_rats = SA; netmode_sync(&d);
    netmode_pick("3g", 5000);
    check(netmode_expired(30001) && !g_nm_pend[0] && g_nm_cur == 2, "never taken over: back to SA");
    flag("modefail", "1");
    netmode_pick("lte", 5000);
    check(answer(act, &ok, err) && !strcmp(act, "network.set_mode") && !ok, "a refusal is told");
    flag("modefail", NULL);
    g_nm_pend[0] = 0;
    netmode_pick("auto", 5000); usleep(400000);
    check(log_has("{\"mode\":\"auto\"}") == 1, "automatic by its name");
    g_nm_pend[0] = 0;
    subpage_close();
}

/* a tap on the key that types c, waiting in the queue */
static int queue_key(const char *act)
{
    for (int y = 60; y < 480; y += 6)
        for (int x = 3; x < 320; x += 6)
            if (!strcmp(html_view_click((float)x, (float)y), act)) {
                finger(1, x, y); finger(0, x, y);
                return 1;
            }
    return 0;
}
static int queue_char(const char *pre, int c)
{
    char a[24]; snprintf(a, sizeof a, "act:%s:x%02x", pre, c);
    return queue_key(a);
}

static void test_keyboard(void)
{
    char seen[128] = "";
    char act[32], err[128]; int ok;
    devui_data_t d;
    memset(&d, 0, sizeof d);
    strcpy(d.wifi_ssid, "Test"); strcpy(d.wifi_key, "secret-key"); strcpy(d.wifi_enc, "psk2");
    touch_input_clear_taps(&T);
    for (int l = 0; l < KBD_LAYERS; l++) for (int r = 0; r < 3; r++) for (const char *p = k_kbd_rows[l][r]; *p; p++) seen[(int)*p] = 1;
    seen[' '] = seen[','] = seen['.'] = 1;
    int miss = 0; for (int c = 0x20; c < 0x7f; c++) if (!seen[c]) { miss++; printf("     no key for %c\n", c); }
    check(!miss, "every printable ASCII character has a key");

    wifi_edit_load(&d, NULL, 1);
    subpage_open("wifiedit.html"); render(&D, active_page_path());
    check(g_page_h <= 486, "the page is no taller than before");
    char shown[80]; wf_key_shown(shown, sizeof shown, clk);
    check(!strcmp(shown, "**********"), "the password opens hidden");
    g_wf_show = 1; wf_key_shown(shown, sizeof shown, clk);
    check(!strcmp(shown, "secret-key"), "and can be shown");
    const char *longest[] = { "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW",
                              "&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&&",
                              "iiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiii" };
    for (int i = 0; i < 3; i++) {
        int x, y, w, h;
        strcpy(g_wf_key, longest[i]); render(&D, active_page_path());
        check(html_view_rect(".wfeye", &x, &y, &w, &h) && x + w < 312, "63 characters leave the show / hide button in place");
        check(html_view_rect_nth("a.kk", html_view_rect_nth("a.kk", -1, &x, &y, &w, &h) - 1, &x, &y, &w, &h) && y + h <= 480, "and the keyboard on the screen");
    }
    g_wf_show = 0; g_wf_key[0] = 0;
    for (int l = 0; l < KBD_LAYERS; l++) {        /* keys stay on the screen and in their rows */
        int x, y, w, h, n; g_wf_layer = l; render(&D, active_page_path());
        n = html_view_rect_nth("a.kk", -1, &x, &y, &w, &h);
        int rows = 0, last = -99, out = 0;
        for (int i = 0; i < n; i++) { html_view_rect_nth("a.kk", i, &x, &y, &w, &h); if (x < 0 || x + w > 320 || y + h > 480) out++; if (y > last + 10) { rows++; last = y; } }
        check(!out && rows == 4, "four rows inside the screen");
    }
    g_wf_layer = 0; render(&D, active_page_path());

    /* a quick word: all taps came in while one frame was drawn */
    const char *w1 = "quickly"; for (const char *p = w1; *p; p++) check(queue_char("wfkb", *p), "key found");
    check(keys_drain(&D, &T, clk) == 7 && !strcmp(g_wf_key, "quickly"), "seven taps in the queue: seven letters in order");
    wf_key_shown(shown, sizeof shown, clk);
    check(!strcmp(shown, "******y"), "the last one stays readable");
    wf_key_shown(shown, sizeof shown, clk + 1300);
    check(!strcmp(shown, "*******"), "for a moment");
    queue_key("act:wfkb:shift"); queue_char("wfkb", 'a'); queue_char("wfkb", 'b');
    keys_drain(&D, &T, clk);
    check(!strcmp(g_wf_key, "quicklyAb"), "shift then two letters, not yet redrawn: one capital");
    queue_key("act:wfkb:sym"); keys_drain(&D, &T, clk);
    queue_key("act:wfkb:sym2"); keys_drain(&D, &T, clk);
    check(queue_char("wfkb", '\\') && queue_char("wfkb", '$') && queue_char("wfkb", '|'), "the second page of signs");
    keys_drain(&D, &T, clk);
    check(!strcmp(g_wf_key, "quicklyAb\\$|"), "signs typed");
    queue_key("act:wfkb:save"); keys_drain(&D, &T, clk);
    check(answer(act, &ok, err) && !strcmp(act, "wifi.config.set") && ok, "saved");
    check(log_has("quicklyAb\\\\$|") == 1, "handed over unharmed");
    g_wf_saving_until = 0;
    int before = log_has("u60pro.wifi set");
    strcpy(g_wf_key, "1234567"); wf_key("save", clk); usleep(300000);
    check(log_has("u60pro.wifi set") == before && !strcmp(g_toast, "密码需 8-63 位字符"), "7 characters are refused");
    memset(g_wf_key, 'a', 63); g_wf_key[63] = 0; wf_key("x61", clk);
    check(strlen(g_wf_key) == 63, "no 64th character");
    memset(g_wf_key, 0, sizeof g_wf_key);
    queue_key("act:wff:0");
    check(keys_drain(&D, &T, clk) == 0 && T.tapq_head != T.tapq_tail, "a tap that is no key is left to the page");
    touch_input_clear_taps(&T);

    subpage_open("smsnew.html"); g_cmp_field = 0; g_cmp_num[0] = g_cmp_text[0] = 0; g_cmp_layer = 0; render(&D, active_page_path());
    for (const char *p = "10086"; *p; p++) queue_char("kb", *p);
    queue_key("act:kb:next");
    keys_drain(&D, &T, clk);
    check(!strcmp(g_cmp_num, "10086") && g_cmp_field == 1, "a number and 下一步 in one burst");
    queue_char("kb", 'o'); queue_char("kb", 'k'); keys_drain(&D, &T, clk);
    check(!strcmp(g_cmp_text, "ok"), "the message keyboard follows");
    subpage_open("wifi.html"); render(&D, active_page_path());
    finger(1, 160, 200); finger(0, 160, 200);
    check(keys_drain(&D, &T, clk) == 0, "other pages keep their own way with taps");
    touch_input_clear_taps(&T);

    flag("nfcfail", "1");
    datad_control_async("nfc.set", "{\"enabled\":false}", NULL);
    check(answer(act, &ok, err) && !strcmp(act, "nfc.set") && !ok, "an NFC failure is told");
    flag("nfcfail", NULL);
    subpage_close();
}
#endif

#ifdef DEVUI_PLAIN_OPENWRT
/* the edit page: what is sent for each security, and never "owe" */
static void test_enc(void)
{
    static const struct { const char *enc, *tap, *key; int ok; const char *want; } c[] = {
        { "owe", NULL, "old-password", 1, "{\"ssid\":\"New\"}" },
        { "owe", "wfenc:sae", "old-password", 1, "{\"ssid\":\"New\",\"encryption\":\"sae\",\"key\":\"old-password\"}" },
        { "owe", "wfenc:sae", "short", 0, "密码需 8-63 位字符" },
        { "owe", "wff:1", "old-password", 1, "{\"ssid\":\"New\"}" },
        { "psk2+ccmp", NULL, "old-password", 1, "{\"ssid\":\"New\"}" },
        { "psk2+ccmp", "wfenc:psk2", "old-password", 1, "{\"ssid\":\"New\",\"encryption\":\"psk2\",\"key\":\"old-password\"}" },
        { "sae", "wfenc:owe", "old-password", 1, "{\"ssid\":\"New\",\"encryption\":\"sae\",\"key\":\"old-password\"}" },
        { "", NULL, "old-password", 1, "{\"ssid\":\"New\",\"encryption\":\"sae\",\"key\":\"old-password\"}" },
        { "none", "wff:1", "old-password", 1, "{\"ssid\":\"New\",\"encryption\":\"sae-mixed\",\"key\":\"old-password\"}" },
        { "none", NULL, "old-password", 1, "{\"ssid\":\"New\",\"encryption\":\"none\"}" },
    };
    char l[2048], act[32], err[128]; int ok;
    devui_data_t d;
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        memset(&d, 0, sizeof d);
        strcpy(d.wifi_ssid, "Old"); strcpy(d.wifi_key, c[i].key); strcpy(d.wifi_enc, c[i].enc);
        g_wf_saving_until = 0; g_toast[0] = 0; clk += 10000;
        wifi_edit_load(&d, NULL, !wifi_enc_keyless(wifi_enc_norm(d.wifi_enc))); subpage_open("wifiedit.html");
        if (c[i].tap) wifi_edit_tap(c[i].tap, clk);
        strcpy(g_wf_ssid, "New");
        render(&D, active_page_path());
        const char *h = page_html(active_page_path());
        if (!i) check(strstr(h, "OWE 无需密码") && strstr(h, "act:wfenc:owe' class='segc seg-on'") && !strstr(h, "old-password"), "OWE: five cells, no password field");
        if (i == 6) check(!strstr(h, "act:wfenc:owe") && !strcmp(g_wf_enc, "sae"), "OWE cannot be chosen where it is not");
        int n = last_set(l, sizeof l);
        wf_key("save", clk);
        if (c[i].ok) { check(answer(act, &ok, err) && ok, c[i].enc); usleep(200000); }
        else usleep(500000);
        int m = last_set(l, sizeof l);
        if (c[i].ok && !strstr(l, c[i].want)) printf("     sent %s     want %s\n", l, c[i].want);
        check(c[i].ok ? m == n + 1 && strstr(l, c[i].want) != NULL : m == n && !strcmp(g_toast, c[i].want), "what is sent");
        check(!strstr(l, "owe"), "never OWE");
    }
    /* an unknown security with a new password: that and the name; one that is too short is refused */
    strcpy(d.wifi_enc, "psk2+ccmp"); strcpy(d.wifi_key, "old-password");
    g_wf_saving_until = 0; clk += 10000; wifi_edit_load(&d, NULL, 1); strcpy(g_wf_key, "new"); int n = last_set(l, sizeof l);
    wf_key("save", clk); usleep(500000); check(last_set(l, sizeof l) == n && !strcmp(g_toast, "密码需 8-63 位字符"), "unknown, a short password: refused");
    strcpy(g_wf_key, "new-password"); wf_key("save", clk); check(answer(act, &ok, err) && ok, "a good one"); usleep(200000);
    last_set(l, sizeof l); check(strstr(l, "{\"ssid\":\"Old\",\"key\":\"new-password\"}") != NULL, "the security stays");
    g_wf_saving_until = 0; subpage_close();
}
/* the theme and the unit: each a cell of its own */
static void test_segments(int sys)
{
    int x, y, w, h, x2, y2, w2, h2;
    g_cur = sys; g_scroll = 0;
    for (int i = 0; i < NTHEMES; i++) {
        char a[40]; g_theme = i; apply_glass(); invalidate_render_html_cache(); render(&D, g_pages[sys]);
        snprintf(a, sizeof a, "act:theme:%d' class='segc seg-on'>", i);
        check(strstr(page_html(g_pages[sys]), a) != NULL, g_themes[i].name);
    }
    g_theme = 0; apply_glass(); g_speed_bits = 1; invalidate_render_html_cache(); render(&D, g_pages[sys]);
    check(strstr(page_html(g_pages[sys]), "act:spunit:1' class='segc seg-on'>Mbps") != NULL, "Mbps");
    check(html_view_rect_nth("a[href=\"act:theme:0\"]", 0, &x, &y, &w, &h) && html_view_rect_nth("a[href=\"act:theme:3\"]", 0, &x2, &y2, &w2, &h2) && y == y2 && h >= 40 && x2 + w2 <= 310, "four cells in a row, 40 px high");
    check(html_view_rect_nth("a[href=\"act:spunit:0\"]", 0, &x, &y, &w, &h) && w >= 60 && h >= 34 && x + w <= 310, "MB/s to tap");
    g_speed_bits = 0; invalidate_render_html_cache(); check(strstr(page_html(g_pages[sys]), "act:spunit:0' class='segc seg-on'>MB/s") != NULL, "MB/s"); g_speed_bits = 1;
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
    D = d; memset(&T, 0, sizeof T); T.fd = -1;
    check(strstr(page_html(g_pages[sys]), "factory.html") != NULL, "恢复出厂 on the system page");
    { static struct kv kt[256]; int n = build_kv(kt, g_pages[0]); printf("     %d page tokens of 256\n", n); check(n < 250, "tokens fit"); }
    test_factory();
    test_modes();
    test_keyboard();
    test_enc();
    test_segments(sys);
#else
    check(strstr(page_html(g_pages[sys]), "factory.html") == NULL, "no reset offered on the vendor firmware");
    subpage_open("factory.html");
    check(strstr(page_html(active_page_path()), "frhold") == NULL, "nor on its page");
    subpage_open("lock.html");
    check(strstr(page_html(active_page_path()), "LTE_AND_5G") != NULL, "its four modes as before");
    (void)d;
#endif
    printf("settings_test: %d checks, %d failed\n", g_checks, g_fail);
    fflush(stdout);
    _exit(g_fail ? 1 : 0);
}
