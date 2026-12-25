/*
 * season.h - holiday decorations, still ones: a hat, holly and pine on the home ring, firs in the lower corners of the
 * main pages, a holly sprig in the title row of the subpages, and a few snowflakes on the upper right corner of every
 * glass card.  Nothing on the PIN pad, keyboards, QR code, speed test, factory reset, power menu and signalling page.
 *
 * The setting is UCI sdx75theme.season (section type season), option mode = auto (also when missing) | on | off, shared
 * with the web interface.  auto shows them on the days of k_season; on shows them always; off never.
 *
 * Nothing moves, there is no timer and no frame is sent for it.  All but the hat are painted once, after the page's own
 * HTML and into the same picture: they are cached, scrolled and swiped with it.  They keep clear of every text and control
 * of the page (html_view_boxes), so no text changes, nor its colour; taps go to the page as before.
 * Off (or on any other day) nothing is drawn and the frame is the same to the pixel.
 *
 * Included by htmlmain.c only, after file_mtime_ns() and the html_view_* declarations.  Its hooks there:
 *   season_sync()        aux_collect(): reads the setting when the file changed, writes a tap (worker thread)
 *   season_changed()     main loop: 1 once when the setting read is another one -> draw
 *   season_set(mode)     the action act:season:<0..2>, and a drag let go (SEG_SEASON); then aux_kick()
 *   season_stamp()       render(): another value than for the page kept -> paint it anew
 *   season_next(path..)  before each html_view_render_*() of a page: which one it is
 *   season_ring(cx, cy)  draw_dials(), after the battery ring: the hat
 *   season_seg_html()    the token SEASONSEG; #seasonseg is SEG_SEASON for seg_arm_at()
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef DEVUI_SEASON_H
#define DEVUI_SEASON_H

#include "season_art.h"

/* ---- which holiday ---- */
enum { SEASON_AUTO = 0, SEASON_ON, SEASON_OFF, NSEASON_MODES };
enum { SEASON_ART_NONE = 0, SEASON_ART_XMAS };

/* First to last day, both included, by the local date; year 0 = every year.  A holiday of the lunar calendar takes a
 * line per year ({ 2027, 2, 5, 2, 12, ... }).  "on" outside all of them shows the first line. */
static const struct { short year; signed char m0, d0, m1, d1, art; } k_season[] = {
    { 0, 12, 20, 12, 26, SEASON_ART_XMAS },
};

static int season_art_on(int mode, const struct tm *t)
{
    int day = (t->tm_mon + 1) * 100 + t->tm_mday, year = t->tm_year + 1900;
    if (mode != SEASON_AUTO && mode != SEASON_ON) return SEASON_ART_NONE;
    if (year >= 2024)                                   /* earlier: the clock is not set yet */
        for (size_t i = 0; i < sizeof k_season / sizeof k_season[0]; i++)
            if ((!k_season[i].year || k_season[i].year == year) &&
                day >= k_season[i].m0 * 100 + k_season[i].d0 && day <= k_season[i].m1 * 100 + k_season[i].d1)
                return k_season[i].art;
    return mode == SEASON_ON ? k_season[0].art : SEASON_ART_NONE;
}

/* ---- the setting ----
 * All UCI work is done by the aux worker, in order: a tap is written first, and the file is read only when it is
 * another one than last time (one stat per sample, no process), so a change on the web page shows within a sample. */
static const char *const k_season_mode[NSEASON_MODES] = { "auto", "on", "off" };
static pthread_mutex_t g_season_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_season_mode = -1;      /* -1: not read yet, nothing is drawn (no flash of it when it is off) */
static int g_season_want = -1;      /* a tap to be written */
static int g_season_dirty;

static int season_mode(void)
{
    pthread_mutex_lock(&g_season_mu);
    int m = g_season_mode;
    pthread_mutex_unlock(&g_season_mu);
    return m;
}

static void season_set(int mode)
{
    if (mode < 0 || mode >= NSEASON_MODES) return;
    pthread_mutex_lock(&g_season_mu);
    g_season_mode = g_season_want = mode;
    pthread_mutex_unlock(&g_season_mu);
}

static int season_changed(void)
{
    pthread_mutex_lock(&g_season_mu);
    int d = g_season_dirty;
    g_season_dirty = 0;
    pthread_mutex_unlock(&g_season_mu);
    return d;
}

#define SEASON_CONF "/etc/config/sdx75theme"     /* DEVUI_SEASON_CONF names another one (tests) */
static void season_stat(const char *conf, long long id[3])
{
    struct stat st;
    id[0] = id[1] = id[2] = -1;
    if (stat(conf, &st) != 0) return;
    id[0] = file_mtime_ns(conf);
    id[1] = (long long)st.st_size;
    id[2] = (long long)st.st_ino;
}

static void season_sync(void)
{
    static long long last[3] = { -2, -2, -2 };
    static int saved = -1;                               /* what the file says, as far as known */
    long long now[3];
    const char *conf = getenv("DEVUI_SEASON_CONF");
    char cmd[640], v[16] = "";
    int want, mode = SEASON_AUTO;

    if (!conf || !conf[0]) conf = SEASON_CONF;
    pthread_mutex_lock(&g_season_mu);
    want = g_season_want;
    g_season_want = -1;
    pthread_mutex_unlock(&g_season_mu);
    season_stat(conf, now);
    if (want >= 0) {
        if (want == saved && !memcmp(now, last, sizeof now)) return;   /* it says so already: no write */
        /* uci sets nothing in a file that is not there; one that cannot be made or written: the choice holds until
         * the program ends */
        snprintf(cmd, sizeof cmd,
                 "(f=\"${DEVUI_SEASON_CONF:-" SEASON_CONF "}\"; u=\"${DEVUI_UCI:-uci}\"; [ -e \"$f\" ] || : > \"$f\";"
                 " { \"$u\" -q set sdx75theme.season=season && \"$u\" -q set sdx75theme.season.mode=%s &&"
                 " \"$u\" -q commit sdx75theme; } || { \"$u\" -q revert sdx75theme.season; false; }) >/dev/null 2>&1", k_season_mode[want]);
        saved = system(cmd) == 0 ? want : -1;
        if (saved < 0) fprintf(stderr, "season: the setting is not saved\n");
        season_stat(conf, last);                         /* our own write */
        return;
    }
    if (!memcmp(now, last, sizeof now)) return;
    memcpy(last, now, sizeof last);
    if (now[0] != -1) {
        FILE *fp = popen("\"${DEVUI_UCI:-uci}\" -q get sdx75theme.season.mode 2>/dev/null", "r");
        if (fp) {
            if (fgets(v, sizeof v, fp)) v[strcspn(v, "\r\n")] = 0;
            pclose(fp);
        }
        for (int i = 0; i < NSEASON_MODES; i++) if (!strcmp(v, k_season_mode[i])) mode = i;
    }
    saved = mode;
    pthread_mutex_lock(&g_season_mu);
    if (g_season_want < 0 && mode != g_season_mode) {    /* a tap meanwhile wins */
        g_season_mode = mode;
        g_season_dirty = 1;
    }
    pthread_mutex_unlock(&g_season_mu);
}

/* The setting's segments on the system page; dragged like the other rows there. */
enum { SEG_SEASON = 4 };             /* which control: 1-3 and SEG_ST_SRC (5) up are taken */
static int g_segdrag;                /* (defined with the gestures) the one being dragged: the native box is its highlight */
static const char *season_seg_html(void)
{
    static const char *const lab[NSEASON_MODES] = { "自动", "开", "关" };
    static char s[360];
    int m = season_mode(), o;
    if (m < 0) m = SEASON_AUTO;
    if (g_segdrag == SEG_SEASON) m = -1;
    o = snprintf(s, sizeof s, "<div id='seasonseg' class='seg seg3'>");
    for (int i = 0; i < NSEASON_MODES; i++)
        o += snprintf(s + o, sizeof s - o, "<a href='act:season:%d' class='segc%s'>%s</a>", i, i == m ? " seg-on" : "", lab[i]);
    snprintf(s + o, sizeof s - o, "</div>");
    return s;
}

/* ---- drawing ---- */
struct hv_box { int16_t x, y, w, h; uint8_t kind, rad; uint32_t key; };     /* html_view.cpp */
enum { HV_TEXT, HV_CONTROL, HV_CARD, HV_TOAST };
extern int  html_view_boxes(struct hv_box *o, int max);
extern void html_view_set_after_page(void (*fn)(int));
extern int  html_view_scroll(void);

/* 0: nothing is to be drawn; else the day, which is also what the snowflakes are strewn by: a page looks the same all
 * day, and another way the next one */
static int season_stamp(void)
{
    time_t now = time(NULL);
    struct tm t;
    int mode = season_mode();
    if ((mode != SEASON_AUTO && mode != SEASON_ON) || !localtime_r(&now, &t)) return 0;
    if (season_art_on(mode, &t) != SEASON_ART_XMAS) return 0;
    return (t.tm_year + 1900) * 400 + t.tm_yday;
}

/* the boxes of the page being painted */
static struct hv_box g_sbox[640];
static int g_sboxes;

/* one pixel; a toast lies over all of it */
static void season_px(int x, int y, int r, int g, int b, int a)
{
    for (int i = g_sboxes - 1; i >= 0 && i >= g_sboxes - 12; i--) {
        const struct hv_box *q = &g_sbox[i];
        if (q->kind != HV_TOAST || x < q->x || y < q->y || x >= q->x + q->w || y >= q->y + q->h) continue;
        int rd = q->rad, dx = x < q->x + rd ? q->x + rd - x : x - (q->x + q->w - 1 - rd), dy = y < q->y + rd ? q->y + rd - y : y - (q->y + q->h - 1 - rd);
        if (dx <= 0 || dy <= 0 || dx * dx + dy * dy <= rd * rd) return;
    }
    html_view_fill_rect(x, y, 1, 1, r, g, b, a);
}

static int box_hits(const struct hv_box *q, int x, int y, int w, int h, int m)
{
    return x < q->x + q->w + m && x + w > q->x - m && y < q->y + q->h + m && y + h > q->y - m;
}

/* A picture with its corner at (x, y), unless a text or a control (or, cards: a card) is where it paints: then none of it. */
static int season_put(const spic *p, int x, int y, int cards)
{
    if (!p->px) return 0;
    for (int i = 0; i < g_sboxes; i++) {
        const struct hv_box *q = &g_sbox[i];
        if (q->kind == HV_TOAST || (q->kind == HV_CARD && !cards) || !box_hits(q, x, y, p->w, p->h, 1)) continue;
        for (int yy = 0; yy < p->h; yy++)
            for (int xx = 0; xx < p->w; xx++)
                if (p->px[yy * p->w + xx][3] > 24 && box_hits(q, x + xx, y + yy, 1, 1, 1)) return 0;
    }
    for (int yy = 0; yy < p->h; yy++)
        for (int xx = 0; xx < p->w; xx++) {
            const uint8_t *q = p->px[yy * p->w + xx];
            if (q[3]) season_px(x + xx, y + yy, q[0], q[1], q[2], q[3]);
        }
    return 1;
}

/* ---- the pictures, each made when it is first shown ---- */
enum { SP_HAT, SP_SPRAY, SP_SPRAY2, SP_HOME_L, SP_HOME_R, SP_LOCK_L, SP_LOCK_R, SP_PAGE_L, SP_PAGE_R, SP_TITLE, NSP };
static spic g_spic[NSP];

/* holly and pine behind the ring's edge: in the picture the ring's centre is at o */
static void spray_make(spic *out, int w, int h, spt o, float deg, float s, int small)
{
    scan c;
    if (!art_begin(&c, w, h)) return;
#define R(U, V) ring_at(o, deg, (U) * s, (V) * s)
#define ON(D, V) ring_on(o, deg + (D) * s, (V) * s)
    if (!small) {
        art_sprig(&c, ON(3, 2), ON(14, 6), ON(25, 5), 11.f * s, 11);
        art_sprig(&c, ON(-3, 2), ON(-14, 6), ON(-25, 5), 11.f * s, 23);
        art_sprig(&c, ON(2, 4), ON(8, 13), ON(14, 19), 9.f * s, 5);
        art_sprig(&c, ON(-2, 4), ON(-8, 13), ON(-14, 19), 9.f * s, 8);
    } else {
        art_sprig(&c, ON(2, 2), ON(9, 6), ON(17, 5), 10.f * s, 31);
        art_sprig(&c, ON(-2, 2), ON(-9, 6), ON(-17, 5), 10.f * s, 47);
    }
    spt b = R(0, 5), l = R(-24, 13), r = R(24, 13), u = R(1, 27);
#define DIR(P) (atan2f((P).y - b.y, (P).x - b.x) * 180.f / ART_PI)
    art_leaf(&c, b, DIR(l), 23.f * s, 6.4f * s);
    art_leaf(&c, b, DIR(r), 23.f * s, 6.4f * s);
    art_leaf(&c, b, DIR(u), 21.f * s, 6.2f * s);
    art_berry(&c, R(-4.6f, 6.2f), 3.9f * s);
    art_berry(&c, R(4.4f, 5.6f), 3.9f * s);
    art_berry(&c, R(.4f, 12.2f), 3.9f * s);
#undef DIR
#undef ON
#undef R
    art_end(&c, out, .32f);
    for (int y = 0; out->px && y < h; y++)                         /* the ring and what is in it stay free */
        for (int x = 0; x < w; x++) {
            float dx = (float)x + .5f - o.x, dy = (float)y + .5f - o.y, d = sqrtf(dx * dx + dy * dy) - (SEASON_RING + .8f);
            uint8_t *q = out->px[y * w + x];
            if (d < 1.f) q[3] = d <= 0.f ? 0 : (uint8_t)((float)q[3] * d);
        }
}

/* snow and firs, for a lower corner; mirrored: the right one */
struct sfir { float x, dy, h; int lamps; };
static void corner_make(spic *out, int w, int h, const float *snow, int nsnow, const struct sfir *f, int nf, uint32_t seed, int mirror)
{
    scan c;
    float hill[12];
    if (!art_begin(&c, w, h)) return;
    for (int i = 0; i < nsnow; i++) hill[i] = snow[mirror ? nsnow - 1 - i : i] ;
    art_snow(&c, 0, (float)w, hill, nsnow, .55f);
    for (int i = 0; i < nf; i++) art_fir(&c, mirror ? (float)w - f[i].x : f[i].x, (float)h - f[i].dy, f[i].h, seed + (uint32_t)i * 7u, f[i].lamps);
    for (int i = 0; i < nsnow; i++) hill[i] *= .62f;
    art_snow(&c, 0, (float)w, hill, nsnow, 1.f);
    art_end(&c, out, .26f);
}

#define SPRAY_W  116                /* where the ring's centre is in the pictures of the two sprays */
#define SPRAY_H  108
#define SPRAY_X  (-32)
#define SPRAY_Y  (-40)
#define SPRAY2_W 76
#define SPRAY2_H 72
#define SPRAY2_X 138
#define SPRAY2_Y (-58)
static const spic *season_pic(int which)
{
    static uint16_t made;
    spic *p = &g_spic[which];
    if (made >> which & 1) return p;
    made |= (uint16_t)(1u << which);
    static const float home[] = { 11, 13, 11, 8, 5, 2, 0 }, low[] = { 8, 9, 7, 4, 2, 0 };
    switch (which) {
    case SP_HAT:    hat_make(p); break;
    case SP_SPRAY:  spray_make(p, SPRAY_W, SPRAY_H, (spt){ SPRAY_X, SPRAY_Y }, 137.f, 1.f, 0); break;
    case SP_SPRAY2: spray_make(p, SPRAY2_W, SPRAY2_H, (spt){ SPRAY2_X, SPRAY2_Y }, 226.f, .84f, 1); break;
    case SP_HOME_L: corner_make(p, 104, 50, home, 7, (struct sfir[]){ { 53, 4, 28, 0 }, { 25, 5, 40, 7 } }, 2, 3, 0); break;
    case SP_HOME_R: corner_make(p, 104, 50, home, 7, (struct sfir[]){ { 21, 6, 31, 0 }, { 48, 4, 38, 6 } }, 2, 9, 1); break;
    case SP_LOCK_L: corner_make(p, 92, 50, home, 7, (struct sfir[]){ { 74, 3, 21, 0 }, { 52, 5, 30, 0 }, { 24, 5, 40, 7 } }, 3, 3, 0); break;
    case SP_LOCK_R: corner_make(p, 92, 50, home, 7, (struct sfir[]){ { 72, 3, 23, 0 }, { 18, 7, 31, 0 }, { 45, 4, 39, 7 } }, 3, 9, 1); break;
    case SP_PAGE_L: corner_make(p, 84, 40, low, 6, (struct sfir[]){ { 43, 3, 21, 0 }, { 20, 3, 32, 5 } }, 2, 4, 0); break;
    case SP_PAGE_R: corner_make(p, 84, 40, low, 6, (struct sfir[]){ { 24, 4, 27, 0 } }, 1, 6, 1); break;
    case SP_TITLE: {
        scan c;
        if (!art_begin(&c, 46, 32)) break;
        const spt b = { 23, 15 };
        art_sprig(&c, (spt){ 21, 16 }, (spt){ 13, 19 }, (spt){ 6, 24 }, 7.f, 3);
        art_sprig(&c, (spt){ 25, 16 }, (spt){ 33, 19 }, (spt){ 40, 24 }, 7.f, 14);
        art_leaf(&c, b, 196, 18, 5.4f);
        art_leaf(&c, b, -16, 18, 5.4f);
        art_berry(&c, (spt){ 19.6f, 15.6f }, 3.2f);
        art_berry(&c, (spt){ 26.6f, 15.6f }, 3.2f);
        art_berry(&c, (spt){ 23.2f, 20.6f }, 3.2f);
        art_end(&c, p, .30f);
        break; }
    }
    return p;
}

/* ---- snowflakes ----
 * Each card has its own few, strewn along its upper right corner by the card's name and the day; kept in px from that
 * corner, they go where the card goes.  One that a text or a control comes to touch moves once and never back, so
 * figures that change width do not make it jump. */
static const float k_flake_r[6] = { 2.8f, 3.6f, 4.6f, 5.8f, 7.2f, 9.f };
enum { NFLAKE_R = 6, NFLAKE_D = 6, FLAKE_TRY = 60, CARD_FLAKES = 4 };
static const sflake *season_flake(int size, int turn)
{
    static sflake f[NFLAKE_R][NFLAKE_D];
    sflake *q = &f[size][turn];
    if (!q->n) flake_make(q, k_flake_r[size], (float)turn * 10.f + 4.f);
    return q;
}

struct cflake { int8_t dx, dy, size; uint8_t turn, at; };       /* at: how many places were tried */
struct cardsnow { uint32_t key; struct cflake f[CARD_FLAKES]; };
static struct cardsnow g_csnow[80];
static int g_csnows, g_csnow_day;

static void flake_put(int cx, int cy, int size, int turn, int al)
{
    const sflake *f = season_flake(size, turn);
    const int n = f->n, h = n / 2;
    const int light = html_view_glass_ink(0xF2F6FAu) != 0xF2F6FAu;      /* a light pane: ice blue, no shadow */
    const unsigned hi = light ? 0x5F97CCu : 0xFFFFFFu, lo = light ? 0x3E73A8u : 0xC4DCF2u;
    for (int y = 0; y <= n; y++)
        for (int x = 0; x < n; x++) {
            int a = y < n ? f->a[y][x] : 0, up = y ? f->a[y - 1][x] : 0;
            if (!light && up > a) season_px(cx - h + x, cy - h + y, 6, 14, 28, (up - a) * al / 255 * 3 / 10);
            if (!a) continue;
            float t = (float)(x + 2 * y) / (float)(3 * n);
            season_px(cx - h + x, cy - h + y, (int)season_mix(hi, lo, 16, t), (int)season_mix(hi, lo, 8, t), (int)season_mix(hi, lo, 0, t), a * al / 255);
        }
}

/* is a flake there clear of all that is not to be touched?  m: px kept to texts and controls */
static int flake_free(const struct hv_box *card, int x, int y, float r, int m)
{
    int e = (int)ceilf(r), l = x - e, t = y - e, s = 2 * e + 1;
    if (l + s > 319 || (card && (l + s > card->x + card->w + 6 || t < card->y - 5 || t + s > card->y + (card->h < 72 ? card->h * 6 / 10 : 43)))) return 0;
    for (int i = 0; i < g_sboxes; i++) {
        const struct hv_box *q = &g_sbox[i];
        if (q == card || q->kind == HV_TOAST) continue;
        if (box_hits(q, l, t, s, s, q->kind == HV_CARD ? 1 : m)) return 0;
    }
    return 1;
}

static int flakes_apart(const struct cflake *a, const struct cflake *b)
{
    float dx = (float)(a->dx - b->dx), dy = (float)(a->dy - b->dy), r = k_flake_r[a->size] + k_flake_r[b->size] + 1.5f;
    return dx * dx + dy * dy >= r * r;
}

static void season_card(const struct hv_box *c, uint32_t key, int home)
{
    static const uint8_t first[2][CARD_FLAKES] = { { 4, 3, 1, 0 }, { 5, 3, 2, 1 } };
    static const uint8_t reach[CARD_FLAKES] = { 28, 42, 54, 64 };
    struct cardsnow *s = NULL;
    for (int i = 0; i < g_csnows && !s; i++) if (g_csnow[i].key == key) s = &g_csnow[i];
    if (!s) {
        if (g_csnows == (int)(sizeof g_csnow / sizeof g_csnow[0])) g_csnows = 0;
        s = &g_csnow[g_csnows++];
        memset(s, 0, sizeof *s);
        s->key = key;
        for (int k = 0; k < CARD_FLAKES; k++) s->f[k].size = -1;
    }
    uint32_t cs = key;
    const int n = (home ? 3 : 2) + (int)(art_rnd(&cs) % 2) - (c->h < 50 && !home), R = c->rad;
    for (int k = 0; k < n + (n < 2); k++) {
        struct cflake *f = &s->f[k];
        if (f->size >= 0 && flake_free(c, c->x + c->w + f->dx, c->y + f->dy, k_flake_r[f->size], 1)) goto draw;
        f->size = -1;
        while (f->at < FLAKE_TRY) {
            uint32_t q = key ^ (uint32_t)(k + 1) * 0x9E3779B9u ^ (uint32_t)(++f->at) * 0x85EBCA6Bu;
            struct cflake v = { .turn = (uint8_t)(art_rnd(&q) % NFLAKE_D), .at = f->at };
            int size = first[home][k] - (f->at - 1) / 14, d;
            float ey, u;
            if (size < 0) size = 0;
            u = art_rndf(&q, 0.f, 1.f);
            d = (int)(u * (float)(reach[k] + 4)) - 4;             /* from the right edge inwards; the top edge there, round the corner */
            ey = d < R ? (float)R - sqrtf((float)(R * R) - (float)((R - (d < 0 ? 0 : d)) * (R - (d < 0 ? 0 : d)))) : 0.f;
            v.dx = (int8_t)-d;
            v.dy = (int8_t)(ey + art_rndf(&q, -2.f, k ? 20.f : 9.f));
            v.size = (int8_t)size;
            if (!flake_free(c, c->x + c->w + v.dx, c->y + v.dy, k_flake_r[size], 2)) continue;
            int ok = 1;
            for (int j = 0; j < CARD_FLAKES && ok; j++) if (j != k && s->f[j].size >= 0) ok = flakes_apart(&v, &s->f[j]);
            if (!ok) continue;
            *f = v;
            break;
        }
        if (f->size < 0) continue;
draw:
        flake_put(c->x + c->w + f->dx, c->y + f->dy, f->size, f->turn, (home ? 242 : 222) - (f->size < 2 ? 36 : 0));
    }
}

/* ---- the page being painted ---- */
enum { SPAGE_NONE, SPAGE_HOME, SPAGE_MAIN, SPAGE_SUB };
static int g_season_kind, g_season_locked;
static uint32_t g_season_path;

/* path is painted next.  Only the pages named here are decorated: not the PIN pad, keyboards, the QR code, the speed test,
 * the factory reset, the power menu, the signalling page and pages of plugins. */
static void season_page(int page_h);
static void season_next(const char *path, int locked, int plain)
{
    static const char *const main_pages[] = { "01-signal.", "02-functions.", "03-link.", "05-charts.", "06-system." },
                      *const subs[] = { "control.html", "sms.html", "wifi.html", "lock.html", "glass.html", "mu5252.html" };
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    html_view_set_after_page(season_page);
    g_season_kind = SPAGE_NONE;
    g_season_locked = locked;
    if (plain) return;
    g_season_path = 2166136261u;
    for (const char *q = b; *q; q++) g_season_path = (g_season_path ^ (uint8_t)*q) * 16777619u;
    if (!strncmp(b, "00-home.", 8)) g_season_kind = SPAGE_HOME;
    for (size_t i = 0; i < sizeof main_pages / sizeof main_pages[0]; i++) if (!strncmp(b, main_pages[i], strlen(main_pages[i]))) g_season_kind = SPAGE_MAIN;
    if (strstr(path, "/subpages/"))
        for (size_t i = 0; i < sizeof subs / sizeof subs[0]; i++) if (!strcmp(b, subs[i])) g_season_kind = SPAGE_SUB;
}

static void season_page(int page_h)
{
    const int kind = g_season_kind, day = kind ? season_stamp() : 0;
    int x, y, w, h;
    g_season_kind = SPAGE_NONE;                                    /* a page painted by others: nothing */
    if (!day) return;
    if (day != g_csnow_day) { g_csnow_day = day; g_csnows = 0; }
    g_sboxes = html_view_boxes(g_sbox, (int)(sizeof g_sbox / sizeof g_sbox[0]));
    if (g_sboxes < 0) { g_sboxes = 0; return; }

    if (kind == SPAGE_HOME && html_view_rect("#home-ring", &x, &y, &w, &h)) {
        const int cx = x + w / 2, cy = y + h / 2;
        uint32_t q = (uint32_t)day * 2654435761u;
        season_put(season_pic(SP_SPRAY), cx - SPRAY_X, cy - SPRAY_Y, 1);
        if (g_season_locked) season_put(season_pic(SP_SPRAY2), cx - SPRAY2_X, cy - SPRAY2_Y, 1);
        static const float air[5][3] = { { 41, 25, 5 }, { 52, 17, 2 }, { 36, 13, 1 }, { -64, 17, 2 }, { -72, 11, 0 } };   /* in the air round the ring: angle, out, size */
        for (int i = 0; i < (g_season_locked ? 5 : 4); i++) {
            spt p = ring_on((spt){ (float)cx, (float)cy }, air[i][0] + art_rndf(&q, -3.f, 3.f), air[i][1] + art_rndf(&q, -2.f, 3.f));
            int px = (int)p.x, py = (int)p.y, turn = (int)(art_rnd(&q) % NFLAKE_D);
            if (px > 5 && py > 40 && flake_free(NULL, px, py, k_flake_r[(int)air[i][2]], 2)) flake_put(px, py, (int)air[i][2], turn, 225);
        }
    }
    if (kind != SPAGE_SUB) {                                       /* the lower corners, where the page ends */
        const int foot = (page_h < 480 ? 480 : page_h) - html_view_scroll();
        const spic *l = season_pic(kind == SPAGE_MAIN ? SP_PAGE_L : g_season_locked ? SP_LOCK_L : SP_HOME_L);
        const spic *r = season_pic(kind == SPAGE_MAIN ? SP_PAGE_R : g_season_locked ? SP_LOCK_R : SP_HOME_R);
        season_put(l, 0, foot - l->h, 1);
        season_put(r, 320 - r->w, foot - r->h, 1);
    } else if (html_view_rect(".subtop", &x, &y, &w, &h)) {
        const spic *p = season_pic(SP_TITLE);
        season_put(p, 312 - p->w, y + (h - p->h) / 2, 1);
    }
    for (int i = 0; i < g_sboxes; i++) {
        uint32_t key = g_season_path ^ g_sbox[i].key ^ (uint32_t)day * 2654435761u;
        if (g_sbox[i].kind != HV_CARD) continue;
        for (int j = 0; j < i; j++) if (g_sbox[j].kind == HV_CARD && g_sbox[j].key == g_sbox[i].key) key = key * 31u + 7u;    /* the next of that name */
        season_card(&g_sbox[i], key, kind == SPAGE_HOME);
    }
}

/* The hat on the home ring, whose centre on the screen is (cx, cy); clear of every text and of the battery arc, but for
 * the last 1-2 px of its edge (and a faint shadow) under the brim, where 87-92 % ends. */
static void season_ring(int cx, int cy)
{
    if (!season_stamp()) return;
    const spic *p = season_pic(SP_HAT);
    for (int y = 0; p->px && y < HAT_H; y++)
        for (int x = 0; x < HAT_W; x++) {
            const uint8_t *q = p->px[y * HAT_W + x];
            if (q[3]) html_view_fill_rect(cx - HAT_CX + x, cy - HAT_CY + y, 1, 1, q[0], q[1], q[2], q[3]);
        }
}

#endif
