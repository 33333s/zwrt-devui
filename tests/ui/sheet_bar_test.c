/*
 * sheet_bar_test.c - a pulled sheet keeps one status bar, in place.
 *
 * Builds the real htmlmain.c (its main() renamed, as tests/ui/preview_host.c
 * does).  The SMS list pulled up from the bottom edge and the control center
 * pulled down from the top: every frame of the pull (sheet_pull_draw) shows the
 * status bar of the frame the pull began on in rows 0..DEVUI_EXT_STATUSBAR_H
 * and no status bar row below it; the content rows are the sheet's content
 * (never its status bar) as one block at its edge over the page's own rows.
 * Checked with made-up frames (status bars of a colour nothing else has; both
 * panel orientations) and with the real pages (home, sms.html, control.html
 * through sheet_pull_begin).  The quick slide (sheet_slide) ends on the frame
 * it goes to, exactly.
 *
 * usage: sheet_bar_test   (run by tests/ui/ui_tests.sh)
 *
 * SPDX-License-Identifier: MIT
 */
#define main devui_main
#include "../../src/htmlmain.c"
#undef main

#define SB DEVUI_EXT_STATUSBAR_H
#define BAR_A 0xF81F            /* status bar of frame A (g_slide_a) */
#define BAR_B 0x07FF            /* status bar of frame B (g_slide_b) */
#define CONT_A 0x1000           /* content row r of A: CONT_A + r */
#define CONT_B 0x3000

static uint16_t g_test_fb[320 * 480];
static uint16_t g_row[320];
static int g_fail, g_checks;

static void check(int ok, const char *what)
{
    g_checks++;
    if (!ok) g_fail++;
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
}

/* logical row y of the panel frame */
static void fb_row(const drm_disp_t *d, int y, uint16_t *out)
{
    for (int x = 0; x < d->width; x++) out[x] = fb_get(d, x, y);
}

/* a made-up physical frame whose logical row r is all one value: the bar colour above SB, base + r below */
static void fill_frame(const drm_disp_t *d, uint16_t *f, uint16_t bar, uint16_t base)
{
    const int W = d->width, H = d->height;
    for (int r = 0; r < H; r++) {
        int p = g_panel_rot ? H - 1 - r : r;
        for (int x = 0; x < W; x++) f[(size_t)p * d->pitch_px + x] = r < SB ? bar : (uint16_t)(base + r);
    }
}

static int row_uniform(const drm_disp_t *d, const uint16_t *row, uint16_t *v)
{
    for (int x = 1; x < d->width; x++) if (row[x] != row[0]) return 0;
    *v = row[0];
    return 1;
}

/* one frame of a pull of made-up frames: status bar pinned, no bar row below, the sheet's content as one block
 * at its edge; *n: the sheet's content rows on screen (-1 when the frame is wrong) */
static void check_synthetic_frame(const drm_disp_t *d, int from_top, uint16_t start_bar, uint16_t sheet_base,
                                  uint16_t page_base, int *n, int *bad_bar, int *bad_dup, int *bad_map)
{
    const int H = d->height, C = H - SB;
    uint16_t v;
    int rows_over = 0;
    *n = -1;
    for (int y = 0; y < SB; y++) {
        fb_row(d, y, g_row);
        if (!row_uniform(d, g_row, &v) || v != start_bar) (*bad_bar)++;
    }
    for (int y = SB; y < H; y++) {
        fb_row(d, y, g_row);
        if (!row_uniform(d, g_row, &v)) { (*bad_map)++; continue; }
        if (v == BAR_A || v == BAR_B) { (*bad_dup)++; continue; }
        if (v >= sheet_base && v < sheet_base + H) rows_over++;
    }
    /* the block: from_top rows SB..SB+k show the sheet's last k content rows, else rows H-k..H its first k */
    for (int y = SB; y < H; y++) {
        fb_row(d, y, g_row);
        if (!row_uniform(d, g_row, &v) || v == BAR_A || v == BAR_B) continue;
        int in_block = from_top ? y < SB + rows_over : y >= H - rows_over;
        uint16_t want = in_block ? (uint16_t)(sheet_base + (from_top ? H - rows_over + (y - SB) : SB + (y - (H - rows_over))))
                                 : (uint16_t)(page_base + y);
        if (v != want) (*bad_map)++;
    }
    if (rows_over <= C) *n = rows_over;
}

static void synthetic_case(drm_disp_t *d, int rot, int from_top, int closing)
{
    static const int vis_list[] = { 0, 1, 13, 26, 27, 100, 240, 300, 453, 454, 479, 480 };
    const int H = d->height, C = H - SB;
    char what[200];
    int bad_bar = 0, bad_dup = 0, bad_map = 0, mono = 1, prev = -1, n0 = -2, nH = -2;

    g_panel_rot = rot;
    fill_frame(d, g_slide_a, BAR_A, CONT_A);   /* the frame on screen when the pull began */
    fill_frame(d, g_slide_b, BAR_B, CONT_B);   /* the far frame (the sheet opening, the page under it closing) */
    g_pull.from_top = from_top;
    g_pull.closing = closing;
    g_pull.dir = from_top != closing ? 1 : -1;
    g_pull.active = 1;
    for (size_t i = 0; i < sizeof vis_list / sizeof vis_list[0]; i++) {
        int n;
        sheet_pull_draw(d, vis_list[i]);
        /* the sheet is B opening, A closing; the page the other one; the status bar always A's */
        check_synthetic_frame(d, from_top, BAR_A, closing ? CONT_A : CONT_B, closing ? CONT_B : CONT_A,
                              &n, &bad_bar, &bad_dup, &bad_map);
        if (n < prev) mono = 0;
        prev = n;
        if (vis_list[i] == 0) n0 = n;
        if (vis_list[i] == H) nH = n;
    }
    g_pull.active = 0;
    const char *name = from_top ? (closing ? "control center closing" : "control center opening")
                                : (closing ? "SMS list closing" : "SMS list opening");
    snprintf(what, sizeof what, "%s (panel %s): status bar rows 0..%d stay the start frame's", name, rot ? "rotated" : "upright", SB - 1);
    check(!bad_bar, what);
    snprintf(what, sizeof what, "%s (panel %s): no status bar row from row %d down", name, rot ? "rotated" : "upright", SB);
    check(!bad_dup, what);
    snprintf(what, sizeof what, "%s (panel %s): sheet content as one block at its edge over the page's rows", name,
             rot ? "rotated" : "upright");
    check(!bad_map, what);
    snprintf(what, sizeof what, "%s (panel %s): the block grows with the pull, 0 at the start and all %d content rows at the end",
             name, rot ? "rotated" : "upright", C);
    check(mono && n0 == 0 && nH == C, what);
}

/* real pages: rows 0..SB of the frame are A's, and for some k rows below are A's own rows plus the sheet's content
 * rows (from SB on) as a block of k at its edge */
static int real_frame_ok(const drm_disp_t *d, int from_top, const uint16_t *a, const uint16_t *sheet, int *k_found)
{
    const int H = d->height, C = H - SB;
    uint16_t want[320];
    for (int y = 0; y < SB; y++) {
        fb_row(d, y, g_row);
        snap_row(d, a, y, want);
        if (memcmp(g_row, want, (size_t)d->width * 2)) return 0;
    }
    for (int k = 0; k <= C; k++) {
        int ok = 1;
        for (int y = SB; ok && y < H; y++) {
            int in_block = from_top ? y < SB + k : y >= H - k;
            int src = in_block ? (from_top ? H - k + (y - SB) : SB + (y - (H - k))) : y;
            fb_row(d, y, g_row);
            snap_row(d, in_block ? sheet : a, src, want);
            if (memcmp(g_row, want, (size_t)d->width * 2)) ok = 0;
        }
        if (ok) { *k_found = k; return 1; }
    }
    return 0;
}

static void real_case(drm_disp_t *d, int dir, const char *name)
{
    const int H = d->height;
    char what[200];
    int ok_all = 1, began, prev_k = -1, grow = 1;

    subpage_close();
    g_cur = 0; g_scroll = 0;
    invalidate_render_html_cache();
    render(d, g_pages[0]);
    began = sheet_pull_begin(d, dir, dir > 0 ? 10 : H - 10, 0);   /* from the status bar / the dot strip; g_slide_a: home as on screen, g_slide_b: the sheet */
    snprintf(what, sizeof what, "%s: a pull on the home page opens it", name);
    check(began && !g_pull.closing && g_pull.which == (dir > 0 ? SHEET_CONTROL : SHEET_SMS), what);
    if (!began) return;
    for (int vis = H / 8; vis < H; vis += H / 8) {
        int k = -1;
        sheet_pull_draw(d, vis);
        if (vis == H / 2 && getenv("SHEET_TEST_DUMP")) {   /* SHEET_TEST_DUMP=DIR: the half-way frame as DIR/<sheet>-half.ppm */
            char p[400];
            snprintf(p, sizeof p, "%s/%s-half.ppm", getenv("SHEET_TEST_DUMP"), dir > 0 ? "control" : "sms");
            FILE *f = fopen(p, "wb");
            if (f) {
                fprintf(f, "P6\n%d %d\n255\n", d->width, H);
                for (int y = 0; y < H; y++) {
                    fb_row(d, y, g_row);
                    for (int x = 0; x < d->width; x++) {
                        unsigned char rgb[3] = { (unsigned char)(((g_row[x] >> 11) & 31) * 255 / 31),
                                                 (unsigned char)(((g_row[x] >> 5) & 63) * 255 / 63),
                                                 (unsigned char)((g_row[x] & 31) * 255 / 31) };
                        fwrite(rgb, 1, 3, f);
                    }
                }
                fclose(f);
            }
        }
        if (!real_frame_ok(d, g_pull.from_top, g_slide_a, g_slide_b, &k)) { ok_all = 0; printf("     vis %d: frame differs\n", vis); }
        if (k < prev_k) grow = 0;
        prev_k = k;
    }
    g_pull.active = 0;
    snprintf(what, sizeof what, "%s: mid-pull frames keep home's status bar and show the sheet's content rows only", name);
    check(ok_all, what);
    snprintf(what, sizeof what, "%s: the sheet's block grows with the pull", name);
    check(ok_all && grow && prev_k > 0, what);
    snprintf(what, sizeof what, "%s: the state is left as it was until the release", name);
    check(!g_subpage[0] && !g_sheet, what);
}

static void slide_case(drm_disp_t *d, int from_top, int opening)
{
    char what[200];
    uint16_t want[320];
    int same = 1;
    g_panel_rot = 0;
    fill_frame(d, g_slide_a, BAR_A, CONT_A);
    fill_frame(d, g_slide_b, BAR_B, CONT_B);
    /* sheet_edge_pull: opening slide(sheet B over page A), closing slide(sheet A over page B) */
    if (opening) sheet_slide(d, g_slide_b, g_slide_a, from_top, 1);
    else         sheet_slide(d, g_slide_a, g_slide_b, from_top, 0);
    for (int y = 0; y < d->height && same; y++) {
        fb_row(d, y, g_row);
        snap_row(d, g_slide_b, y, want);     /* it ends on B either way */
        if (memcmp(g_row, want, (size_t)d->width * 2)) same = 0;
    }
    snprintf(what, sizeof what, "quick slide, %s %s: ends exactly on the frame it goes to (its own status bar)",
             from_top ? "control center" : "SMS list", opening ? "opening" : "closing");
    check(same, what);
}

int main(void)
{
    drm_disp_t disp = { .fd = -1, .fb = g_test_fb, .width = 320, .height = 480,
                        .pitch = 640, .pitch_px = 320 };

    paths_init();
    device_init();
    scan_pages();
    if (g_npages == 0) { fprintf(stderr, "no pages in %s\n", UI_DIR); return 1; }
    g_panel_rot = 0;
    html_view_init(disp.fb, disp.width, disp.height, disp.pitch_px, 0, resolve_ui_font());
    html_view_set_uidir(UI_DIR);
    (void)data_backend_init();
    (void)data_backend_commit_latest();
    if (device_update(data_model_tag())) scan_pages();

    for (int rot = 0; rot < 2; rot++)
        for (int from_top = 0; from_top < 2; from_top++)
            for (int closing = 0; closing < 2; closing++)
                synthetic_case(&disp, rot, from_top, closing);
    g_panel_rot = 0;
    real_case(&disp, -1, "SMS list pulled up (sms.html)");
    real_case(&disp, 1, "control center pulled down (control.html)");
    for (int from_top = 0; from_top < 2; from_top++)
        for (int opening = 0; opening < 2; opening++)
            slide_case(&disp, from_top, opening);

    data_backend_close();
    printf("sheet_bar_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
