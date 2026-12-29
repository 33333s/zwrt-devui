/*
 * season_test.c - holiday decorations (include/season.h): shown whatever the date, the setting shared with the web page, and the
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
            if (g_bx[k].kind != HV_CARD && box_dist(&g_bx[k], px, py) <= 0.f) { onbox++; break; }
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
static const char *g_own_left = "";
static void own_page(const char *right, int toast)
{
    static char h[1400];
    snprintf(h, sizeof h, "<html><head><link rel='stylesheet' href='style.css'></head><body class='dark th-ocean'><div style='height:60px'></div>"
             "<div class='card'><div class='title'>One<span>%s</span><span class='r'>%s</span></div><div style='height:60px'></div></div>"
             "<a href='act:x' class='card valrow'><span class='vk'>Two</span><span class='vv'>on</span></a>%s</body></html>", g_own_left, right,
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

/* the rules of a drift, on the page just painted: how many cards; bad: how many flakes break one */
static int drift_rules(int *bad, int *none, int *lone)
{
    int nb = html_view_boxes(g_bx, 900), cards = 0, at = 0;
    for (int i = 0; i < nb; i++) {
        if (g_bx[i].kind != HV_CARD) continue;
        cards++;
        const struct cardsnow *s = snow_of(at++);                 /* (painted once since the day began: in the page's order) */
        const struct hv_box *c = &g_bx[i];
        if (!s || !flakes_in(s)) { ++*none; continue; }
        float l = 99, t = 99, e = -99, b = -99;
        *lone += flakes_in(s) == 1;
        *bad += s->f[0].size != (strstr(g_pages[g_cur], "00-home") && !g_subpage[0] ? 3 : 2);     /* the large one is there */
        for (int k = 0; k < CARD_FLAKES; k++) {
            const struct cflake *f = &s->f[k];
            if (f->size < 0) continue;
            const float r = k_flake_r[f->size], fx = c->x + c->w + f->dx + .5f, fy = c->y + f->dy + .5f;
            if (f->dx - r < l) l = f->dx - r;
            if (f->dy - r < t) t = f->dy - r;
            if (f->dx + r > e) e = f->dx + r;
            if (f->dy + r > b) b = f->dy + r;
            *bad += k && f->size > 1;
            *bad += c->y >= 28 && fy - r < 29.f;                 /* nor under the status bar */
            for (int j = 0; j < k; j++) *bad += s->f[j].size == f->size;
            if (k) { float d = hypotf((float)(f->dx - s->f[0].dx), (float)(f->dy - s->f[0].dy)); *bad += d < 12.f || d > 22.f; }
            for (int j = 0; j < nb; j++) {
                const struct hv_box *q = &g_bx[j];
                if (q->kind == HV_CARD || q->kind == HV_TOAST || (q->x <= 0 && q->w >= 320 && q->h <= 28)) continue;
                float d = q->rad ? box_dist(q, c->x + c->w + f->dx, c->y + f->dy) : hypotf(fmaxf(0, fmaxf(q->x - fx, fx - q->x - q->w)), fmaxf(0, fmaxf(q->y - fy, fy - q->y - q->h)));
                *bad += d < r + 5.f || (q->kind == HV_TEXT && fy >= q->y && fy <= q->y + q->h && d < r + 14.f);
            }
        }
        *bad += e - l > 36.f || b - t > 24.f;
    }
    return cards;
}

static void week_tests(drm_disp_t *D)
{
    static const char *const subs[] = { "control.html", "sms.html", "wifi.html", "lock.html", "glass.html", "mu5252.html" };
    const time_t was = g_fake;
    int bad = 0, none = 0, lone = 0, cards = 0;
    char msg[160];
    check(k_flake_r[0] >= 4.6f, "no flake as small as an asterisk");
    season_set(SEASON_ON);
    for (int d = 0; d < 28; d++) {
        g_fake = day(2026, 12, 20, 12, 0) + d * 86400;
        for (int i = 0; i < g_npages; i++) {
            g_cur = i; g_csnow_day = 0; draw(D, g_pages[i], g_on);
            cards += drift_rules(&bad, &none, &lone);
        }
        for (size_t i = 0; i < sizeof subs / sizeof subs[0]; i++) {
            if (!subpage_open(subs[i])) continue;
            g_csnow_day = 0; draw(D, active_page_path(), g_on);
            cards += drift_rules(&bad, &none, &lone);
            subpage_close();
        }
    }
    g_fake = was; g_cur = 0; g_csnow_day = 0;
    snprintf(msg, sizeof msg, "four weeks, every page: %d cards, %d with one flake, %d with none, %d rules broken", cards, lone, none, bad);
    check(cards > 500 && !bad && !none, msg);
    printf("     %s\n", msg);

    /* the colour of those in the air: by what is behind them, and steady */
    check(!air_light(0, 100) && !air_light(0, 160) && air_light(0, 200) && air_light(0, 160) && !air_light(0, 140), "flakes in the air: blue on light ground, no turning over between");
    air_light(0, 0);

    /* a light pane: on a dark wallpaper what lies off it is white, on a light one ice blue; on the pane ice blue */
    check(!card_dark(0, 130) && !card_dark(0, 110) && card_dark(0, 60) && card_dark(1, 110) && !card_dark(1, 130), "round a card: no turning over between");
    for (int dark = 0; dark < 2; dark++) {
        const struct hv_box c = { 10, 100, 300, 58, HV_CARD, 29, 77 };
        const int ground = dark ? 24 : 240;
        int white = 0, blue = 0, on_blue = 0, on_white = 0;
        season_set(SEASON_OFF); draw(D, g_pages[0], g_ref);
        g_sboxes = 0; g_csnows = 0;
        for (int y = 0; y < 480; y++) for (int x = 0; x < 320; x++) {
            int v = box_dist(&c, x, y) > 0.f ? ground : 176;
            html_view_fill_rect(x, y, 1, 1, v, v, v, 255);
        }
        memcpy(g_ref, D->fb, sizeof g_ref);
        for (uint32_t key = 1; key < 9; key++) { g_csnows = 0; season_card(&c, key * 2654435761u, 0, 1); }
        for (int i = 0; i < N; i++) {
            if (D->fb[i] == g_ref[i]) continue;
            const int l = html_view_luma(i % 320, i / 320, 1, 1), out = box_dist(&c, i % 320, i / 320) > 0.f;
#if SEASON_THEME == SEASON_NEWYEAR
            if (out) { white += l > 165; blue += l > 85 && l < 160 && (D->fb[i] >> 11 & 31) > (D->fb[i] & 31) + 4; }
#else
            if (out) { white += l > 200; blue += l > 90 && l < 170 && (D->fb[i] & 31) * 2 > (D->fb[i] >> 5 & 63) + 6; }
#endif
            else { on_blue += l < 160; on_white += l > 190; }
        }
        snprintf(msg, sizeof msg, "a light pane on a %s ground: off it %d white, %d blue; on it %d blue, %d white", dark ? "dark" : "light", white, blue, on_blue, on_white);
#if SEASON_THEME == SEASON_NEWYEAR
        check(on_blue > 60 && !on_white && (dark ? white > 40 : blue > 60), msg);
#else
        check(on_blue > 60 && !on_white && (dark ? white > 40 && blue * 20 < white : blue > 60), msg);
#endif
        printf("     %s\n", msg);
    }
    season_set(SEASON_ON); g_csnow_day = 0;
}

static void snow_tests(drm_disp_t *D)
{
    struct cardsnow a, b;
    char msg[160], num[40];
    int few = 9, many = 0, cards = 0;

    /* strewn by the card and the day, not by when it is drawn */
    season_set(SEASON_ON); g_csnow_day = 0;
    own_page("12", 0); a = *snow_of(0); b = *snow_of(1);
    check(g_csnows == 2 && flakes_in(&a) >= 1 && flakes_in(&b) >= 1, "two cards, their flakes");
    check(memcmp(a.f, b.f, sizeof a.f) != 0, "each its own way");
    for (int i = 0; i < 20; i++) own_page("12", 0);
    check(!memcmp(&a, snow_of(0), sizeof a) && !memcmp(&b, snow_of(1), sizeof b), "painted 20 times more: none has moved");
    g_csnow_day = 0; own_page("12", 0);
    check(!memcmp(&a, snow_of(0), sizeof a), "the program started anew that day: the same");
    g_fake += 86400; own_page("12", 0);
    check(memcmp(a.f, snow_of(0)->f, sizeof a.f) != 0, "the next day: another way");
    g_fake -= 86400;

    /* a text that grows, from the right end or towards it: only what it touches moves, once, and it does not come back */
    for (int left = 0; left < 2; left++) {
        int moved = 0;
        g_csnow_day = 0;
        own_page(left ? "" : "1", 0); a = *snow_of(0);
        for (int l = 1; l < (left ? 33 : 26); l++) {
            for (int i = 0; i < l; i++) num[i] = (char)('0' + i % 10);
            num[l] = 0;
            g_own_left = left ? num : "";
            own_page(left ? "" : num, 0); b = *snow_of(0);
            moved += flakes_in(&a) - same_places(&a, &b);
            int nb = html_view_boxes(g_bx, 900), hit = 0;
            const struct hv_box *c = NULL;
            for (int i = 0; i < nb && !c; i++) if (g_bx[i].kind == HV_CARD) c = &g_bx[i];
            for (int k = 0; k < CARD_FLAKES; k++)
                for (int i = 0; i < nb && b.f[k].size >= 0; i++)
                    if (g_bx[i].kind == HV_TEXT) hit += box_dist(&g_bx[i], c->x + c->w + b.f[k].dx, c->y + b.f[k].dy) < k_flake_r[b.f[k].size] + 5.f;
            snprintf(msg, sizeof msg, "a text of %d figures %s: no flake within 5 px of it (%d)", l, left ? "reaching over" : "at the right", hit);
            check(!hit, msg);
            own_page(left ? "" : num, 0);
            check(!memcmp(&b, snow_of(0), sizeof b), "and they rest there");
            if (same_places(&a, &b) < flakes_in(&a)) {              /* touched: out again for a while, and it stays */
                g_own_left = "";
                own_page(left ? "" : "1", 0);
                check(!memcmp(&b, snow_of(0), sizeof b), "the text short for once: nothing jumps back");
            }
            a = b;
        }
        g_own_left = "";
        own_page(left ? "" : "1", 0);
        check(!memcmp(&a, snow_of(0), sizeof a), "the text short again: nothing jumps back");
        check(!left || moved > 0, "the text did come to touch one");
        printf("     a text growing %s moved %d flakes in all, %d are left\n", left ? "from the left" : "at the right", moved, flakes_in(&a));
    }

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
    snprintf(msg, sizeof msg, "1 to 3 flakes a card on the main pages (%d to %d on %d cards)", few, many, cards);
    check(few >= 1 && many <= 3, msg);
    printf("     %s\n", msg);

    /* scrolling: they go with their cards, in the page kept for scrolling too (the
     * setting's own segment as while it is dragged: the system page is the same but for them) */
    g_segdrag = SEG_SEASON;
    for (int i = 0; i < g_npages; i++) {
        static uint8_t mask[320 * SCROLLMAX];
        static uint16_t tall[320 * SCROLLMAX];
        season_set(SEASON_ON); g_cur = i; g_scroll = 0; draw(D, g_pages[i], g_on);
        if (g_page_h < 500) continue;
        if (g_page_h > SCROLLMAX) { check(0, "a page taller than this test takes"); continue; }
        const int ph = g_page_h;
        int bad = 0, seen = 0, steps = 0;
        season_set(SEASON_OFF); g_scrollbuf_ok = 0; scrollbuf_prepare(g_pages[i], ph); memcpy(tall, g_scrollbuf, (size_t)(320 * ph) * 2);
        season_set(SEASON_ON);  g_scrollbuf_ok = 0; scrollbuf_prepare(g_pages[i], ph);
        for (int k = 0; k < 320 * ph; k++) mask[k] = tall[k] != g_scrollbuf[k];
        for (int s = 0; s <= ph - 480; s += 23, steps++) {
            g_scroll = s;
            season_set(SEASON_OFF); draw(D, g_pages[i], g_ref);
            season_set(SEASON_ON);  draw(D, g_pages[i], g_on);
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
    g_segdrag = 0;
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

    /* the setting: DEVUI_SEASON_CONF is the config file's stand-in, MOCK_UCI what tests/mock_uci.sh answers from */
    if (!dir) dir = "/tmp";
    snprintf(conf, sizeof conf, "%s/sdx75theme", dir); snprintf(log, sizeof log, "%s/log", dir); snprintf(uci, sizeof uci, "%s/uci", dir);
    setenv("DEVUI_SEASON_CONF", conf, 1); setenv("MOCK_LOG", log, 1); setenv("MOCK_UCI", uci, 1);
    remove(conf); remove(log); remove(uci);
    g_fake = day(2026, 12, 25, 12, 0);
    check(season_mode() == -1 && !season_changed(), "nothing before the first read");
    season_sync();
    check(season_mode() == SEASON_ON && season_changed() && !season_changed(), "no config file: on, told once");
    season_sync(); check(!season_changed(), "nothing new");
    put(uci, "sdx75theme.season.mode=off\n"); put(conf, "config season 'season'\n\toption mode 'off'\n");
    season_sync(); check(season_mode() == SEASON_OFF && season_changed(), "changed on the web page: taken over");
    put(uci, "sdx75theme.season.mode=on\n");
    season_sync(); check(season_mode() == SEASON_OFF, "uci is not run while the file is the same");
    put(conf, "config season 'season'\n\toption mode 'on'\n");
    season_sync(); check(season_mode() == SEASON_ON && season_changed(), "on");
    put(uci, "sdx75theme.season.mode=sometimes\n"); put(conf, "config season 'season'\n\toption mode 'sometimes'\n");
    season_sync(); check(season_mode() == SEASON_ON, "an unknown value: on");
    put(uci, "sdx75theme.season.mode=off\n"); put(conf, "config season 'season'\n\toption mode 'off'\n\n");
    season_sync(); check(season_mode() == SEASON_OFF, "off stays off");
    put(uci, "sdx75theme.season.mode=auto\n"); put(conf, "config season 'season'\n\toption mode 'auto'\n");
    season_sync(); check(season_mode() == SEASON_ON, "auto, from an earlier version: on");
    put(uci, "sdx75theme.season.mode=off\n"); put(conf, "config season 'season'\n\toption mode 'off'\n\n\n"); season_sync();
    put(uci, "sdx75theme.season.mode=\n"); put(conf, "config season 'season'\n");
    season_sync(); check(season_mode() == SEASON_ON, "empty: on");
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
        /* the date does not matter, nor a clock that is not set */
        static const int when[][3] = { { 1970, 1, 1 }, { 2000, 2, 29 }, { 2026, 7, 1 }, { 2026, 12, 27 }, { 2027, 3, 1 }, { 2037, 12, 31 } };
        for (size_t i = 0; i < sizeof when / sizeof when[0]; i++) {
            g_fake = i ? day(when[i][0], when[i][1], when[i][2], 12, 0) : 20;
            snprintf(msg, sizeof msg, "home on %d-%02d-%02d", when[i][0], when[i][1], when[i][2]);
            ornament(&D, g_pages[0], msg, 6000);
        }
        g_fake = day(2026, 12, 25, 12, 0);
        for (int i = 1; i < g_npages; i++) {
            g_segdrag = strstr(g_pages[i], "system") ? SEG_SEASON : 0;     /* its own segments would differ */
            g_cur = i; snprintf(msg, sizeof msg, "%.70s", strrchr(g_pages[i], '/'));
            ornament(&D, g_pages[i], msg, 250);
        }
        g_segdrag = 0;
        g_cur = 0;
        plain_pages(&D);
        if (!pass) { snow_tests(&D); week_tests(&D); }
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
        check(html_view_rect("#seasonseg", &x, &y, &w, &h) && w >= 270 && h >= 36, "two segments");
        g_scroll = y - 240; if (g_scroll > g_page_h - 480) g_scroll = g_page_h - 480;
        render(&D, g_pages[i]);
        html_view_rect("#seasonseg", &x, &y, &w, &h);
        for (int m = 0; m < NSEASON_MODES; m++) {
            char want[24]; snprintf(want, sizeof want, "act:season:%d", m);
            check(!strcmp(tap_action(x + w * (2 * m + 1) / 4, y + h / 2), want), "each answers its tap");
        }
        {   /* it takes a drag like the rows of auto-off and refresh */
            int which = 0, n = 0, bx, by, bw, bh;
            check(seg_arm_at(x + 3, y + h / 2, &which, &n, &bx, &by, &bw, &bh) && which == SEG_SEASON && n == NSEASON_MODES &&
                  bx == x && bw == w, "a finger on it arms it, two cells");
            check(!seg_arm_at(x + 3, y - 12, &which, &n, &bx, &by, &bw, &bh), "not above it");
            g_segdrag = SEG_SEASON;
            check(!strstr(season_card_html(), "seg-on"), "no cell lit under the box while it is dragged");
            g_segdrag = 0;
            check(strstr(season_card_html(), "seg-on") != NULL, "and lit again after");
        }
        g_scroll = 0;
    }

    /* New Year animation: full cycle on home, locked preview, main page & subpage, zero occlusion,
     * untouched plain pages, and pause when dimmed/asleep or off */
#if SEASON_THEME == SEASON_NEWYEAR
    {
        int anim_diff = 0, bad_box = 0, bad_ring = 0, bad_bar = 0, bad_hat = 0, bad_plain = 0;
        int x0 = 0, y0 = 0, w0 = 0, h0 = 0, nb;
        char amsg[200];

        /* 1. Home page full 36-step cycle */
        g_cur = 0; g_lock_state = 0; g_season_anim_step = 0; g_season_anim_at = 0;
        season_set(SEASON_OFF); draw(&D, g_pages[0], g_ref);
        season_set(SEASON_ON);  draw(&D, g_pages[0], g_on);
        check(season_anim_active(), "anim active on home");
        check(!season_anim_tick(1000, 0) && !season_anim_tick(2000, 0) && g_season_anim_step == 0, "anim paused when dimmed/asleep");
        check(!season_anim_tick(3000, 1) && g_season_anim_step == 0, "anim arms on first awake call");
        check(!season_anim_tick(3050, 1) && g_season_anim_step == 0, "anim waits for SEASON_ANIM_MS");
        check(season_anim_tick(3000 + SEASON_ANIM_MS, 1) && g_season_anim_step == 1, "anim ticks at SEASON_ANIM_MS");
        check(!season_anim_tick(4000, 0) && g_season_anim_step == 1, "anim pauses again when sleeping");

        html_view_rect("#home-ring", &x0, &y0, &w0, &h0);
        nb = html_view_boxes(g_bx, 900);
        float cx = (float)x0 + w0 / 2.f, cy = (float)y0 + h0 / 2.f;
        uint16_t prev[N];
        memcpy(prev, g_on, sizeof prev);
        for (uint32_t st = 1; st <= SEASON_ANIM_CYCLE; st++) {
            g_season_anim_step = st;
            render(&D, g_pages[0]);
            if (differ(D.fb, prev) > 0) anim_diff++;
            memcpy(prev, D.fb, sizeof prev);
            int hat_px = 0;
            for (int i = 0; i < N; i++) {
                if (D.fb[i] == g_ref[i]) continue;
                int px = i % 320, py = i / 320;
                if (py < 28) bad_bar++;
                for (int k = 0; k < nb; k++)
                    if (g_bx[k].kind != HV_CARD && box_dist(&g_bx[k], px, py) <= 0.f) { bad_box++; break; }
                float dx = (float)px + .5f - cx, dy = (float)py + .5f - cy, r = sqrtf(dx * dx + dy * dy), deg = atan2f(dx, -dy) * 57.29578f;
                if (r < 128.f || (r < 133.4f && (deg > -24.f || deg < -50.f))) bad_ring++;
                else if (py < 90 && px < 100) hat_px++;
            }
            if (hat_px <= 1000) bad_hat++;
        }
        snprintf(amsg, sizeof amsg, "home anim (%d/%u moving frames): 0 box (%d), 0 ring (%d), 0 bar (%d), hat ok (%d)",
                 anim_diff, (unsigned)SEASON_ANIM_CYCLE, bad_box, bad_ring, bad_bar, bad_hat);
        check(anim_diff >= 16 && !bad_box && !bad_ring && !bad_bar && !bad_hat, amsg);
        printf("     %s\n", amsg);

        /* 2. Locked preview animates cleanly without touching unlock pill */
        g_lock_state = 1; g_season_anim_step = 0;
        season_set(SEASON_OFF); draw(&D, g_pages[0], g_ref);
        season_set(SEASON_ON);  draw(&D, g_pages[0], g_on);
        int lock_bad = 0, lock_diff = 0;
        for (uint32_t st = 1; st <= 12; st += 3) {
            g_season_anim_step = st;
            render(&D, g_pages[0]);
            if (differ(D.fb, g_on) > 0) lock_diff++;
            for (int i = 0; i < N; i++) {
                if (D.fb[i] == g_ref[i]) continue;
                int px = i % 320, py = i / 320;
                if (py < 28 || (py >= 440 && py < 472 && px >= 94 && px < 226)) lock_bad++;
            }
        }
        g_lock_state = 0;
        check(lock_diff >= 2 && !lock_bad, "locked preview animates cleanly without touching unlock pill or status bar");

        /* 3. Plain pages remain 100% untouched even while anim step > 0 */
        g_season_anim_step = 9;
        {
            char pp[300];
            for (int i = 0; i < 2; i++) {
                snprintf(pp, sizeof pp, "%s/%s", UI_DIR, i ? "menu.html" : "lockscreen.html");
                g_lock_state = i ? 0 : 3;
                season_set(SEASON_OFF); draw(&D, pp, g_ref);
                season_set(SEASON_ON);  draw(&D, pp, g_on);
                if (differ(g_ref, g_on) || season_anim_active()) bad_plain++;
            }
            g_lock_state = 0;
            static const char *const psubs[] = { "speedtest.html", "cell.html", "wifiqr.html" };
            for (size_t i = 0; i < sizeof psubs / sizeof psubs[0]; i++) {
                if (!subpage_open(psubs[i])) continue;
                season_set(SEASON_OFF); draw(&D, active_page_path(), g_ref);
                season_set(SEASON_ON);  draw(&D, active_page_path(), g_on);
                if (differ(g_ref, g_on) || season_anim_active()) bad_plain++;
                subpage_close();
            }
        }
        check(!bad_plain, "plain pages remain pixel-identical and inactive during animation");

        /* 4. Per-frame animation CPU cost (swaying lantern + twinkle glints) */
        {
            struct timespec ta, tb;
            g_cur = 0; g_season_anim_step = 0;
            season_set(SEASON_ON); draw(&D, g_pages[0], g_on);
            clock_gettime(CLOCK_MONOTONIC, &ta);
            for (int i = 0; i < 2000; i++) {
                g_season_anim_step = (uint32_t)(i % SEASON_ANIM_CYCLE) + 1;
                season_ring(160, 174);
                season_anim_draw();
            }
            clock_gettime(CLOCK_MONOTONIC, &tb);
            double us = ((tb.tv_sec - ta.tv_sec) * 1e6 + (tb.tv_nsec - ta.tv_nsec) / 1e3) / 2000.0;
            printf("     anim frame cost (lantern sway + %d sparkles): %.1f us/frame\n", g_sanim_n, us);
            check(us < 200.0, "per-frame animation CPU cost < 200 us");
        }
        g_season_anim_step = 0; g_season_anim_at = 0;
    }
#endif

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
