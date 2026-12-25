/*
 * season.h - holiday decorations, still ones: a hat, holly and pine on the home ring, firs in the lower corners of the
 * main pages, a pine twig in the title row of the subpages, and a few snowflakes on the upper right corner of every
 * glass card.  Nothing on the PIN pad, keyboards, QR code, speed test, factory reset, power menu and signalling page.
 *
 * They belong to the release, not to the calendar: SEASON_THEME below is the one switch.  A release that has them shows
 * them whatever the date (or an unset clock) says; the next one built with SEASON_NONE has neither them nor the setting.
 *
 * The setting is UCI sdx75theme.season (section type season), option mode = on | off, shared with the web interface.
 * Missing, "auto" (an earlier value) and anything else are on.
 *
 * Nothing moves, there is no timer and no frame is sent for it.  All but the hat are painted once, after the page's own
 * HTML and into the same picture: they are cached, scrolled and swiped with it.  They keep clear of every text and control
 * of the page (html_view_boxes), so no text changes, nor its colour; taps go to the page as before.
 * Off nothing is drawn and the frame is the same to the pixel.
 *
 * Included by htmlmain.c only, after file_mtime_ns() and the html_view_* declarations.  Its hooks there:
 *   season_sync()        aux_collect(): reads the setting when the file changed, writes a tap (worker thread)
 *   season_changed()     main loop: 1 once when the setting read is another one -> draw
 *   season_set(mode)     the action act:season:<0..1>, and a drag let go (SEG_SEASON); then aux_kick()
 *   season_stamp()       render(): another value than for the page kept -> paint it anew
 *   season_next(path..)  before each html_view_render_*() of a page: which one it is
 *   season_ring(cx, cy)  draw_dials(), after the battery ring: the hat
 *   season_card_html()   the token SEASONCARD, the setting's card; its #seasonseg is SEG_SEASON for seg_arm_at()
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef DEVUI_SEASON_H
#define DEVUI_SEASON_H

#include "season_art.h"

/* ---- which decorations this release has ----
 * To take them out: SEASON_THEME = SEASON_NONE, nothing else.  Then nothing is drawn, the system page has no card for
 * them, and what sdx75theme.season says is neither read nor written. */
#define SEASON_NONE 0
#define SEASON_XMAS 1
#ifndef SEASON_THEME
#define SEASON_THEME SEASON_XMAS
#endif

enum { SEASON_ON = 0, SEASON_OFF, NSEASON_MODES };

/* ---- the setting ----
 * All UCI work is done by the aux worker, in order: a tap is written first, and the file is read only when it is
 * another one than last time (one stat per sample, no process), so a change on the web page shows within a sample. */
static const char *const k_season_mode[NSEASON_MODES] = { "on", "off" };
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
    if (SEASON_THEME == SEASON_NONE || mode < 0 || mode >= NSEASON_MODES) return;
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
    int want, mode = SEASON_ON;

    if (SEASON_THEME == SEASON_NONE) return;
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

/* The setting's card on the system page; its segments are dragged like the other rows there. */
enum { SEG_SEASON = 4 };             /* which control: 1-3 and SEG_ST_SRC (5) up are taken */
static int g_segdrag;                /* (defined with the gestures) the one being dragged: the native box is its highlight */
static const char *season_card_html(void)
{
    static const char *const lab[NSEASON_MODES] = { "开", "关" };
    static char s[420];
    int m = season_mode(), o;
    if (SEASON_THEME == SEASON_NONE) return "";
    if (m < 0) m = SEASON_ON;
    if (g_segdrag == SEG_SEASON) m = -1;
    o = snprintf(s, sizeof s, "<div class='card'><div class='title'>节日装饰</div><div id='seasonseg' class='seg seg2'>");
    for (int i = 0; i < NSEASON_MODES; i++)
        o += snprintf(s + o, sizeof s - (size_t)o, "<a href='act:season:%d' class='segc%s'>%s</a>", i, i == m ? " seg-on" : "", lab[i]);
    snprintf(s + o, sizeof s - (size_t)o, "</div></div>");
    return s;
}

/* ---- drawing ---- */
struct hv_box { int16_t x, y, w, h; uint8_t kind, rad; uint32_t key; };     /* html_view.cpp */
enum { HV_TEXT, HV_CONTROL, HV_CARD, HV_TOAST };
extern int  html_view_boxes(struct hv_box *o, int max);
extern void html_view_set_after_page(void (*fn)(int));
extern int  html_view_scroll(void);
extern int  html_view_luma(int x, int y, int w, int h);

/* 0: nothing is to be drawn; else the day (with an unset clock too), which the snowflakes are strewn by: a page looks the
 * same all day, and another way the next one */
static int season_stamp(void)
{
    time_t now = time(NULL);
    struct tm t;
    if (SEASON_THEME == SEASON_NONE || season_mode() != SEASON_ON) return 0;
    return localtime_r(&now, &t) && t.tm_year > 0 ? t.tm_year * 400 + t.tm_yday + 1 : 1;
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
enum { SP_HAT, SP_SPRAY, SP_SPRAY2, SP_HOME_L, SP_HOME_R, SP_LOCK_L, SP_LOCK_R, SP_PAGE_L, SP_PAGE_R, SP_WOOD_L, SP_WOOD_R, SP_TITLE, NSP };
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
    art_snow(&c, 0, (float)w, hill, nsnow, 0xB4C8DF, 0x96ACC8);      /* the slope behind, in the shade */
    for (int i = 0; i < nf; i++) art_fir(&c, mirror ? (float)w - f[i].x : f[i].x, (float)h - f[i].dy, f[i].h, seed + (uint32_t)i * 7u, f[i].lamps);
    for (int i = 0; i < nsnow; i++) hill[i] *= .62f;
    art_snow(&c, 0, (float)w, hill, nsnow, 0xFFFFFF, 0xA9C1D9);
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
    static const float home[] = { 11, 13, 11, 8, 5, 2, 0 }, low[] = { 8, 9, 7, 4, 2, 0 }, wood[] = { 15, 17, 15, 12, 8, 4, 0 };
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
    /* a page shorter than the screen has room for a small wood */
    case SP_WOOD_L: corner_make(p, 122, 76, wood, 7, (struct sfir[]){ { 98, 4, 24, 0 }, { 8, 12, 44, 0 }, { 71, 7, 41, 0 }, { 36, 8, 62, 7 } }, 4, 3, 0); break;
    case SP_WOOD_R: corner_make(p, 122, 76, wood, 7, (struct sfir[]){ { 93, 4, 29, 0 }, { 14, 11, 52, 6 }, { 65, 7, 47, 5 }, { 40, 7, 34, 0 } }, 4, 9, 1); break;
    case SP_TITLE: {                                               /* a frosted pine twig, quiet */
        scan c;
        if (!art_begin(&c, 46, 34)) break;
        art_sprig(&c, (spt){ 30, 9 }, (spt){ 23, 17 }, (spt){ 19, 26 }, 7.5f, 14);
        art_sprig(&c, (spt){ 42, 5 }, (spt){ 27, 9 }, (spt){ 8, 19 }, 9.f, 3);
        art_end(&c, p, .30f);
        for (int i = 0; p->px && i < 46 * 34; i++) p->px[i][3] = (uint8_t)(p->px[i][3] * 86 / 100);
        break; }
    }
    return p;
}

/* ---- snowflakes ----
 * Each card has a small drift on its upper right corner: a large flake lying on the corner's arc and one or two small ones
 * close by, by the card's name and the day; kept in px from that corner, they go where the card goes.  One that a text
 * or a control comes to touch moves once and never back, so figures that change width do not make it jump.  What finds no
 * room is left out, not made smaller. */
static const float k_flake_r[4] = { 4.6f, 5.8f, 7.2f, 9.f };
enum { NFLAKE_R = 4, NFLAKE_D = 6, FLAKE_TRY = 180, FLAKE_MORE = 250, CARD_FLAKES = 3, AIR_FLAKES = 5, DRIFT_W = 36, DRIFT_H = 24 };
static const sflake *season_flake(int size, int turn)
{
    static sflake f[NFLAKE_R][NFLAKE_D];
    sflake *q = &f[size][turn];
    if (!q->n) flake_make(q, k_flake_r[size], (float)turn * 10.f + 4.f);
    return q;
}

struct cflake { int8_t dx, dy, size; uint8_t turn, at; };       /* at: how many places were tried */
struct cardsnow { uint32_t key; struct cflake f[CARD_FLAKES]; uint8_t dark; };     /* dark: round the card, at that corner */
static struct cardsnow g_csnow[80];
static int g_csnows, g_csnow_day;

/* px from the middle of the pixel (x, y) to the box, its corners round; 0 in it */
static float box_dist(const struct hv_box *q, int x, int y)
{
    int m = q->w < q->h ? q->w / 2 : q->h / 2, r = q->rad < m ? q->rad : m;
    float px = (float)x + .5f, py = (float)y + .5f, l = (float)(q->x + r), t = (float)(q->y + r), e = (float)(q->x + q->w - r), b = (float)(q->y + q->h - r);
    float dx = px < l ? l - px : px > e ? px - e : 0.f, dy = py < t ? t - py : py > b ? py - b : 0.f;
    float d = sqrtf(dx * dx + dy * dy) - (float)r;
    return d > 0.f ? d : 0.f;
}

/* light: what it lies on is light, so ice blue instead of white; off: the same of what is off the card (c; NULL: in the
 * air).  There the ground may be of any colour, so a thin edge of the other tone goes round it. */
static void flake_put(const struct hv_box *c, int cx, int cy, int size, int turn, int al, int light, int off)
{
    const sflake *f = season_flake(size, turn);
    const int n = f->n, h = n / 2;
    const unsigned edge = off ? 0xFFFFFFu : 0x14305Au;
#define FA(X, Y) ((X) >= 0 && (Y) >= 0 && (X) < n && (Y) < n ? f->a[Y][X] : 0)
    for (int y = -1; y <= n; y++)
        for (int x = -1; x <= n; x++) {
            const int a = FA(x, y), px = cx - h + x, py = cy - h + y;
            const int out = !c || box_dist(c, px, py) > 0.f, lt = out ? off : light;
            const unsigned hi = lt ? 0x6A94C0u : 0xFFFFFFu, lo = lt ? 0x466F9Bu : 0xC4DCF2u;
            if (out) {
                int m = 0;
                for (int k = 0; k < 9; k++) { int v = FA(x - 1 + k % 3, y - 1 + k / 3); if (v > m) m = v; }
                if (m > a) season_px(px, py, (int)(edge >> 16), (int)(edge >> 8 & 255), (int)(edge & 255), (m - a) * al / 255 * (off ? 32 : 45) / 100);
            } else if (!lt && FA(x, y - 1) > a) season_px(px, py, 6, 14, 28, (FA(x, y - 1) - a) * al / 255 * 3 / 10);
            if (!a) continue;
            float t = (float)(x + 2 * y) / (float)(3 * n);
            season_px(px, py, (int)season_mix(hi, lo, 16, t), (int)season_mix(hi, lo, 8, t), (int)season_mix(hi, lo, 0, t), a * al / 255);
        }
#undef FA
}

/* Is a flake there clear of all that is not to be touched?  m: px kept to texts and controls; beside a line of text
 * (its middle at the line's height) FLAKE_BESIDE, or it would read as a mark of the text's. */
enum { FLAKE_BESIDE = 14 };
static int flake_free(const struct hv_box *card, int x, int y, float r, int m)
{
    const float fx = (float)x + .5f, fy = (float)y + .5f;
    if (fx + r > 319.f || fx - r < 1.f) return 0;
    if (card && (fx + r > (float)(card->x + card->w + 6) || fy - r < (float)(card->y - 6) || fy + r > (float)card->y + (card->h < 60 ? card->h * .6f : 36.f))) return 0;
    for (int i = 0; i < g_sboxes; i++) {
        const struct hv_box *q = &g_sbox[i];
        if (q == card || q->kind == HV_TOAST) continue;
        const float d = box_dist(q, x, y);
        const int bar = q->kind == HV_CONTROL && q->x <= 0 && q->w >= 320 && q->h <= 28;     /* the status bar's row, over the page */
        if (d < r + (q->kind == HV_CARD ? 1.f : bar ? 3.5f : (float)m)) return 0;
        if (q->kind == HV_TEXT && fy >= q->y && fy <= q->y + q->h && d < r + FLAKE_BESIDE) return 0;
    }
    return 1;
}

/* does flake v go with the first k of the drift?  Near the large one, apart from each, another size than each, no row of
 * three, and all of them in a small space */
static int drift_ok(const struct cardsnow *s, int k, const struct cflake *v)
{
    float r = k_flake_r[v->size], l = v->dx - r, t = v->dy - r, e = v->dx + r, b = v->dy + r;
    for (int j = 0; j < k; j++) {
        const struct cflake *o = &s->f[j];
        if (o->size < 0) continue;
        float dx = (float)(v->dx - o->dx), dy = (float)(v->dy - o->dy), ro = k_flake_r[o->size], d = sqrtf(dx * dx + dy * dy);
        if (d < r + ro + 1.f || o->size == v->size || (!j && (d < 12.f || d > 22.f))) return 0;
        if (o->dx - ro < l) l = o->dx - ro;
        if (o->dy - ro < t) t = o->dy - ro;
        if (o->dx + ro > e) e = o->dx + ro;
        if (o->dy + ro > b) b = o->dy + ro;
    }
    if (e - l > DRIFT_W || b - t > DRIFT_H) return 0;
    if (k == 2 && s->f[1].size >= 0) {                             /* how far the third is from the line through the others */
        float ax = (float)(s->f[1].dx - s->f[0].dx), ay = (float)(s->f[1].dy - s->f[0].dy);
        float c = ax * (float)(v->dy - s->f[0].dy) - ay * (float)(v->dx - s->f[0].dx);
        if (fabsf(c) < 7.f * sqrtf(ax * ax + ay * ay)) return 0;
    }
    return 1;
}

/* Is it dark round a card?  A little more or less light does not turn it over. */
static int card_dark(int was, int luma) { return luma < (was ? 124 : 104); }

static void season_card(const struct hv_box *c, uint32_t key, int home, int light)
{
    struct cardsnow *s = NULL;
    for (int i = 0; i < g_csnows && !s; i++) if (g_csnow[i].key == key) s = &g_csnow[i];
    if (!s) {
        if (g_csnows == (int)(sizeof g_csnow / sizeof g_csnow[0])) g_csnows = 0;
        s = &g_csnow[g_csnows++];
        memset(s, 0, sizeof *s);
        s->key = key;
        for (int k = 0; k < CARD_FLAKES; k++) s->f[k].size = -1;
    }
    /* a light pane may lie on a dark wallpaper: ice blue would be lost beside the pane, so they are white there */
    s->dark = (uint8_t)(light && card_dark(s->dark, html_view_luma(c->x + c->w - 34, c->y - 6, 40, 5)));
    uint32_t cs = key;
    const int n = 2 + (int)(art_rnd(&cs) % 5 < 3), lone = (int)(art_rnd(&cs) % 2);
    const float R = (float)(c->rad < c->h / 2 ? c->rad : c->h / 2);
    for (int k = 0; k < n; k++) {
        struct cflake *f = &s->f[k];
        if (f->size < 0 || !flake_free(c, c->x + c->w + f->dx, c->y + f->dy, k_flake_r[f->size], 5) || (k && !drift_ok(s, k, f))) {
            f->size = -1;
            while (f->at < (k ? FLAKE_TRY : FLAKE_MORE)) {       /* (without the large one the card has none) */
                const int size = !k ? 2 + home : n == 2 ? lone && f->at < FLAKE_TRY / 2 : 2 - k;
                uint32_t q = key ^ (uint32_t)(k + 1) * 0x9E3779B9u ^ (uint32_t)(++f->at) * 0x85EBCA6Bu;
                struct cflake v = { .turn = (uint8_t)(art_rnd(&q) % NFLAKE_D), .at = f->at, .size = (int8_t)size };
                float x, y;
                if (k) {                                           /* round the large one */
                    float a = art_rndf(&q, 0.f, 2.f * ART_PI), d = art_rndf(&q, 12.f, 22.f);
                    x = (float)s->f[0].dx + cosf(a) * d; y = (float)s->f[0].dy + sinf(a) * d;
                } else if (f->at <= FLAKE_TRY / 3) {               /* on the arc of the corner */
                    float a = art_rndf(&q, 12.f, 70.f) * ART_PI / 180.f, d = R + art_rndf(&q, -2.f, 3.f);
                    x = -R + sinf(a) * d; y = R - cosf(a) * d;
                } else if (f->at <= FLAKE_TRY * 5 / 6) {           /* beside a text at the right: farther out on the corner */
                    x = art_rndf(&q, -6.f, 0.f); y = art_rndf(&q, -1.f, 5.f);
                } else {                                           /* no room there: on the upper edge beside it */
                    x = -art_rndf(&q, 0.f, (float)DRIFT_W); y = art_rndf(&q, -2.f, 4.f);
                }
                v.dx = (int8_t)lroundf(x); v.dy = (int8_t)lroundf(y);
                if (!flake_free(c, c->x + c->w + v.dx, c->y + v.dy, k_flake_r[size], 5) || (k && !drift_ok(s, k, &v))) continue;
                *f = v;
                break;
            }
        }
        if (f->size < 0) { if (!k) return; continue; }             /* the small ones lie round the large one only */
        flake_put(c, c->x + c->w + f->dx, c->y + f->dy, f->size, f->turn, k ? 215 : 238, light, light && !s->dark);
    }
}

/* Is it light where the flakes in the air lie, at the ring's right (0) or left (1)?  One answer a side: they are of one
 * colour there.  A little more or less light (a live wallpaper) does not turn it over. */
static int air_light(int side, int luma)
{
    static uint8_t was[2];
    return was[side] = luma > (was[side] ? 148 : 172);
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
        /* in the air round the ring: angle, out, size */
        static const float air[5][3] = { { 41, 25, 3 }, { 50, 15, 1 }, { 32, 16, 0 }, { -64, 18, 1 }, { -73, 13, 0 } };
        const int n = AIR_FLAKES - !g_season_locked;
        int at[AIR_FLAKES][3], sum[2] = { 0, 0 }, cnt[2] = { 0, 0 }, light[2];
        for (int i = 0; i < n; i++) {
            float deg = air[i][0] + art_rndf(&q, -2.f, 2.f), out = air[i][1] + art_rndf(&q, -2.f, 2.f);
            spt p = ring_on((spt){ (float)cx, (float)cy }, deg, out);
            at[i][0] = (int)p.x; at[i][1] = (int)p.y; at[i][2] = (int)(art_rnd(&q) % NFLAKE_D);
            sum[deg < 0.f] += html_view_luma(at[i][0] - 8, at[i][1] - 8, 17, 17);
            cnt[deg < 0.f]++;
        }
        for (int k = 0; k < 2; k++) light[k] = air_light(k, sum[k] / cnt[k]);
        for (int i = 0; i < n; i++) {
            const int size = (int)air[i][2];
            if (at[i][1] > 40 && flake_free(NULL, at[i][0], at[i][1], k_flake_r[size], 5))
                flake_put(NULL, at[i][0], at[i][1], size, at[i][2], 235, 0, light[air[i][0] < 0.f]);
        }
    }
    if (kind != SPAGE_SUB) {                                       /* the lower corners, where the page ends */
        const int foot = (page_h < 480 ? 480 : page_h) - html_view_scroll();
        const int wood = kind == SPAGE_MAIN && page_h <= 480;
        const spic *l = season_pic(kind == SPAGE_MAIN ? SP_PAGE_L : g_season_locked ? SP_LOCK_L : SP_HOME_L);
        const spic *r = season_pic(kind == SPAGE_MAIN ? SP_PAGE_R : g_season_locked ? SP_LOCK_R : SP_HOME_R);
        const spic *wl = wood ? season_pic(SP_WOOD_L) : l, *wr = wood ? season_pic(SP_WOOD_R) : r;
        if (!season_put(wl, 0, foot - wl->h, 1) && wood) season_put(l, 0, foot - l->h, 1);
        if (!season_put(wr, 320 - wr->w, foot - wr->h, 1) && wood) season_put(r, 320 - r->w, foot - r->h, 1);
    } else if (html_view_rect(".subtop", &x, &y, &w, &h)) {
        const spic *p = season_pic(SP_TITLE);
        season_put(p, 312 - p->w, y + (h - p->h) / 2, 1);
    }
    const int light = html_view_glass_ink(0xF2F6FAu) != 0xF2F6FAu;     /* the panes are light ones */
    for (int i = 0; i < g_sboxes; i++) {
        uint32_t key = g_season_path ^ g_sbox[i].key ^ (uint32_t)day * 2654435761u;
        if (g_sbox[i].kind != HV_CARD) continue;
        for (int j = 0; j < i; j++) if (g_sbox[j].kind == HV_CARD && g_sbox[j].key == g_sbox[i].key) key = key * 31u + 7u;    /* the next of that name */
        season_card(&g_sbox[i], key, kind == SPAGE_HOME, light);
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
