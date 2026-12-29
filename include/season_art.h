/*
 * season_art.h - the shapes of the holiday decorations (season.h): Santa's hat, holly, pine sprigs, snowy firs and
 * snowflakes, all of them drawn here.  One set: lit from the top left, the same reds, greens and snow, soft shadow.
 *
 * A shape is worked out once from outlines into a small picture (colour and coverage; 1/8 px steps down and exact
 * across, smooth colour runs) and then only laid over the page.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef DEVUI_SEASON_ART_H
#define DEVUI_SEASON_ART_H

typedef struct { float x, y; } spt;
typedef struct { short w, h; uint8_t (*px)[4]; } spic;          /* r g b, coverage; px NULL: not made */
typedef struct { int w, h; float (*p)[4]; float *in; int mask; } scan;     /* premultiplied while it is worked out */
enum { MASK_NONE, MASK_ADD, MASK_IN };    /* in: ADD: what is painted is noted there; IN: painted only there and 1 px round it */

#define ART_PI 3.14159265f

static float season_mix(unsigned a, unsigned b, int shift, float t)
{
    float u = (float)(a >> shift & 255), v = (float)(b >> shift & 255);
    return u + (v - u) * t;
}

/* colour c0 at g0 running to c1 at g1, over what is there */
static void art_over(scan *c, int x, int y, unsigned c0, unsigned c1, spt g0, spt g1, float a)
{
    float gx = g1.x - g0.x, gy = g1.y - g0.y;
    float t = (((float)x + .5f - g0.x) * gx + ((float)y + .5f - g0.y) * gy) / (gx * gx + gy * gy);
    if (c->mask == MASK_ADD && c->in[y * c->w + x] < a) c->in[y * c->w + x] = a;
    if (c->mask == MASK_IN) {
        float m = 0.f;
        for (int yy = y ? y - 1 : 0; yy <= y + 1 && yy < c->h; yy++)
            for (int xx = x ? x - 1 : 0; xx <= x + 1 && xx < c->w; xx++) {
                float v = c->in[yy * c->w + xx] * (xx == x && yy == y ? 1.f : xx == x || yy == y ? .8f : .35f);
                if (v > m) m = v;
            }
        a *= m;
        if (a < .004f) return;
    }
    float *p = c->p[y * c->w + x], k = 1.f - a;
    t = t < 0.f ? 0.f : t > 1.f ? 1.f : t;
    for (int i = 0; i < 3; i++) p[i] = season_mix(c0, c1, 16 - 8 * i, t) * a + p[i] * k;
    p[3] = a + p[3] * k;
}

static void art_poly(scan *c, const spt *p, int n, unsigned c0, unsigned c1, spt g0, spt g1, float al)
{
    enum { SUB = 8, WMAX = 160 };
    float ymin = p[0].y, ymax = p[0].y;
    for (int i = 1; i < n; i++) { if (p[i].y < ymin) ymin = p[i].y; if (p[i].y > ymax) ymax = p[i].y; }
    int y0 = ymin < 0.f ? 0 : (int)ymin, y1 = ymax < 0.f ? 0 : (int)ymax + 1;
    if (y1 > c->h) y1 = c->h;
    if (c->w > WMAX) return;
    for (int y = y0; y < y1; y++) {
        float acc[WMAX] = { 0 };
        int any = 0;
        for (int s = 0; s < SUB; s++) {
            float py = (float)y + ((float)s + .5f) / SUB, xi[24];
            int k = 0;
            for (int i = 0, j = n - 1; i < n; j = i++)
                if ((p[i].y > py) != (p[j].y > py) && k < 24) {
                    float x = p[j].x + (py - p[j].y) * (p[i].x - p[j].x) / (p[i].y - p[j].y);
                    int m = k++;
                    for (; m > 0 && xi[m - 1] > x; m--) xi[m] = xi[m - 1];
                    xi[m] = x;
                }
            for (int m = 0; m + 1 < k; m += 2)
                for (int x = xi[m] < 0.f ? 0 : (int)xi[m]; x < c->w && (float)x < xi[m + 1]; x++) {
                    float l = xi[m] > (float)x ? xi[m] : (float)x, r = xi[m + 1] < (float)(x + 1) ? xi[m + 1] : (float)(x + 1);
                    if (r > l) { acc[x] += (r - l) / SUB; any = 1; }
                }
        }
        if (!any) continue;
        for (int x = 0; x < c->w; x++)
            if (acc[x] > 0.f) art_over(c, x, y, c0, c1, g0, g1, (acc[x] > 1.f ? 1.f : acc[x]) * al);
    }
}

/* a stroke from a to b, wa wide there and wb here */
static void art_stroke(scan *c, spt a, spt b, float wa, float wb, unsigned c0, unsigned c1, float al)
{
    float dx = b.x - a.x, dy = b.y - a.y, l = sqrtf(dx * dx + dy * dy);
    if (l < .01f) return;
    float nx = -dy / l * .5f, ny = dx / l * .5f;
    spt p[4] = { { a.x + nx * wa, a.y + ny * wa }, { b.x + nx * wb, b.y + ny * wb }, { b.x - nx * wb, b.y - ny * wb }, { a.x - nx * wa, a.y - ny * wa } };
    art_poly(c, p, 4, c0, c1, a, b, al);
}

static void art_disc(scan *c, spt o, float r, unsigned c0, unsigned c1, spt g0, spt g1, float al)
{
    spt p[48];
    for (int n = 0; n < 48; n++) {
        float a = (float)n / 48.f * 6.2831853f;
        p[n] = (spt){ o.x + r * cosf(a), o.y + r * sinf(a) };
    }
    art_poly(c, p, 48, c0, c1, g0, g1, al);
}

static int art_begin(scan *c, int w, int h)
{
    c->w = w; c->h = h; c->in = NULL; c->mask = MASK_NONE;
    c->p = calloc((size_t)w * (size_t)h, sizeof *c->p);
    return c->p != NULL;
}

/* The finished picture, with a faint soft shadow under all of it: the white parts keep an edge on a light wallpaper. */
static void art_end(scan *c, spic *o, float shadow)
{
    o->w = (short)c->w; o->h = (short)c->h;
    o->px = calloc((size_t)c->w * (size_t)c->h, sizeof *o->px);
    for (int y = 0; o->px && y < c->h; y++)
        for (int x = 0; x < c->w; x++) {
            const float *q = c->p[y * c->w + x];
            uint8_t *d = o->px[y * c->w + x];
            float sh = 0.f, k = 1.f - q[3], a;
            for (int j = -2; j <= 2; j++)
                for (int i = -2; i <= 2; i++) {
                    int xx = x + i, yy = y - 1 + j;
                    if (xx >= 0 && yy >= 0 && xx < c->w && yy < c->h) sh += c->p[yy * c->w + xx][3] * (float)((3 - abs(i)) * (3 - abs(j)));
                }
            sh = sh / 81.f * shadow * k;
            a = q[3] + sh;
            if (a < .004f) continue;
            for (int i = 0; i < 3; i++) d[i] = (uint8_t)((q[i] + 12.f * sh) / a + .5f);
            d[3] = (uint8_t)(a * 255.f + .5f);
        }
    free(c->p);
    c->p = NULL;
}

/* a small repeatable run of numbers */
static uint32_t art_rnd(uint32_t *s)
{
    uint32_t z = *s += 0x9E3779B9u;
    z = (z ^ z >> 16) * 0x85EBCA6Bu;
    z = (z ^ z >> 13) * 0xC2B2AE35u;
    return z ^ z >> 16;
}
static float art_rndf(uint32_t *s, float a, float b) { return a + (b - a) * (float)(art_rnd(s) >> 8) / 16777216.f; }

/* ---- places on the home ring ----
 * u px along the ring from the angle deg (clockwise from the top), v px out from its edge; o is the ring's centre. */
#define SEASON_RING 133.f           /* outer edge of the home ring */
static spt ring_at(spt o, float deg, float u, float v)
{
    const float a = deg * ART_PI / 180.f, r = SEASON_RING + v;
    return (spt){ o.x + sinf(a) * r + cosf(a) * u, o.y - cosf(a) * r + sinf(a) * u };
}
static spt ring_on(spt o, float deg, float v)
{
    const float a = deg * ART_PI / 180.f, r = SEASON_RING + v;
    return (spt){ o.x + sinf(a) * r, o.y - cosf(a) * r };
}

/* ---- the hat ----
 * It stands on the ring's upper left shoulder.  In the picture the ring's centre is at (HAT_CX, HAT_CY). */
#define HAT_W   62
#define HAT_H   53
#define HAT_DEG (-37.f)
#define HAT_S   .95f
#define HAT_CX  122
#define HAT_CY  140
static const spt k_hat_o = { HAT_CX, HAT_CY };
static spt hat_at(float u, float v) { return ring_at(k_hat_o, HAT_DEG, u * HAT_S, v * HAT_S); }
static spt hat_ring(float deg, float v) { return ring_on(k_hat_o, HAT_DEG + deg, v * HAT_S); }

/* a closed outline of cubic curves: the start, then three points a curve, in (u, v) */
static int hat_path(spt *o, const float (*c)[2], int curves)
{
    int n = 0;
    o[n++] = hat_at(c[0][0], c[0][1]);
    for (int k = 0; k < curves; k++, c += 3)
        for (int i = 1; i <= 12; i++) {
            float t = (float)i / 12.f, s = 1.f - t, w[4] = { s * s * s, 3 * s * s * t, 3 * s * t * t, t * t * t }, u = 0, v = 0;
            for (int j = 0; j < 4; j++) { u += w[j] * c[j][0]; v += w[j] * c[j][1]; }
            o[n++] = hat_at(u, v);
        }
    return n;
}

static void hat_make(spic *out)
{
    static const float body[][2] = {
        { -17, 4 }, { -17, 11 }, { -16, 18 }, { -13, 25 }, { -18, 27 }, { -23, 22 }, { -26, 14 }, { -28, 13 }, { -31, 14 }, { -32, 16 },
        { -31, 30 }, { -20, 42 }, { -4, 41 }, { 10, 39 }, { 17, 20 }, { 17, 4 } };
    static const float side[][2] = { { -13, 25 }, { -14, 19 }, { -16, 13 }, { -16, 6 }, { -11, 12 }, { -9, 19 }, { -13, 25 } };
    static const float fold[][2] = { { -13, 25 }, { -9, 27 }, { -4, 27 }, { 1, 24 }, { -4, 25 }, { -9, 24 }, { -13, 25 } };
    const float half = 21.5f * HAT_S / SEASON_RING * 57.29578f;   /* the brim's half length, degrees of the ring */
    spt p[80], o;
    scan c;
    int n;

    if (!art_begin(&c, HAT_W, HAT_H)) return;
    n = hat_path(p, body, 5);
    art_poly(&c, p, n, 0xF0484B, 0xB3151E, hat_at(-16, 38), hat_at(18, 8), 1.f);
    n = hat_path(p, fold, 2);
    art_poly(&c, p, n, 0x8E0F18, 0xB3151E, hat_at(-13, 25), hat_at(1, 24), .7f);
    n = hat_path(p, side, 2);
    art_poly(&c, p, n, 0x8E0F18, 0xD12F36, hat_at(-16, 15), hat_at(-9, 15), .55f);
    o = hat_at(-29.5f, 11.5f);                                    /* the pompom */
    art_disc(&c, o, 6.f, 0xFFFFFF, 0xB4C4D7, (spt){ o.x - 3.f, o.y - 4.5f }, (spt){ o.x + 4.5f, o.y + 6.5f }, 1.f);
    /* the brim follows the ring, its outline a little uneven: fur */
    n = 0;
    for (int i = 0; i <= 28; i++) {
        float t = (float)i / 28.f, e = i == 0 || i == 28 ? 0.f : powf(sinf(t * 3.14159265f), .35f);
        p[n++] = hat_ring(half * (2.f * t - 1.f), 3.8f + 5.2f * e + .55f * sinf((float)i * 1.9f));
    }
    for (int i = 28; i >= 0; i--) {
        float t = (float)i / 28.f, e = i == 0 || i == 28 ? 0.f : powf(sinf(t * 3.14159265f), .35f);
        p[n++] = hat_ring(half * (2.f * t - 1.f), 3.6f - 5.f * e + .45f * sinf((float)i * 2.3f));
    }
    art_poly(&c, p, n, 0xFFFFFF, 0xBCCBDC, hat_at(-3, 9), hat_at(1, -2.5f), 1.f);
    art_end(&c, out, .30f);
}

/* ---- evergreens ---- */

/* A pine sprig: a bent twig from a over b to t, its needles leaning forward, shorter to the tip, some of them frosted. */
static void art_sprig(scan *c, spt a, spt b, spt t, float len, uint32_t seed)
{
    static const unsigned g[2][4][2] = {                          /* away from the light, and to it */
        { { 0x1B6A4C, 0x2F9068 }, { 0x165A43, 0x2A8560 }, { 0x2A8560, 0x58B78C }, { 0x134F3B, 0x25795A } },
        { { 0x238560, 0x43AD80 }, { 0x1D7555, 0x379A70 }, { 0x359C72, 0x74CDA5 }, { 0x1B6A4E, 0x32936B } } };
    float l = hypotf(b.x - a.x, b.y - a.y) + hypotf(t.x - b.x, t.y - b.y);
    int n = (int)(l / 1.55f);
    spt last = a;
    for (int i = 1; i <= 10; i++) {
        float k = (float)i / 10.f, s = 1.f - k;
        spt q = { s * s * a.x + 2 * s * k * b.x + k * k * t.x, s * s * a.y + 2 * s * k * b.y + k * k * t.y };
        art_stroke(c, last, q, 1.7f - 1.f * k, 1.6f - 1.f * k, 0x5B3F2B, 0x4A4A30, 1.f);
        last = q;
    }
    for (int i = 0; i <= n; i++) {
        float k = (float)i / (float)n, s = 1.f - k, e;
        spt q = { s * s * a.x + 2 * s * k * b.x + k * k * t.x, s * s * a.y + 2 * s * k * b.y + k * k * t.y };
        float dx = 2 * s * (b.x - a.x) + 2 * k * (t.x - b.x), dy = 2 * s * (b.y - a.y) + 2 * k * (t.y - b.y);
        float dir = atan2f(dy, dx);
        for (int side = -1; side <= 1; side += 2) {
            float lean = (62.f - 34.f * k + art_rndf(&seed, -9.f, 9.f)) * ART_PI / 180.f;
            e = len * (1.f - .42f * k) * art_rndf(&seed, .82f, 1.08f) * (i < 3 ? .7f : 1.f);
            spt o = { q.x + cosf(dir + (float)side * lean) * e, q.y + sinf(dir + (float)side * lean) * e };
            const unsigned *col = g[(o.x - q.x) * .5f + (o.y - q.y) * .8f < 0.f][art_rnd(&seed) % 4];
            art_stroke(c, q, o, 1.35f, .55f, col[0], col[1], 1.f);
            if (art_rnd(&seed) % (k > .6f ? 3 : 5) == 0) {                        /* rime on the outer half */
                spt h = { q.x + (o.x - q.x) * .5f, q.y + (o.y - q.y) * .5f };
                art_stroke(c, h, o, .9f, .6f, 0xBFE3DC, 0xF4FBFF, .85f);
            }
        }
    }
    art_stroke(c, last, (spt){ last.x + (t.x - b.x) / hypotf(t.x - b.x, t.y - b.y) * len * .55f,
                               last.y + (t.y - b.y) / hypotf(t.x - b.x, t.y - b.y) * len * .55f }, 1.3f, .5f, 0x2A8560, 0x58B78C, 1.f);
}

/* A holly leaf from a (its stalk) towards the angle dir (degrees, y down): three thorns a side, the vein in the middle,
 * the half to the light the brighter. */
static void art_leaf(scan *c, spt a, float dir, float len, float wid)
{
    static const float edge[][2] = {      /* along, out: thorns and the hollows between them */
        { 0, .10f }, { .07f, .42f }, { .13f, .80f }, { .20f, .66f }, { .30f, .72f }, { .41f, 1.08f }, { .48f, .82f }, { .57f, .74f },
        { .68f, .92f }, { .74f, .56f }, { .84f, .36f }, { 1.f, 0 } };
    enum { E = sizeof edge / sizeof edge[0] };
    float d = dir * ART_PI / 180.f, cx = cosf(d), cy = sinf(d);
    int lit = (-cy) * -.5f + cx * -.8f > 0.f ? 1 : -1;            /* which side looks to the top left */
    spt p[E + 1];
    for (int side = -1; side <= 1; side += 2) {
        for (int i = 0; i < E; i++) {
            float u = edge[i][0] * len, v = edge[i][1] * wid * (float)side;
            p[i] = (spt){ a.x + cx * u - cy * v, a.y + cy * u + cx * v };
        }
        p[E] = a;
        spt m = { a.x + cx * len * .5f, a.y + cy * len * .5f }, q = { m.x - cy * wid * (float)side, m.y + cx * wid * (float)side };
        if (side == lit) art_poly(c, p, E + 1, 0x2C8F60, 0x4FB885, m, q, 1.f);
        else             art_poly(c, p, E + 1, 0x1C7049, 0x0E4630, m, q, 1.f);
    }
    art_stroke(c, a, (spt){ a.x + cx * len * .9f, a.y + cy * len * .9f }, 1.f, .4f, 0x9ADDB9, 0x7CCBA3, .9f);
}

static void art_berry(scan *c, spt o, float r)
{
    art_disc(c, (spt){ o.x + .4f, o.y + .8f }, r + .5f, 0x07231A, 0x07231A, o, (spt){ o.x, o.y + r }, .45f);
    art_disc(c, o, r, 0xF9595A, 0xA10E18, (spt){ o.x - r * .5f, o.y - r * .7f }, (spt){ o.x + r * .6f, o.y + r * .85f }, 1.f);
    art_disc(c, (spt){ o.x - r * .34f, o.y - r * .40f }, r * .30f, 0xFFFFFF, 0xFFE3E0, o, (spt){ o.x, o.y + r }, .95f);
}

/* A fir h px tall, its foot in the middle of (x, y): tiers with hanging tips, snow on the side to the light and along the
 * tips, and lamps. */
static void art_fir(scan *c, float x, float y, float h, uint32_t seed, int lamps)
{
    static const float tier[4][3] = { { .55f, .93f, .40f }, { .35f, .74f, .325f }, { .17f, .54f, .245f }, { 0, .335f, .16f } };  /* top, foot, half width */
    const float top = y - h, em = h / 40.f;
    spt p[40];
    c->in = calloc((size_t)c->w * (size_t)c->h, sizeof *c->in);      /* its green: the snow keeps to it */
    if (!c->in) return;
    art_poly(c, (spt[]){ { x - 1.6f * em, y - h * .1f }, { x + 1.6f * em, y - h * .1f }, { x + 1.9f * em, y }, { x - 1.9f * em, y } }, 4,
             0x7A5238, 0x3F2A1E, (spt){ x - 2.f, y }, (spt){ x + 2.f, y }, 1.f);
    for (int k = 0; k < 4; k++) {
        float y0 = top + tier[k][0] * h, y1 = top + tier[k][1] * h, w = tier[k][2] * h;
        int n = 0, tips = k == 3 ? 3 : k == 2 ? 4 : 5;
        float lx[6], ly[6];
        /* the lower edge from left to right: tips, the outer ones a little higher */
        for (int i = 0; i < tips; i++) {
            float t = 2.f * (float)i / (float)(tips - 1) - 1.f;
            lx[i] = x + t * w + art_rndf(&seed, -.35f, .35f) * em * (i && i < tips - 1);
            ly[i] = y1 - 2.6f * em * t * t + art_rndf(&seed, -.4f, .4f) * em;
        }
        p[n++] = (spt){ x, y0 };
        p[n++] = (spt){ x - w * .30f, y0 + (y1 - y0) * .42f };
        p[n++] = (spt){ x - w * .62f, y0 + (y1 - y0) * .72f };
        for (int i = 0; i < tips; i++) {
            p[n++] = (spt){ lx[i], ly[i] };
            if (i < tips - 1) p[n++] = (spt){ (lx[i] + lx[i + 1]) / 2.f, (ly[i] + ly[i + 1]) / 2.f - 2.3f * em };
        }
        p[n++] = (spt){ x + w * .62f, y0 + (y1 - y0) * .72f };
        p[n++] = (spt){ x + w * .30f, y0 + (y1 - y0) * .42f };
        if (k) {                                                   /* its shadow on the tier under it */
            spt q[40];
            for (int i = 0; i < n; i++) q[i] = (spt){ p[i].x + .5f * em, p[i].y + 2.f * em };
            art_poly(c, q, n, 0x06281E, 0x06281E, p[0], (spt){ x, y1 }, .42f);
        }
        c->mask = MASK_ADD;
        art_poly(c, p, n, 0x43A67A, 0x0F4A37, (spt){ x - w * .9f, y0 + (y1 - y0) * .3f }, (spt){ x + w * .8f, y1 }, 1.f);
        c->mask = MASK_IN;
        /* snow: a cap down the lit slope, then a rim lying on the tips */
        n = 0;
        p[n++] = (spt){ x + .2f * em, y0 - .3f * em };
        p[n++] = (spt){ x - w * .33f, y0 + (y1 - y0) * .42f };
        p[n++] = (spt){ x - w * .66f, y0 + (y1 - y0) * .72f };
        p[n++] = (spt){ lx[0] - .3f * em, ly[0] - .5f * em };
        p[n++] = (spt){ x - w * .60f, y0 + (y1 - y0) * .86f };
        p[n++] = (spt){ x - w * .42f, y0 + (y1 - y0) * .70f };
        p[n++] = (spt){ x - w * .16f, y0 + (y1 - y0) * .66f };
        p[n++] = (spt){ x + w * .02f, y0 + (y1 - y0) * .40f };
        p[n++] = (spt){ x + w * .24f, y0 + (y1 - y0) * .42f };
        art_poly(c, p, n, 0xFFFFFF, 0xC3D6E8, (spt){ x - w * .5f, y0 }, (spt){ x + w * .3f, y1 }, k == 3 ? 1.f : .96f);
        for (int i = 1; i < tips; i++) {
            spt m = { (lx[i] + lx[i - 1]) / 2.f, (ly[i] + ly[i - 1]) / 2.f - 2.2f * em };
            spt a = { m.x + (lx[i] - m.x) * .82f, m.y + (ly[i] - m.y) * .62f };
            art_stroke(c, m, a, 1.f * em, 1.5f * em, 0xF6FAFF, 0xCFDFEE, .88f);
        }
        c->mask = MASK_NONE;
    }
    free(c->in);
    c->in = NULL;
    static const float lamp[7][2] = { { .02f, .27f }, { .10f, .47f }, { -.07f, .50f }, { .03f, .64f }, { .17f, .68f }, { -.12f, .84f }, { .10f, .86f } };
    for (int i = 0; i < 7 && i < lamps; i++) {
        spt o = { x + lamp[i][0] * h, top + lamp[i][1] * h };
        unsigned col = i % 3 == 1 ? 0xF0484B : 0xFFD27A;
        art_disc(c, o, 2.1f * em, col, col, o, (spt){ o.x, o.y + 1.f }, .28f);
        art_disc(c, o, 1.05f * em, i % 3 == 1 ? 0xFF8A80 : 0xFFF3CF, col, (spt){ o.x - em, o.y - em }, (spt){ o.x + em, o.y + em }, 1.f);
    }
}

/* Snow lying on the ground: a soft hill h[i] px high at evenly spaced places from x0 to x1, over the foot of the picture. */
static void art_snow(scan *c, float x0, float x1, const float *h, int n, unsigned c0, unsigned c1)
{
    spt p[80];
    int k = 0;
    float top = 0.f;
    for (int i = 0; i < n; i++) if (h[i] > top) top = h[i];
    p[k++] = (spt){ x1, (float)c->h };
    p[k++] = (spt){ x0, (float)c->h };
    for (int i = 0; i <= 64; i++) {
        float t = (float)i / 64.f * (float)(n - 1), f;
        int j = (int)t;
        if (j > n - 2) j = n - 2;
        f = t - (float)j;
        f = f * f * (3.f - 2.f * f);
        p[k++] = (spt){ x0 + (x1 - x0) * (float)i / 64.f, (float)c->h - (h[j] + (h[j + 1] - h[j]) * f) };
    }
    art_poly(c, p, k, c0, c1, (spt){ 0, (float)c->h - top }, (spt){ 0, (float)c->h }, 1.f);
}

/* ---- a snowflake: coverage only, the colour is chosen where it falls ----
 * r px from the middle to a tip (4.6 or more: a smaller one is but an asterisk), turned by deg. */
#define FLAKE_MAX 25
typedef struct { short r10, deg; uint8_t n, a[FLAKE_MAX][FLAKE_MAX]; } sflake;      /* n: the side of the picture, odd */
static void flake_make(sflake *f, float r, float deg)
{
    scan c;
    int n = 2 * (int)ceilf(r + 1.2f) + 1;
    const float w = r < 5.5f ? 1.1f : 1.25f;
    if (n > FLAKE_MAX) n = FLAKE_MAX;
    f->n = 0; f->r10 = (short)(r * 10.f + .5f); f->deg = (short)deg;
    if (!art_begin(&c, n, n)) return;
    const spt o = { (float)n / 2.f, (float)n / 2.f };
#define AT(R, A) ((spt){ o.x + (R) * cosf((A) * ART_PI / 180.f), o.y + (R) * sinf((A) * ART_PI / 180.f) })
    for (int i = 0; i < 6; i++) {
        float a = deg + 60.f * (float)i;
        art_stroke(&c, o, AT(r, a), w, w * .85f, 0xFFFFFF, 0xFFFFFF, 1.f);
        for (int s = -1; s <= 1; s += 2) {      /* side branches */
            spt b = AT(r * .52f, a), e = AT(r * .30f, a + 60.f * (float)s);
            art_stroke(&c, b, (spt){ b.x + (e.x - o.x) * 1.05f, b.y + (e.y - o.y) * 1.05f }, w * .85f, w * .7f, 0xFFFFFF, 0xFFFFFF, 1.f);
            if (r < 6.5f) continue;
            b = AT(r * .78f, a);
            e = AT(r * .19f, a + 60.f * (float)s);
            art_stroke(&c, b, (spt){ b.x + (e.x - o.x), b.y + (e.y - o.y) }, w * .75f, w * .65f, 0xFFFFFF, 0xFFFFFF, 1.f);
        }
    }
#undef AT
    art_disc(&c, o, r * .17f, 0xFFFFFF, 0xFFFFFF, o, (spt){ o.x, o.y + 1.f }, 1.f);
    for (int i = 0; i < n * n; i++) f->a[i / n][i % n] = (uint8_t)(c.p[i][3] * 255.f + .5f);
    free(c.p);
    f->n = (uint8_t)n;
}


/* ---- New Year art (SEASON_NEWYEAR): warm gold & vermilion festive lantern, plum blossoms, fine-line fireworks, skyline ---- */
static void art_spark4(scan *c, spt o, float r, unsigned c0, unsigned c1, float al)
{
    spt p[8];
    const float w = r * .22f;
    p[0] = (spt){ o.x, o.y - r }; p[1] = (spt){ o.x + w, o.y - w };
    p[2] = (spt){ o.x + r, o.y }; p[3] = (spt){ o.x + w, o.y + w };
    p[4] = (spt){ o.x, o.y + r }; p[5] = (spt){ o.x - w, o.y + w };
    p[6] = (spt){ o.x - r, o.y }; p[7] = (spt){ o.x - w, o.y - w };
    art_poly(c, p, 8, c0, c1, (spt){ o.x - r, o.y - r }, (spt){ o.x + r, o.y + r }, al);
}

static void art_blossom(scan *c, spt o, float r)
{
    static const unsigned pc[5][2] = {
        { 0xFCDFD9, 0xEC9C94 }, { 0xFFF0EC, 0xF2B4AC }, { 0xF8CFC8, 0xE2847C },
        { 0xEE9F97, 0xCE5852 }, { 0xF8D4CE, 0xE68C84 } };
    for (int i = 0; i < 5; i++) {
        float a = (-90.f + 72.f * (float)i) * ART_PI / 180.f;
        spt q = { o.x + cosf(a) * r * .54f, o.y + sinf(a) * r * .54f };
        art_disc(c, q, r * .46f, pc[i][0], pc[i][1], (spt){ q.x - r * .3f, q.y - r * .3f }, (spt){ q.x + r * .3f, q.y + r * .3f }, .96f);
    }
    art_disc(c, o, r * .28f, 0xFCE08E, 0xC98B28, (spt){ o.x - r * .2f, o.y - r * .2f }, (spt){ o.x + r * .2f, o.y + r * .2f }, 1.f);
    art_disc(c, (spt){ o.x + r * .07f, o.y - r * .07f }, r * .10f, 0xFFF7DC, 0xFFF7DC, o, o, .95f);
}

static void art_plum(scan *c, spt a, spt b, spt t, float s, uint32_t seed)
{
    spt last = a;
    for (int i = 1; i <= 12; i++) {
        float k = (float)i / 12.f, u = 1.f - k;
        spt q = { u * u * a.x + 2 * u * k * b.x + k * k * t.x, u * u * a.y + 2 * u * k * b.y + k * k * t.y };
        art_stroke(c, last, q, (2.1f - 1.1f * k) * s, (2.0f - 1.1f * k) * s, 0x7A5E52, 0x523D34, 1.f);
        last = q;
    }
    /* side shoots & buds/blossoms */
    static const float pos[4] = { .28f, .52f, .76f, .96f };
    for (int i = 0; i < 4; i++) {
        float k = pos[i], u = 1.f - k;
        spt q = { u * u * a.x + 2 * u * k * b.x + k * k * t.x, u * u * a.y + 2 * u * k * b.y + k * k * t.y };
        float dx = 2 * u * (b.x - a.x) + 2 * k * (t.x - b.x), dy = 2 * u * (b.y - a.y) + 2 * k * (t.y - b.y);
        float ang = atan2f(dy, dx) + (i % 2 ? .82f : -.78f) + art_rndf(&seed, -.15f, .15f);
        float len = (5.5f + art_rndf(&seed, 0.f, 3.f)) * s;
        spt tip = { q.x + cosf(ang) * len, q.y + sinf(ang) * len };
        if (i < 3) art_stroke(c, q, tip, 1.1f * s, .7f * s, 0x6F564B, 0x564138, .92f);
        if (i == 1 || i == 2) art_blossom(c, tip, (4.3f - .5f * (float)i) * s);
        else art_disc(c, i == 3 ? q : tip, 2.2f * s, 0xF2A69E, 0xCC534E, (spt){ tip.x - 2, tip.y - 2 }, (spt){ tip.x + 2, tip.y + 2 }, .95f);
    }
}

static void art_firework(scan *c, spt o, float r, int coral)
{
    const unsigned r0 = coral ? 0xF7A39A : 0xFCE39C;
    const unsigned r1 = coral ? 0xC94742 : 0xCD8E2A;
    const unsigned tip = coral ? 0xFCD6D0 : 0xFFF5D4;
    const int rays = r >= 13.f ? 12 : 8;
    art_disc(c, o, r * .24f, r0, r1, o, (spt){ o.x, o.y + r * .3f }, .24f);
    for (int i = 0; i < rays; i++) {
        float ang = ((float)i * (360.f / (float)rays) + 12.f) * ART_PI / 180.f;
        float len = (i % 2 ? .72f : 1.f) * r;
        spt s0 = { o.x + cosf(ang) * r * .18f, o.y + sinf(ang) * r * .18f };
        spt s1 = { o.x + cosf(ang) * len, o.y + sinf(ang) * len + (i % 2 ? .4f : .9f) };
        float w = r >= 14.f ? 1.15f : .95f;
        art_stroke(c, s0, s1, w * .65f, w, r0, r1, i % 2 ? .72f : .92f);
        if (!(i % 2) || r >= 15.f) {
            spt td = { o.x + cosf(ang) * (len + 1.5f), o.y + sinf(ang) * (len + 1.5f) + .8f };
            art_disc(c, td, i % 2 ? .9f : 1.25f, tip, r0, (spt){ td.x - 1, td.y - 1 }, (spt){ td.x + 1, td.y + 1 }, .95f);
        }
    }
    art_disc(c, o, r * .12f, 0xFFF8E0, r0, o, (spt){ o.x, o.y + 2.f }, .92f);
}

/* Rotate a lantern point (u, v) around the golden base pivot (-2, 8.5) by sway angle. */
static spt ny_sway_at(float u, float v, float ca, float sa)
{
    if (sa == 0.f) return hat_at(u, v);
    const float du = u + 2.f, dv = v - 8.5f;
    return hat_at(-2.f + du * ca - dv * sa, 8.5f + du * sa + dv * ca);
}

static void art_ny_hat_frame(spic *out, float sway_deg, float glow)
{
    /* Festive red-and-gold New Year lantern perched on a curved champagne-gold ribbon bow at the ring's -37 deg shoulder.
     * Strictly outside the ring (v >= 0.8) so the battery arc stays completely clear while matching the hat's visual presence.
     * At sway_deg == 0 && glow == 0 the output is pixel-identical to the static frame. */
    const float half = 20.f * HAT_S / SEASON_RING * 57.29578f;
    const float rad = sway_deg * ART_PI / 180.f, ca = sway_deg == 0.f ? 1.f : cosf(rad), sa = sway_deg == 0.f ? 0.f : sinf(rad);
    spt p[80], o;
    scan c;
    int n;

    if (!art_begin(&c, HAT_W, HAT_H)) return;

    /* 1. Soft crimson silk ribbon tail fluttering gently to the left */
    static const float tail_base[][2] = {
        { -13, 8 }, { -19, 11 }, { -25, 16 }, { -29, 22 },
        { -25, 19 }, { -21, 16 }, { -16, 15 },
        { -12, 14 }, { -11, 10 }, { -13, 8 } };
    float tail[10][2];
    for (int i = 0; i < 10; i++) {
        float w = (-13.f - tail_base[i][0]) / 16.f;
        if (w < 0.f) w = 0.f;
        tail[i][0] = tail_base[i][0] + sway_deg * .24f * w;
        tail[i][1] = tail_base[i][1] + sway_deg * .14f * w;
    }
    n = hat_path(p, tail, 3);
    art_poly(&c, p, n, 0xDE5850, 0xA82B2B, hat_at(-28, 22), hat_at(-12, 8), .95f);

    /* 2. Champagne-gold curved base ribbon hugging the outer rim of the ring (v >= 1.2) */
    n = 0;
    for (int i = 0; i <= 24; i++) {
        float t = (float)i / 24.f, e = i == 0 || i == 24 ? 0.f : powf(sinf(t * 3.14159265f), .45f);
        p[n++] = hat_ring(half * (2.f * t - 1.f), 5.6f + 3.2f * e);
    }
    for (int i = 24; i >= 0; i--) {
        float t = (float)i / 24.f, e = i == 0 || i == 24 ? 0.f : powf(sinf(t * 3.14159265f), .45f);
        p[n++] = hat_ring(half * (2.f * t - 1.f), 2.4f - 1.1f * e);
    }
    art_poly(&c, p, n, 0xF8DF96, 0xC68826, hat_at(-8, 9), hat_at(10, 1), 1.f);

    /* 3. Plump ribbed vermilion lantern body centred at (u=-2, v=22.8), gently swaying around base pivot */
    n = 0;
    for (int i = 0; i < 40; i++) {
        float a = (float)i / 40.f * 6.2831853f;
        p[n++] = ny_sway_at(-2.f + 15.8f * cosf(a), 22.8f + 13.8f * sinf(a), ca, sa);
    }
    art_poly(&c, p, n, 0xF06156, 0xB4292A, ny_sway_at(10, 34, ca, sa), ny_sway_at(-14, 10, ca, sa), 1.f);

    /* Warm inner lantern glow core (breathes gently with glow in [0, 1]) */
    n = 0;
    for (int i = 0; i < 32; i++) {
        float a = (float)i / 32.f * 6.2831853f;
        p[n++] = ny_sway_at(1.2f + (7.2f + .6f * glow) * cosf(a), 24.2f + (8.6f + .6f * glow) * sinf(a), ca, sa);
    }
    art_poly(&c, p, n, 0xFCE8AF, 0xF2B768, ny_sway_at(4, 30, ca, sa), ny_sway_at(-4, 16, ca, sa), .36f + .18f * glow);

    /* Golden meridian ribs across the lantern */
    for (int r = -1; r <= 1; r++) {
        spt prev = ny_sway_at(-2.f + (float)r * 5.2f, 9.6f, ca, sa);
        for (int i = 1; i <= 10; i++) {
            float k = (float)i / 10.f, ang = (k - .5f) * 3.14159265f;
            float u = -2.f + (float)r * (5.2f + 4.4f * cosf(ang));
            float v = 9.6f + k * 26.4f;
            spt q = ny_sway_at(u, v, ca, sa);
            art_stroke(&c, prev, q, 1.05f, 1.05f, 0xF4D078, 0xBA7E22, .72f);
            prev = q;
        }
    }

    /* Upper and lower champagne-gold lantern caps */
    spt cap1[4] = { ny_sway_at(-9.f, 34.5f, ca, sa), ny_sway_at(5.f, 34.5f, ca, sa),
                    ny_sway_at(6.f, 38.2f, ca, sa), ny_sway_at(-10.f, 38.2f, ca, sa) };
    art_poly(&c, cap1, 4, 0xFAE29A, 0xBE8122, ny_sway_at(5, 38, ca, sa), ny_sway_at(-10, 34, ca, sa), 1.f);
    spt cap2[4] = { ny_sway_at(-9.f, 7.6f, ca, sa), ny_sway_at(5.f, 7.6f, ca, sa),
                    ny_sway_at(6.f, 11.2f, ca, sa), ny_sway_at(-10.f, 11.2f, ca, sa) };
    art_poly(&c, cap2, 4, 0xF6D98B, 0xB87B1F, ny_sway_at(5, 11, ca, sa), ny_sway_at(-10, 7, ca, sa), 1.f);

    /* Tiny golden ring & 4-point star sparkle crowning the lantern */
    o = ny_sway_at(-2.f, 41.2f, ca, sa);
    if (glow > .02f)
        art_disc(&c, o, 3.0f + 1.4f * glow, 0xFFF5CC, 0xE6A832, o, (spt){ o.x, o.y + 3.f }, .22f * glow);
    art_spark4(&c, o, 5.2f + .9f * glow, 0xFFF6D4, 0xDF9F32, .96f);
    /* Crisp tiny pearl highlight on the lantern's lit right cheek */
    art_stroke(&c, ny_sway_at(6.5f, 29.f, ca, sa), ny_sway_at(8.2f, 20.5f, ca, sa), 1.6f, 1.1f, 0xFCD6CE, 0xF5ACA2, .68f);

    art_end(&c, out, .30f);
}

static void art_ny_hat(spic *out) { art_ny_hat_frame(out, 0.f, 0.f); }

static void ny_flake_make(sflake *f, float r, float deg)
{
    /* Crisp 8-ray New Year firework starburst coverage map (replaces 6-arm snowflake) */
    scan c;
    int n = 2 * (int)ceilf(r + 1.2f) + 1;
    const float w = r < 5.5f ? 1.05f : 1.15f;
    if (n > FLAKE_MAX) n = FLAKE_MAX;
    f->n = 0; f->r10 = (short)(r * 10.f + .5f); f->deg = (short)deg;
    if (!art_begin(&c, n, n)) return;
    const spt o = { (float)n / 2.f, (float)n / 2.f };
#define NYAT(R, A) ((spt){ o.x + (R) * cosf((A) * ART_PI / 180.f), o.y + (R) * sinf((A) * ART_PI / 180.f) })
    for (int i = 0; i < 8; i++) {
        float a = deg + 45.f * (float)i;
        float len = (i % 2) ? r * .68f : r * .92f;
        art_stroke(&c, NYAT(r * .20f, a), NYAT(len, a), w * .72f, w * .95f, 0xFFFFFF, 0xFFFFFF, i % 2 ? .82f : 1.f);
        if (!(i % 2) && r >= 5.5f)
            art_disc(&c, NYAT(r * .98f, a), .85f, 0xFFFFFF, 0xFFFFFF, o, o, .92f);
    }
    art_disc(&c, o, r * .16f, 0xFFFFFF, 0xFFFFFF, o, (spt){ o.x, o.y + 1.f }, .95f);
#undef NYAT
    for (int i = 0; i < n * n; i++) f->a[i / n][i % n] = (uint8_t)(c.p[i][3] * 255.f + .5f);
    free(c.p);
    f->n = (uint8_t)n;
}

#endif
