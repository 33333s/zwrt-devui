/*
 * sms_modal_test.c - the message dialog with a long message: the text stays inside its view.
 *
 * Builds the real htmlmain.c (its main() renamed).  A message as operators send them (CR LF line
 * ends, a bare CR, Chinese lines, a long unbroken run) is opened in the dialog and drawn at the
 * top, half way and at the end of its scroll range, and with delete armed.  Every pixel outside
 * the text view (#smsview) must be the same as with a one-line message: the title, the date and
 * the buttons are never painted over, at any scroll.  The text must move with the scroll and no
 * literal "r" from the line ends may reach the page.  html_esc_breaks() is checked on its own.
 *
 * SMS_TEST_OUT=<dir>: the frames as raw RGB565 (320x480, row by row) for a look at them.
 *
 * usage: sms_modal_test   (run by tests/ui/ui_tests.sh)
 *
 * SPDX-License-Identifier: MIT
 */
#define main devui_main
#include "../../src/htmlmain.c"
#undef main

static uint16_t g_test_fb[320 * 480];
static uint16_t g_base[320 * 480], g_base_armed[320 * 480];
static int g_fail, g_checks;
#ifdef DEVUI_PLAIN_OPENWRT
#define BUILD "plain OpenWrt"
#else
#define BUILD "datad"
#endif

static void check(int ok, const char *what)
{
    g_checks++;
    if (!ok) g_fail++;
    printf("%s [%s] %s\n", ok ? "ok  " : "FAIL", BUILD, what);
}

static const char *LONG_SMS =
    "【中国移动】尊敬的客户，您好！\r\n"
    "----------------\r\n"
    "10086 智能客服为您解决以下问题：\r\n"
    "【1】查询话费余额\r\n"
    "【2】查询套餐使用情况\r\n"
    "【3】办理流量加油包\r\n"
    "【f】我的套餐不合适\r\n"
    "----------------\r"
    "回复对应编号即可办理，回复 0 返回上一级菜单。\r\n"
    "温馨提示：本短信免费，请勿向陌生人透露验证码。如有疑问请拨打 10086 咨询，我们将竭诚为您服务。\r\n"
    "https://example.invalid/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\r\n"
    "第二段：为保障您的用卡安全，请定期修改服务密码，不要点击来历不明的链接。\r\n"
    "第三段：感谢您一直以来对中国移动的支持与信任，祝您生活愉快！\r\n"
    "【中国移动】";

static void dump(const char *name, const drm_disp_t *d)
{
    const char *dir = getenv("SMS_TEST_OUT");
    char p[400];
    if (!dir || !dir[0]) return;
    snprintf(p, sizeof p, "%s/%s-%s.rgb565", dir, strchr(BUILD, ' ') ? "ubus" : "datad", name);
    FILE *f = fopen(p, "wb");
    if (!f) return;
    for (int y = 0; y < d->height; y++)
        for (int x = 0; x < d->width; x++) { uint16_t px = fb_get(d, x, y); fwrite(&px, 2, 1, f); }
    fclose(f);
}

/* the message open in the dialog, drawn as a tap on it draws it */
static void open_sms(drm_disp_t *d, const char *text, int scroll, int armed)
{
    char path[300];
    g_sms_open = 7;
    snprintf(g_sms_num, sizeof g_sms_num, "10086");
    snprintf(g_sms_date, sizeof g_sms_date, "12-08 10:21");
    snprintf(g_sms_text, sizeof g_sms_text, "%s", text);
#ifdef DEVUI_PLAIN_OPENWRT
    g_sms_del_armed = armed ? g_sms_open : -1;
#else
    (void)armed;
#endif
    g_sms_scroll = 0;
    snprintf(path, sizeof path, "%s/01-signal.html", UI_DIR);
    invalidate_render_html_cache();
    render(d, path);
    if (scroll) {
        g_sms_scroll = scroll < 0 ? g_sms_scroll_max : scroll;
        render_sms_overlay(d, 1);
    }
}

/* pixels that differ from ref outside the rectangle (x, y, w, h) */
static int diff_outside(const drm_disp_t *d, const uint16_t *ref, int vx, int vy, int vw, int vh)
{
    int n = 0;
    for (int y = 0; y < d->height; y++)
        for (int x = 0; x < d->width; x++) {
            if (x >= vx && x < vx + vw && y >= vy && y < vy + vh) continue;
            if (fb_get(d, x, y) != ref[(size_t)y * d->width + x]) n++;
        }
    return n;
}

static int diff_inside(const drm_disp_t *d, const uint16_t *ref, int vx, int vy, int vw, int vh)
{
    int n = 0;
    for (int y = vy; y < vy + vh; y++)
        for (int x = vx; x < vx + vw; x++)
            if (fb_get(d, x, y) != ref[(size_t)y * d->width + x]) n++;
    return n;
}

static void snap(const drm_disp_t *d, uint16_t *out)
{
    for (int y = 0; y < d->height; y++)
        for (int x = 0; x < d->width; x++) out[(size_t)y * d->width + x] = fb_get(d, x, y);
}

static void breaks_case(const char *in, const char *want, const char *what)
{
    char out[256];
    html_esc_breaks(out, sizeof out, in);
    if (strcmp(out, want)) printf("     got '%s', want '%s'\n", out, want);
    check(!strcmp(out, want), what);
}

int main(void)
{
    drm_disp_t disp = { .fd = -1, .fb = g_test_fb, .width = 320, .height = 480,
                        .pitch = 640, .pitch_px = 320 };
    static uint16_t top[320 * 480], mid[320 * 480];
    int vx, vy, vw, vh, bx, by, bw, bh, mx = 0;

    breaks_case("a\r\nb", "a<br>b", "html_esc_breaks: CR LF is one break");
    breaks_case("a\rb", "a<br>b", "html_esc_breaks: a bare CR is a break");
    breaks_case("a\nb", "a<br>b", "html_esc_breaks: LF is a break");
    breaks_case("a\r\n\r\nb", "a<br><br>b", "html_esc_breaks: an empty line stays (two breaks)");
    breaks_case("x\n\ry", "x<br><br>y", "html_esc_breaks: LF CR is two line ends");
    breaks_case("<b>&\r", "&lt;b&gt;&amp;<br>", "html_esc_breaks: markup escaped, CR at the end");

    paths_init();
    device_init();
    scan_pages();
    g_panel_rot = 0;
    html_view_init(disp.fb, disp.width, disp.height, disp.pitch_px, 0, resolve_ui_font());
    html_view_set_uidir(UI_DIR);
    (void)data_backend_init();
    (void)data_backend_commit_latest();
    if (device_update(data_model_tag())) scan_pages();
    g_render_quiet = 1;

    /* the baselines: a one-line message (nothing to scroll), plain and with delete armed */
    open_sms(&disp, "短信", 0, 0);
    snap(&disp, g_base);
    check(g_sms_scroll_max == 0, "one-line message: nothing to scroll");
    check(html_view_rect("#smsview", &vx, &vy, &vw, &vh), "the text view is laid out");
    open_sms(&disp, "短信", 0, 1);
    snap(&disp, g_base_armed);

    /* the long message */
    open_sms(&disp, LONG_SMS, 0, 0);
    dump("sms-top", &disp);
    snap(&disp, top);
    check(g_sms_scroll_max > 100, "long message: scrolls (more than 100 px)");
    check(html_view_rect("#smsview", &vx, &vy, &vw, &vh), "long message: the text view");
    check(html_view_rect("#smsbody", &bx, &by, &bw, &bh) && bh > vh, "long message: the text is taller than its view");
    {
        int a, b, c, e;
        check(html_view_rect(".mbtns", &a, &b, &c, &e) && vy + vh <= b, "the text view ends above the buttons");
        check(html_view_rect(".smsmdate", &a, &b, &c, &e) && b + e <= vy, "the text view starts below the date");
    }
    int out_top = diff_outside(&disp, g_base, vx, vy, vw, vh);
    if (out_top) printf("     %d pixels outside the view differ\n", out_top);
    check(out_top == 0, "scroll 0: title, date and buttons untouched (every pixel outside the view as with one line)");
    check(diff_inside(&disp, g_base, vx, vy, vw, vh) > 0, "scroll 0: the text is drawn in its view");

    mx = g_sms_scroll_max;
    open_sms(&disp, LONG_SMS, mx / 2, 0);
    dump("sms-mid", &disp);
    snap(&disp, mid);
    out_top = diff_outside(&disp, g_base, vx, vy, vw, vh);
    if (out_top) printf("     %d pixels outside the view differ\n", out_top);
    check(out_top == 0, "half way: nothing painted outside the view");
    check(diff_inside(&disp, top, vx, vy, vw, vh) > 0, "half way: the text moved");

    open_sms(&disp, LONG_SMS, -1, 0);
    dump("sms-bottom", &disp);
    check(g_sms_scroll == mx, "the end: scroll at its maximum");
    out_top = diff_outside(&disp, g_base, vx, vy, vw, vh);
    if (out_top) printf("     %d pixels outside the view differ\n", out_top);
    check(out_top == 0, "the end: nothing painted outside the view");
    check(diff_inside(&disp, mid, vx, vy, vw, vh) > 0, "the end: the text moved again");
    check(html_view_rect("#smsbody", &bx, &by, &bw, &bh) && by + bh >= vy + vh - 1 && by + bh <= vy + vh + 1,
          "the end: the last line meets the bottom of the view");

#ifdef DEVUI_PLAIN_OPENWRT
    open_sms(&disp, LONG_SMS, mx / 2, 1);
    dump("sms-armed", &disp);
    out_top = diff_outside(&disp, g_base_armed, vx, vy, vw, vh);
    if (out_top) printf("     %d pixels outside the view differ\n", out_top);
    check(out_top == 0, "delete armed, half way: nothing painted outside the view");
    check(diff_outside(&disp, g_base, vx, vy, vw, vh) > 0, "delete armed: the button row changed (确认)");
#endif

    /* the button row: three buttons inside the dialog, gaps alike, none cut at the right */
    {
        int mlx, mly, mlw, mlh, rx, ry, rw, rh;
        check(html_view_rect(".modal", &mlx, &mly, &mlw, &mlh) && html_view_rect(".mbtns", &rx, &ry, &rw, &rh),
              "dialog and button row laid out");
#ifdef DEVUI_PLAIN_OPENWRT
        int x[3], w[3], y[3], h[3], ok = 1;
        for (int i = 0; i < 3; i++) {
            char sel[48];
            snprintf(sel, sizeof sel, ".mbtns a:nth-child(%d)", i + 1);
            if (!html_view_rect(sel, &x[i], &y[i], &w[i], &h[i])) ok = 0;
        }
        check(ok, "three buttons");
        printf("     modal %d,%d %dx%d  row %d,%d %dx%d  view %d,%d %dx%d  buttons y %d/%d/%d h %d/%d/%d\n", mlx, mly, mlw, mlh, rx, ry, rw, rh, vx, vy, vw, vh, y[0], y[1], y[2], h[0], h[1], h[2]);
        check(ok && y[0] == y[1] && y[1] == y[2] && y[0] - 11 == ry && h[0] + 22 == rh,
              "one line of buttons, the row exactly as tall as they are (nothing wrapped, no strut)");
        if (ok) {
            int gl = x[0] - rx, g1 = x[1] - (x[0] + w[0]), g2 = x[2] - (x[1] + w[1]), gr = rx + rw - (x[2] + w[2]);
            printf("     buttons: left %d, %d/%d/%d wide, gaps %d %d, right %d (row %d..%d)\n", gl, w[0], w[1], w[2], g1, g2, gr, rx, rx + rw);
            check(gl == 0 && gr >= 0 && gr <= 1, "buttons flush with the row on both sides (no right-edge cut)");
            check(g1 > 0 && abs(g1 - g2) <= 1, "the two gaps alike");
            check(abs(w[0] - w[1]) <= 1 && abs(w[1] - w[2]) <= 1, "three buttons of one width");
            check(x[0] >= mlx && x[2] + w[2] <= mlx + mlw, "the buttons inside the dialog's content box (its padding kept)");
            check(ry + rh == mly + mlh && ry - (vy + vh) == 11, "the row on the bottom of the dialog's content, 11 px under the text view");
        }
#endif
    }

    /* no literal r from the line ends: the text as the dialog has it */
    {
        const char *h = sms_modal_html();
        check(!strstr(h, "----------------r") && !strstr(h, "问题：r") && !strstr(h, "不合适r"), "no literal r at the line ends");
        check(!strchr(h, '\r'), "no CR left in the dialog's page");
    }

    data_backend_close();
    printf("sms_modal_test [%s]: %d checks, %d failed\n", BUILD, g_checks, g_fail);
    return g_fail ? 1 : 0;
}
