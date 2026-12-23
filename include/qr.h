/*
 * qr.h - a small QR code encoder (ISO/IEC 18004): byte mode, versions 1 to 13, enough for a Wi-Fi network with the
 * longest name and password.  The smallest version is taken, then the strongest error correction that still fits it.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef DEVUI_QR_H
#define DEVUI_QR_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define QR_VER_MAX  13
#define QR_SIZE_MAX (17 + 4 * QR_VER_MAX)

typedef struct {
    int size;                                  /* modules per side, 0: nothing encoded */
    uint8_t m[QR_SIZE_MAX][QR_SIZE_MAX];       /* [row][column], 1 = dark */
} qr_t;

/* error correction codewords per block and number of blocks, by level (L, M, Q, H) and version */
static const uint8_t qr_ec[4][QR_VER_MAX] = {
    { 7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26 }, { 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22 },
    { 13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24 }, { 17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22 } };
static const uint8_t qr_bl[4][QR_VER_MAX] = {
    { 1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4 }, { 1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9 },
    { 1, 1, 2, 2, 4, 4, 6, 6, 8, 8, 8, 10, 12 }, { 1, 1, 2, 4, 4, 4, 5, 6, 8, 8, 11, 11, 16 } };

/* data and error correction codewords of a version together */
static int qr_words(int v)
{
    int bits = (16 * v + 128) * v + 64;
    if (v >= 2) {
        int n = v / 7 + 2;
        bits -= (25 * n - 10) * n - 55;
        if (v >= 7) bits -= 36;
    }
    return bits / 8;
}
static int qr_data(int v, int l) { return qr_words(v) - qr_ec[l][v - 1] * qr_bl[l][v - 1]; }

static uint8_t qr_mul(uint8_t a, uint8_t b)    /* GF(256), polynomial 0x11d */
{
    unsigned r = 0;
    for (int i = 7; i >= 0; i--) { r = (r << 1) ^ ((r >> 7) * 0x11d); if (b >> i & 1) r ^= a; }
    return (uint8_t)r;
}

static void qr_put(qr_t *q, uint8_t fn[QR_SIZE_MAX][QR_SIZE_MAX], int y, int x, int dark)
{
    if (x < 0 || y < 0 || x >= q->size || y >= q->size) return;
    q->m[y][x] = dark != 0;
    fn[y][x] = 1;
}

static void qr_format(qr_t *q, uint8_t fn[QR_SIZE_MAX][QR_SIZE_MAX], int level, int mask)
{
    static const uint8_t lv[4] = { 1, 0, 3, 2 };
    int d = lv[level] << 3 | mask, r = d, n = q->size;
    for (int i = 0; i < 10; i++) r = (r << 1) ^ ((r >> 9) * 0x537);
    r = (d << 10 | r) ^ 0x5412;
#define QR_B(i) (r >> (i) & 1)
    for (int i = 0; i < 6; i++) qr_put(q, fn, i, 8, QR_B(i));
    qr_put(q, fn, 7, 8, QR_B(6)); qr_put(q, fn, 8, 8, QR_B(7)); qr_put(q, fn, 8, 7, QR_B(8));
    for (int i = 9; i < 15; i++) qr_put(q, fn, 8, 14 - i, QR_B(i));
    for (int i = 0; i < 8; i++)  qr_put(q, fn, 8, n - 1 - i, QR_B(i));
    for (int i = 8; i < 15; i++) qr_put(q, fn, n - 15 + i, 8, QR_B(i));
#undef QR_B
    qr_put(q, fn, n - 8, 8, 1);
}

static int qr_masked(int mask, int y, int x)
{
    switch (mask) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (x / 3 + y / 2) % 2 == 0;
    case 5: return x * y % 2 + x * y % 3 == 0;
    case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
    default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

/* how badly a mask reads: runs, 2x2 blocks, finder look-alikes, too much of one colour */
static long qr_penalty(const qr_t *q)
{
    const int n = q->size;
    long p = 0;
    int dark = 0;
    for (int t = 0; t < 2; t++)
        for (int a = 0; a < n; a++) {
            int run = 0, last = -1;
            unsigned w = 0;
            for (int b = 0; b < n; b++) {
                int c = t ? q->m[b][a] : q->m[a][b];
                run = c == last ? run + 1 : 1;
                last = c;
                if (run == 5) p += 3; else if (run > 5) p++;
                w = (w << 1 | (unsigned)c) & 0x7ff;
                if (b >= 10 && (w == 0x05d || w == 0x5d0)) p += 40;
            }
        }
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            int c = q->m[y][x];
            dark += c;
            if (x + 1 < n && y + 1 < n && c == q->m[y][x + 1] && c == q->m[y + 1][x] && c == q->m[y + 1][x + 1]) p += 3;
        }
    return p + labs(dark * 20L - n * n * 10L) / (n * n) * 10;
}

/* 1 when text was encoded, 0 when it is empty or too long */
static int qr_encode(qr_t *q, const char *text)
{
    static uint8_t fn[QR_SIZE_MAX][QR_SIZE_MAX];
    uint8_t data[640], out[640], gen[32], *d = data;
    const size_t len = strlen(text);
    int v, l = 0, n, nb, el, nd, nw, k = 0;
    size_t bit = 0;

    memset(q, 0, sizeof *q);
    if (!len) return 0;
#define QR_HEAD(v) (4 + ((v) < 10 ? 8 : 16))
    for (v = 1; v <= QR_VER_MAX && QR_HEAD(v) + len * 8 > (size_t)qr_data(v, 0) * 8; v++) { }
    if (v > QR_VER_MAX) return 0;
    while (l < 3 && QR_HEAD(v) + len * 8 <= (size_t)qr_data(v, l + 1) * 8) l++;
    q->size = n = 17 + 4 * v;
    nb = qr_bl[l][v - 1]; el = qr_ec[l][v - 1]; nd = qr_data(v, l); nw = qr_words(v);

    /* mode, length, the bytes, the end, the padding */
    memset(data, 0, sizeof data);
#define QR_BITS(val, cnt) for (int i_ = (cnt) - 1; i_ >= 0; i_--, bit++) data[bit >> 3] |= (uint8_t)(((val) >> i_ & 1) << (7 - (bit & 7)))
    QR_BITS(4u, 4);
    QR_BITS((unsigned)len, QR_HEAD(v) - 4);
    for (size_t i = 0; i < len; i++) QR_BITS((unsigned)(uint8_t)text[i], 8);
    for (int i = (int)((bit + 4 > (size_t)nd * 8 ? (size_t)nd * 8 : bit + 4) + 7) / 8, pad = 0xec; i < nd; i++, pad ^= 0xec ^ 0x11) data[i] = (uint8_t)pad;
#undef QR_BITS
#undef QR_HEAD

    /* error correction of each block; the blocks interleaved (the first ones are one codeword shorter) */
    memset(gen, 0, sizeof gen);
    gen[el - 1] = 1;
    for (int i = 0, root = 1; i < el; i++, root = qr_mul((uint8_t)root, 2))
        for (int j = 0; j < el; j++) gen[j] = qr_mul(gen[j], (uint8_t)root) ^ (j + 1 < el ? gen[j + 1] : 0);
    {
        const int sl = nd / nb, ns = nb - nd % nb;
        for (int b = 0; b < nb; b++) {
            const int bl = sl + (b >= ns);
            uint8_t rem[32] = { 0 };
            for (int i = 0; i < bl; i++) {
                uint8_t f = d[i] ^ rem[0];
                memmove(rem, rem + 1, (size_t)el - 1);
                rem[el - 1] = 0;
                for (int j = 0; j < el; j++) rem[j] ^= qr_mul(gen[j], f);
                out[i < sl ? i * nb + b : sl * nb + b - ns] = d[i];
            }
            for (int j = 0; j < el; j++) out[nd + j * nb + b] = rem[j];
            d += bl;
        }
    }

    /* the fixed patterns: timing, finders, alignment, format and version */
    memset(fn, 0, sizeof fn);
    for (int i = 0; i < n; i++) { qr_put(q, fn, 6, i, i % 2 == 0); qr_put(q, fn, i, 6, i % 2 == 0); }
    for (int c = 0; c < 3; c++)
        for (int dy = -4; dy <= 4; dy++)
            for (int dx = -4; dx <= 4; dx++) {
                int r = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
                qr_put(q, fn, (c == 1 ? n - 4 : 3) + dy, (c == 2 ? n - 4 : 3) + dx, r != 2 && r != 4);
            }
    if (v >= 2) {
        int pos[3], na = v / 7 + 2, step = (v * 4 + na * 2 + 1) / (na * 2 - 2) * 2;
        pos[0] = 6;
        for (int i = na - 1, p = n - 7; i > 0; i--, p -= step) pos[i] = p;
        for (int a = 0; a < na; a++)
            for (int b = 0; b < na; b++) {
                if ((!a && !b) || (!a && b == na - 1) || (a == na - 1 && !b)) continue;
                for (int dy = -2; dy <= 2; dy++)
                    for (int dx = -2; dx <= 2; dx++)
                        qr_put(q, fn, pos[a] + dy, pos[b] + dx, (abs(dx) > abs(dy) ? abs(dx) : abs(dy)) != 1);
            }
    }
    qr_format(q, fn, l, 0);
    if (v >= 7) {
        long r = v;
        for (int i = 0; i < 12; i++) r = (r << 1) ^ ((r >> 11) * 0x1f25);
        r = (long)v << 12 | r;
        for (int i = 0; i < 18; i++) {
            qr_put(q, fn, i / 3, n - 11 + i % 3, r >> i & 1);
            qr_put(q, fn, n - 11 + i % 3, i / 3, r >> i & 1);
        }
    }

    /* the codewords, two columns at a time from the right, up and down */
    for (int right = n - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int s = 0; s < n; s++)
            for (int j = 0; j < 2; j++) {
                int x = right - j, y = ((right + 1) & 2) ? s : n - 1 - s;
                if (fn[y][x] || k >= nw * 8) continue;
                q->m[y][x] = out[k >> 3] >> (7 - (k & 7)) & 1;
                k++;
            }
    }

    {   /* the mask that reads best */
        long best = -1;
        int bm = 0;
        for (int t = 0; t <= 8; t++) {
            int mk = t < 8 ? t : bm;
            for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) if (!fn[y][x]) q->m[y][x] ^= qr_masked(mk, y, x);
            qr_format(q, fn, l, mk);
            if (t == 8) break;
            long p = qr_penalty(q);
            if (best < 0 || p < best) { best = p; bm = mk; }
            for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) if (!fn[y][x]) q->m[y][x] ^= qr_masked(mk, y, x);
        }
    }
    return 1;
}

/* ---- the text of a Wi-Fi network for a phone's camera ---- */
static size_t qr_wifi_esc(char *dst, size_t cap, size_t o, const char *s)
{
    for (; *s; s++) {
        if (strchr("\\;,:\"", *s) && o + 1 < cap) dst[o++] = '\\';
        if (o + 1 < cap) dst[o++] = *s;
    }
    if (o < cap) dst[o] = 0;
    return o;
}
static size_t qr_wifi_add(char *dst, size_t cap, size_t o, const char *s)
{
    while (*s && o + 1 < cap) dst[o++] = *s++;
    if (o < cap) dst[o] = 0;
    return o;
}
/* WIFI:T:WPA;S:<name>;P:<password>;H:true;;  T is WPA for WPA2, WPA2/WPA3 and WPA3 alike: phones pick the newest they and
 * the access point have, and there are cameras that know no other word.  Without a password: T:nopass. */
static void qr_wifi_text(char *dst, size_t cap, const char *ssid, const char *key, int open, int hidden)
{
    size_t o = qr_wifi_add(dst, cap, 0, open ? "WIFI:T:nopass;S:" : "WIFI:T:WPA;S:");
    o = qr_wifi_esc(dst, cap, o, ssid);
    if (!open) { o = qr_wifi_add(dst, cap, o, ";P:"); o = qr_wifi_esc(dst, cap, o, key); }
    if (hidden) o = qr_wifi_add(dst, cap, o, ";H:true");
    qr_wifi_add(dst, cap, o, ";;");
}

#endif
