/*
 * season_test.c - holiday decorations (include/season.h): the days, the setting shared with the web page, and the
 * pixels: off is the same frame; on, nothing changes on a text, a control, the battery ring or the status bar, the
 * snowflakes of a card stay where they are and go with it, and the pages without decorations never change.
 * SPDX-License-Identifier: MIT
 */
#include <time.h>
#include <stdlib.h>
static time_t g_fake;
static time_t fake_time(time_t *t) { if (t) *t = g_fake; return g_fake; }
#define time fake_time
#define main devui_main
#include "../../src/htmlmain.c"
#undef main

#define N (320 * 480)
static uint16_t g_test_fb[N], g_ref[N], g_on[N];
static int g_fail, g_checks;
static void check(int ok, const char *what) { g_checks++; if (!ok) { g_fail++; printf("FAIL %s\n", what); } }

static time_t day(int y, int m, int d, int hh, int mm)
{
    struct tm t = { .tm_year = y - 1900, .tm_mon = m - 1, .tm_mday = d, .tm_hour = hh, .tm_min = mm, .tm_isdst = -1 };
    return mktime(&t);
}
static int art(int mode, int y, int m, int d) { time_t v = day(y, m, d, 12, 0); struct tm t; localtime_r(&v, &t); return season_art_on(mode, &t); }
static void put(const char *path, const char *text) { FILE *f = fopen(path, "w"); if (f) { fputs(text, f); fclose(f); } }
static int logged(const char *path, const char *what)
{
    char b[4096]; FILE *f = fopen(path, "r"); size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0;
    if (f) fclose(f);
    b[n] = 0;
    return strstr(b, what) != NULL;
}
static void draw(drm_disp_t *D, const char *path, uint16_t *out)
{
    invalidate_render_html_cache();
    render(D, path);
    memcpy(out, D->fb, N * sizeof *out);
}
static int differ(const uint16_t *a, const uint16_t *b) { int n = 0; for (int i = 0; i < N; i++) n += a[i] != b[i]; return n; }

static struct hv_box g_bx[900];

/* the frame of path with the decorations on against off: how many pixels, and none where it must not be */
static int ornament(drm_disp_t *D, const char *path, const char *what, int least)
{
    int n = 0, onbox = 0, onring = 0, onbar = 0, hat = 0, x = 0, y = 0, w = 0, h = 0, nb, home;
    char msg[200];
    season_set(SEASON_OFF); draw(D, path, g_ref);
    season_set(SEASON_ON);  draw(D, path, g_on);
    home = html_view_rect("#home-ring", &x, &y, &w, &h);
    nb = html_view_boxes(g_bx, 900);
    float cx = (float)x + w / 2.f, cy = (float)y + h / 2.f;
    for (int i = 0; i < N; i++) {
        if (g_ref[i] == g_on[i]) continue;
        int px = i % 320, py = i / 320;
        n++;
        if (py < 28) onbar++;
        for (int k = 0; k < nb; k++)
            if (g_bx[k].kind != HV_CARD && px >= g_bx[k].x && px < g_bx[k].x + g_bx[k].w && py >= g_bx[k].y && py < g_bx[k].y + g_bx[k].h) { onbox++; break; }
        if (home) {
            float dx = (float)px + .5f - cx, dy = (float)py + .5f - cy, r = sqrtf(dx * dx + dy * dy), deg = atan2f(dx, -dy) * 57.29578f;
            if (r < 128.f || (r < 133.4f && (deg > -24.f || deg < -50.f))) onring++;   /* the battery arc everywhere but under the hat's brim */
            else if (py < 90 && px < 100) hat++;
        }
        if (g_lock_state == 1 && py >= 440 && py < 472 && px >= 94 && px < 226) onbox++;   /* the pill to unlock */
    }
    snprintf(msg, sizeof msg, "%s: drawn (%d px), none on a text or control (%d), the ring (%d), the status bar (%d)", what, n, onbox, onring, onbar);
    check(n > least && n < 14000 && !onbox && !onring && !onbar && (!home || hat > 1000), msg);
    render(D, path);                                        /* the cached page: not blended a second time */
    check(!differ(D->fb, g_on), "drawn again from the cache: the same frame");
    invalidate_render_html_cache(); render(D, path);
    check(!differ(D->fb, g_on), "and painted again: the same frame");
    season_set(SEASON_OFF); render(D, path);
    snprintf(msg, sizeof msg, "%s: switched off, the frame of before", what);
    check(!differ(D->fb, g_ref), msg);
    return n;
}

/* a page of this test's own, as a main page: a card with text at its right */
static void own_page(const char *right, int toast)
{
    static char h[1400];
    snprintf(h, sizeof h, "<html><head><link rel='stylesheet' href='style.css'></head><body class='dark th-ocean'><div style='height:60px'></div>"
             "<div class='card'><div class='title'>One<span class='r'>%s</span></div><div style='height:60px'></div></div>"
             "<a href='act:x' class='card valrow'><span class='vk'>Two</span><span class='vv'>on</span></a>%s</body></html>", right,
             toast ? "<div class='toast' style='top:56px'>text<br>text<br>text</div>" : "");
    season_next("/ui/02-functions.html", 0, 0);
    html_view_render_html(h);
}
static const struct cardsnow *snow_of(int i) { return i < g_csnows ? &g_csnow[i] : NULL; }
static int same_places(const struct cardsnow *a, const struct cardsnow *b)
{
    int n = 0;
    for (int k = 0; k < CARD_FLAKES; k++)
        n += a->f[k].size >= 0 && a->f[k].size == b->f[k].size && a->f[k].dx == b->f[k].dx && a->f[k].dy == b->f[k].dy && a->f[k].turn == b->f[k].turn;
    return n;
}
static int flakes_in(const struct cardsnow *a) { int n = 0; for (int k = 0; k < CARD_FLAKES; k++) n += a->f[k].size >= 0; return n; }

static void snow_tests(drm_disp_t *D)
{
    struct cardsnow a, b;
    char msg[160], num[40];
    int few = 9, many = 0, cards = 0;

    /* strewn by the card and the day, not by when it is drawn */
    season_set(SEASON_ON); g_csnow_day = 0;
    own_page("12", 0); a = *snow_of(0); b = *snow_of(1);
    check(g_csnows == 2 && flakes_in(&a) >= 2 && flakes_in(&b) >= 2, "two cards, their flakes");
    check(memcmp(a.f, b.f, sizeof a.f) != 0, "each its own way");
    for (int i = 0; i < 20; i++) own_page("12", 0);
    check(!memcmp(&a, snow_of(0), sizeof a) && !memcmp(&b, snow_of(1), sizeof b), "painted 20 times more: none has moved");
    g_csnow_day = 0; own_page("12", 0);
    check(!memcmp(&a, snow_of(0), sizeof a), "the program started anew that day: the same");
    g_fake += 86400; own_page("12", 0);
    check(!season_stamp() || memcmp(a.f, snow_of(0)->f, sizeof a.f) != 0, "the next day: another way");
    g_fake -= 86400;

    /* a text that grows: only what it touches moves, once, and it does not come back */
    int moved = 0;
    own_page("1", 0); a = *snow_of(0);
    for (int l = 1; l < 26; l++) {
        for (int i = 0; i < l; i++) num[i] = (char)('0' + i % 10);
        num[l] = 0;
        own_page(num, 0); b = *snow_of(0);
        moved += flakes_in(&a) - same_places(&a, &b);
        int nb = html_view_boxes(g_bx, 900), hit = 0;
        const struct hv_box *c = NULL;
        for (int i = 0; i < nb && !c; i++) if (g_bx[i].kind == HV_CARD) c = &g_bx[i];
        for (int k = 0; k < CARD_FLAKES; k++) {
            if (b.f[k].size < 0) continue;
            int e = (int)ceilf(k_flake_r[b.f[k].size]), fx = c->x + c->w + b.f[k].dx, fy = c->y + b.f[k].dy;
            for (int i = 0; i < nb; i++)
                if (g_bx[i].kind != HV_CARD) hit += fx - e < g_bx[i].x + g_bx[i].w && fx + e >= g_bx[i].x && fy - e < g_bx[i].y + g_bx[i].h && fy + e >= g_bx[i].y;
        }
        snprintf(msg, sizeof msg, "a text of %d figures at the right: no flake on it (%d)", l, hit);
        check(!hit, msg);
        own_page(num, 0);
        check(!memcmp(&b, snow_of(0), sizeof b), "and they rest there");
        a = b;
    }
    own_page("1", 0);
    check(!memcmp(&a, snow_of(0), sizeof a), "the text short again: nothing jumps back");
    printf("     a text growing to 25 figures moved %d flakes in all, %d are left\n", moved, flakes_in(&a));

    /* a toast lies over them */
    season_set(SEASON_OFF); own_page("1", 1); memcpy(g_ref, D->fb, sizeof g_ref);
    season_set(SEASON_ON);  own_page("1", 1); memcpy(g_on, D->fb, sizeof g_on);
    { int nb = html_view_boxes(g_bx, 900), bad = 0, t = 0;
      for (int i = 0; i < nb; i++) if (g_bx[i].kind == HV_TOAST)
          for (int y = g_bx[i].y + 23; y < g_bx[i].y + g_bx[i].h - 23; y++) for (int x = g_bx[i].x; x < g_bx[i].x + g_bx[i].w; x++, t++) bad += g_ref[y * 320 + x] != g_on[y * 320 + x];
      check(t > 1000 && !bad, "a toast stays whole"); }

    /* each card of the pages: how many flakes */
    for (int i = 0; i < g_npages; i++) {
        g_csnow_day = 0; draw(D, g_pages[i], g_on);
        for (int k = 0; k < g_csnows; k++, cards++) { int f = flakes_in(&g_csnow[k]); if (f < few) few = f; if (f > many) many = f; }
    }
    snprintf(msg, sizeof msg, "2 to 4 flakes a card on the main pages (%d to %d on %d cards)", few, many, cards);
    check(few >= 2 && many <= 4, msg);
    printf("     %s\n", msg);

    /* scrolling: they go with their cards, in the page kept for scrolling too (auto on the 27th is without, on the 25th
     * with: the system page is the same but for them) */
    const time_t with = g_fake, without = g_fake + 2 * 86400;
    season_set(SEASON_AUTO);
    for (int i = 0; i < g_npages; i++) {
        static uint8_t mask[320 * SCROLLMAX];
        static uint16_t tall[320 * SCROLLMAX];
        g_cur = i; g_scroll = 0; draw(D, g_pages[i], g_on);
        if (g_page_h < 500) continue;
        if (g_page_h > SCROLLMAX) { check(0, "a page taller than this test takes"); continue; }
        const int ph = g_page_h;
        int bad = 0, seen = 0, steps = 0;
        g_fake = without; g_scrollbuf_ok = 0; scrollbuf_prepare(g_pages[i], ph); memcpy(tall, g_scrollbuf, (size_t)(320 * ph) * 2);
        g_fake = with;    g_scrollbuf_ok = 0; scrollbuf_prepare(g_pages[i], ph);
        for (int k = 0; k < 320 * ph; k++) mask[k] = tall[k] != g_scrollbuf[k];
        for (int s = 0; s <= ph - 480; s += 23, steps++) {
            g_scroll = s;
            g_fake = without; draw(D, g_pages[i], g_ref);
            g_fake = with;    draw(D, g_pages[i], g_on);
            for (int k = 28 * 320; k < N; k++) {
                int m = mask[k + s * 320];
                seen += m;
                bad += m != (g_ref[k] != g_on[k]);
            }
        }
        /* (a pixel painted so faintly that the dither of its new row hides it is no move) */
        snprintf(msg, sizeof msg, "%.40s scrolled by %d steps: the same flakes on the same cards (%d of %d px differ)", strrchr(g_pages[i], '/'), steps, bad, seen);
        check(seen > 1500 && bad * 25 < seen, msg);
        printf("     %s\n", msg);
        g_scroll = 0;
    }
    season_set(SEASON_ON);
    g_cur = 0;
}

/* pages without decorations: pixel by pixel as without */
static void plain_pages(drm_disp_t *D)
{
    static const char *const subs[] = { "smsnew.html", "wifiedit.html", "simpin.html", "wifiqr.html", "speedtest.html", "factory.html", "cell.html" };
    static const char *const decor[] = { "control.html", "sms.html", "wifi.html", "lock.html", "glass.html" };
    char p[300], msg[120];
    int was = g_lock_state;
    for (int i = 0; i < 2; i++) {
        snprintf(p, sizeof p, "%s/%s", UI_DIR, i ? "menu.html" : "lockscreen.html");
        g_lock_state = i ? 0 : 3;
        season_set(SEASON_OFF); draw(D, p, g_ref); season_set(SEASON_ON); draw(D, p, g_on);
        check(!differ(g_ref, g_on), i ? "the power menu: untouched" : "the PIN pad: untouched");
    }
    g_lock_state = was;
    for (size_t i = 0; i < sizeof subs / sizeof subs[0]; i++) {
        if (!subpage_open(subs[i])) continue;
        season_set(SEASON_OFF); draw(D, active_page_path(), g_ref); season_set(SEASON_ON); draw(D, active_page_path(), g_on);
        snprintf(msg, sizeof msg, "%s: untouched", subs[i]);
        check(!differ(g_ref, g_on), msg);
        subpage_close();
    }
    for (size_t i = 0; i < sizeof decor / sizeof decor[0]; i++) {
        if (!subpage_open(decor[i])) continue;
        ornament(D, active_page_path(), decor[i], 300);
        subpage_close();
    }
}

int main(void)
{
    drm_disp_t D = { .fd = -1, .fb = g_test_fb, .width = 320, .height = 480, .pitch = 640, .pitch_px = 320 };
    const char *dir = getenv("SEASON_TEST_DIR"), *wp = getenv("SEASON_TEST_WALLPAPER");
    char conf[300], log[300], uci[300], msg[96];
    int x, y, w, h;

    /* the days */
    check(!art(SEASON_AUTO, 2026, 12, 19) && art(SEASON_AUTO, 2026, 12, 20) && art(SEASON_AUTO, 2026, 12, 26) &&
          !art(SEASON_AUTO, 2026, 12, 27), "auto: 20 to 26 December, both included");
    check(art(SEASON_AUTO, 2031, 12, 25) && !art(SEASON_AUTO, 2026, 1, 1) && !art(SEASON_AUTO, 2026, 11, 25), "every year, that month only");
    check(!art(SEASON_AUTO, 2023, 12, 25) && !art(SEASON_AUTO, 1970, 1, 1) && art(SEASON_AUTO, 2024, 12, 25), "auto: not before the clock is set");
    check(art(SEASON_ON, 2026, 7, 1) && art(SEASON_ON, 1970, 1, 1), "on: always");
    check(!art(SEASON_OFF, 2026, 12, 25) && !art(-1, 2026, 12, 25), "off, or not read yet: never");

    /* the setting: DEVUI_SEASON_CONF is the config file's stand-in, MOCK_UCI what tests/mock_uci.sh answers from */
    if (!dir) dir = "/tmp";
    snprintf(conf, sizeof conf, "%s/sdx75theme", dir); snprintf(log, sizeof log, "%s/log", dir); snprintf(uci, sizeof uci, "%s/uci", dir);
    setenv("DEVUI_SEASON_CONF", conf, 1); setenv("MOCK_LOG", log, 1); setenv("MOCK_UCI", uci, 1);
    remove(conf); remove(log); remove(uci);
    g_fake = day(2026, 12, 25, 12, 0);
    check(season_mode() == -1 && !season_changed(), "nothing before the first read");
    season_sync();
    check(season_mode() == SEASON_AUTO && season_changed() && !season_changed(), "no config file: auto, told once");
    season_sync(); check(!season_changed(), "nothing new");
    put(uci, "sdx75theme.season.mode=off\n"); put(conf, "config season 'season'\n\toption mode 'off'\n");
    season_sync(); check(season_mode() == SEASON_OFF && season_changed(), "changed on the web page: taken over");
    put(uci, "sdx75theme.season.mode=on\n");
    season_sync(); check(season_mode() == SEASON_OFF, "uci is not run while the file is the same");
    put(conf, "config season 'season'\n\toption mode 'on'\n");
    season_sync(); check(season_mode() == SEASON_ON && season_changed(), "on");
    put(uci, "sdx75theme.season.mode=sometimes\n"); put(conf, "config season 'season'\n\toption mode 'sometimes'\n");
    season_sync(); check(season_mode() == SEASON_AUTO, "an unknown value: auto");
    season_set(SEASON_OFF); check(season_mode() == SEASON_OFF, "a tap shows at once");
    season_set(7); season_set(-1); check(season_mode() == SEASON_OFF, "no such mode: ignored");
    put(conf, "config season 'season'\n\toption mode 'on'\n\n");
    season_sync();
    check(season_mode() == SEASON_OFF && logged(log, "uci set sdx75theme.season=season\nuci set sdx75theme.season.mode=off\nuci commit sdx75theme\n"),
          "and is written; it wins over a change not read yet");
    remove(log); season_set(SEASON_OFF); season_sync();
    check(!logged(log, "uci"), "tapped again: not written again");
    remove(conf); remove(log); season_set(SEASON_ON); season_sync();
    check(access(conf, F_OK) == 0 && logged(log, "season.mode=on\nuci commit"), "a config file that is not there is made");
    season_sync(); check(season_mode() == SEASON_ON, "and kept");
    setenv("DEVUI_SEASON_CONF", "/nonexistent/sdx75theme", 1); setenv("DEVUI_UCI_REAL", getenv("DEVUI_UCI") ? getenv("DEVUI_UCI") : "", 1);
    { char *u = getenv("DEVUI_UCI") ? strdup(getenv("DEVUI_UCI")) : NULL;
      setenv("DEVUI_UCI", "/nonexistent/uci", 1);
      season_set(SEASON_OFF); season_sync(); season_sync();
      check(season_mode() == SEASON_OFF, "it cannot be saved: quietly kept as tapped");
      /* the commit fails, the revert does not: still told in the log */
      char bin[300], err[300], c[700]; int keep;
      snprintf(bin, sizeof bin, "%s/uci-full", dir); snprintf(err, sizeof err, "%s/err", dir);
      snprintf(c, sizeof c, "#!/bin/sh\n[ \"$1\" = -q ] && shift\necho \"$1\" >> '%s/full.log'\n[ \"$1\" != commit ]\n", dir);
      put(bin, c); chmod(bin, 0755); setenv("DEVUI_UCI", bin, 1);
      setenv("DEVUI_SEASON_CONF", conf, 1);
      snprintf(c, sizeof c, "%s/full.log", dir); remove(c);
      fflush(stderr); keep = dup(2); if (!freopen(err, "w", stderr)) check(0, "stderr to a file");
      season_set(SEASON_ON); season_sync(); fflush(stderr); dup2(keep, 2); close(keep);
      check(logged(c, "set\nset\ncommit\nrevert\n") && logged(err, "season: the setting is not saved"), "the commit fails: taken back, and told");
      check(season_mode() == SEASON_ON, "and kept as tapped");
      if (u) setenv("DEVUI_UCI", u, 1); else unsetenv("DEVUI_UCI");
      remove(log); season_set(SEASON_ON); season_sync();
      check(logged(log, "mode=on\nuci commit"), "tapped once more: tried again"); }

    /* the pictures */
    paths_init();
    if (getenv("MOCK_TOPFLOW")) { g_dev = DEV_TOPFLOW; g_dev_forced = 1; } else { g_dev = DEV_U60; g_dev_forced = 1; }
    scan_pages();
    g_panel_rot = 0;
    html_view_init(g_test_fb, 320, 480, 320, 0, resolve_ui_font());
    html_view_set_uidir(UI_DIR);
    data_backend_init(); data_backend_commit_latest();
    for (int pass = 0; pass < (wp && wp[0] ? 2 : 1); pass++) {
        if (pass) {
            snprintf(g_wp_file, sizeof g_wp_file, "%s/wallpaper.jpg", wp);
            snprintf(g_wp_conf_file, sizeof g_wp_conf_file, "%s/wallpaper.conf", wp);
            wallpaper_poll();
            check(html_view_wallpaper_on(), "a wallpaper");
        }
        for (g_theme = 0; g_theme < NTHEMES; g_theme++) {
            snprintf(msg, sizeof msg, "home, %s%s", g_themes[g_theme].cls, pass ? ", wallpaper" : "");
            ornament(&D, g_pages[0], msg, 6000);
        }
        g_theme = 0;
        g_lock_state = 1; { int k = ornament(&D, g_pages[0], "the locked preview", 6000); g_lock_state = 0;
          check(k > ornament(&D, g_pages[0], "home again", 6000), "the locked preview has a little more"); }
        /* auto by the day, through the page */
        season_set(SEASON_OFF); draw(&D, g_pages[0], g_ref);
        season_set(SEASON_AUTO); draw(&D, g_pages[0], g_on);
        check(differ(g_ref, g_on) > 1000, "auto on 25 December: drawn");
        g_fake = day(2026, 12, 27, 12, 0);
        season_set(SEASON_OFF); draw(&D, g_pages[0], g_ref);
        season_set(SEASON_AUTO); draw(&D, g_pages[0], g_on);
        check(!differ(g_ref, g_on), "auto on the 27th: the same frame as off");
        g_fake = day(2026, 12, 25, 12, 0);
        for (int i = 1; i < g_npages; i++) {
            if (strstr(g_pages[i], "system")) continue;     /* its own segments differ */
            g_cur = i; snprintf(msg, sizeof msg, "%.70s", strrchr(g_pages[i], '/'));
            ornament(&D, g_pages[i], msg, 250);
        }
        g_cur = 0;
        plain_pages(&D);
        if (!pass) snow_tests(&D);
        /* a page swipe draws the page the same way */
        season_set(SEASON_ON); draw(&D, g_pages[0], g_on);
        render_page_to_pair_buf(g_bufA, g_pages[0], page_html(g_pages[0]), 0);
        check(!differ(g_bufA, g_on), "the page as it swipes in: the same");
        /* the U60's panel is upside down */
        html_view_set_rotate(1); draw(&D, g_pages[0], g_ref); html_view_set_rotate(0);
        int bad = 0; for (int i = 0; i < N; i++) bad += g_ref[N - 1 - i] != g_on[i];
        check(!bad, "turned with the panel");
    }

    /* the row on the system page */
    for (int i = 0; i < g_npages; i++) {
        if (!strstr(g_pages[i], "system")) continue;
        g_cur = i;
        for (int m = 0; m < NSEASON_MODES; m++) {
            char on[64];
            season_set(m);
            snprintf(on, sizeof on, "act:season:%d' class='segc seg-on'", m);
            check(strstr(page_html(g_pages[i]), on) != NULL, "the segment lit is the setting");
        }
        g_scroll = 0; invalidate_render_html_cache(); render(&D, g_pages[i]);
        check(html_view_rect("#seasonseg", &x, &y, &w, &h) && w >= 270 && h >= 36, "three segments");
        g_scroll = y - 240; if (g_scroll > g_page_h - 480) g_scroll = g_page_h - 480;
        render(&D, g_pages[i]);
        html_view_rect("#seasonseg", &x, &y, &w, &h);
        for (int m = 0; m < NSEASON_MODES; m++) {
            char want[24]; snprintf(want, sizeof want, "act:season:%d", m);
            check(!strcmp(tap_action(x + w * (2 * m + 1) / 6, y + h / 2), want), "each answers its tap");
        }
        {   /* it takes a drag like the rows of auto-off and refresh */
            int which = 0, n = 0, bx, by, bw, bh;
            check(seg_arm_at(x + 3, y + h / 2, &which, &n, &bx, &by, &bw, &bh) && which == SEG_SEASON && n == NSEASON_MODES &&
                  bx == x && bw == w, "a finger on it arms it, three cells");
            check(!seg_arm_at(x + 3, y - 12, &which, &n, &bx, &by, &bw, &bh), "not above it");
            g_segdrag = SEG_SEASON;
            check(!strstr(season_seg_html(), "seg-on"), "no cell lit under the box while it is dragged");
            g_segdrag = 0;
            check(strstr(season_seg_html(), "seg-on") != NULL, "and lit again after");
        }
        g_scroll = 0;
    }

    /* what it costs a redraw */
    {
        struct timespec a, b; double t[2];
        g_cur = 0; draw(&D, g_pages[0], g_on);
        for (int k = 0; k < 2; k++) {
            season_set(k ? SEASON_ON : SEASON_OFF);
            clock_gettime(CLOCK_MONOTONIC, &a);
            for (int i = 0; i < 2000; i++) season_ring(160, 174);
            clock_gettime(CLOCK_MONOTONIC, &b);
            t[k] = ((b.tv_sec - a.tv_sec) * 1e6 + (b.tv_nsec - a.tv_nsec) / 1e3) / 2000;
        }
        int kept = (int)(NFLAKE_R * NFLAKE_D * sizeof(sflake) + sizeof g_csnow + sizeof g_sbox);
        for (int i = 0; i < NSP; i++) kept += season_pic(i)->w * season_pic(i)->h * 4;
        spic q = { 0 };
        clock_gettime(CLOCK_MONOTONIC, &a);
        spray_make(&q, SPRAY_W, SPRAY_H, (spt){ SPRAY_X, SPRAY_Y }, 137.f, 1.f, 0); free(q.px);
        corner_make(&q, 104, 50, (float[]){ 11, 13, 11, 8, 5, 2, 0 }, 7, (struct sfir[]){ { 53, 4, 28, 0 }, { 25, 5, 40, 7 } }, 2, 3, 0); free(q.px);
        clock_gettime(CLOCK_MONOTONIC, &b);
        printf("     this host: the hat %.1f us a frame on, %.3f us off; the ring's holly and one corner worked out once in %.2f ms; %d bytes kept in all\n",
               t[1], t[0], (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6, kept);
        for (int i = 0; i < g_npages; i++) {
            double m[2];
            for (int k = 0; k < 2; k++) {
                season_set(k ? SEASON_ON : SEASON_OFF); draw(&D, g_pages[i], g_on);
                clock_gettime(CLOCK_MONOTONIC, &a);
                for (int r = 0; r < 30; r++) draw(&D, g_pages[i], g_on);
                clock_gettime(CLOCK_MONOTONIC, &b);
                m[k] = ((b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6) / 30;
            }
            printf("     %-24s painted anew: %.2f ms without, %.2f ms with\n", strrchr(g_pages[i], '/') + 1, m[0], m[1]);
        }
    }
    printf("season_test: %d checks, %d failed\n", g_checks, g_fail);
    fflush(stdout);
    _exit(g_fail ? 1 : 0);
}
