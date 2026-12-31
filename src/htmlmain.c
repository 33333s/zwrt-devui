/*
 * htmlmain.c - HTML UI shell. The program is fixed; the UI lives in
 * /data/plugins/zwrt-devui/ui
 * as plain HTML/CSS. Each *.html (except menu.html) is a swipeable page;
 * {{TOKENS}} are filled from the zwrt-datad snapshot. Touch swipes pages and
 * taps fire anchor actions (href="act:..."). Power key: short = backlight,
 * long = the menu.html overlay.
 *
 * SPDX-License-Identifier: MIT
 */
#include "drm_disp.h"
#include "data.h"
#include "json.h"
#include "touch_input.h"
#include "key_input.h"
#include "backlight.h"
#include "devui_ext.h"
#include "selfcheck.h"
#include "psy_path.h"
#include "panel_policy.h"
#include "hold_confirm.h"
#include "qr.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <glob.h>
#include <poll.h>
#include <sys/inotify.h>
#include <math.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

extern void        html_view_init(uint16_t *fb, int w, int h, int pitch_px, int rotate, const char *font_path);
extern void        html_view_set_uidir(const char *dir);
extern void        html_view_set_rotate(int rotate);
extern int         html_view_render_html(const char *html);
extern int         html_view_render_to(uint16_t *buf, const char *html);
extern int         html_view_render_to_scroll(uint16_t *buf, const char *html, int scroll);
extern void        html_view_target_begin(uint16_t *buf, int scroll);
extern void        html_view_target_end(void);
extern const char *html_view_click(float x, float y);
extern int         html_view_rect(const char *sel, int *x, int *y, int *w, int *h);
extern int         html_view_rect_nth(const char *sel, int idx, int *x, int *y, int *w, int *h);
extern void        html_view_polyline(int x, int y, int w, int h, const int *vals, int n,
                                      int vmin, int vmax, int r, int g, int b, int thick, int fill_a);
extern void        html_view_set_scroll(int y);
extern void        html_view_set_clip_top(int y);
extern void        html_view_fill_rect(int x, int y, int w, int h, int r, int g, int b, int a);
extern void        html_view_fill_poly(const int *xs, const int *ys, int n, int r, int g, int b, int a);
extern void        html_view_fill_round_rect(int x, int y, int w, int h, int rad, int r, int g, int b, int a);
extern void        html_view_fill_circle(float cx, float cy, float rad, int r, int g, int b, int a);
extern void        html_view_line(float x0, float y0, float x1, float y1, float th, int r, int g, int b, int a);
extern void        html_view_round_rect_aa(float x, float y, float w, float h, float rad, float th,
                                           int r, int g, int b, int a);
extern void        html_view_arc(float cx, float cy, float rad, float th, float a0, float a1,
                                 int r, int g, int b, int a);
extern int         html_view_text_width_px(const char *text, int size);
extern void        html_view_text_bounds_px(const char *text, int size, int *x0, int *y0, int *x1, int *y1);
extern void        html_view_draw_text_px(int x, int y, const char *text, int size, int bold,
                                          int r, int g, int b, int a);
extern void        html_view_draw_text_contrast_px(int x, int y, const char *text, int size, int bold,
                                                   int dr, int dg, int db, int lr, int lg, int lb, int a);
extern int         html_view_render_tall(uint16_t *buf, const char *html, int bufh);
extern int         html_view_render_overlay(const char *html);
extern int         html_view_load_wallpaper(const char *path, int dim, int blur);
extern void        html_view_set_glass_blur(int blur);
extern void        html_view_bg_copy(const uint16_t *dst, const uint16_t *src);
extern void        html_view_bg_drop(const uint16_t *buf);
extern int         html_view_bg_fix_row(const uint16_t *src, uint16_t *row, int y, int x0, int n, int ox, int oy);
extern int         html_view_wallpaper_on(void);
extern int         html_view_wallpaper_rect(int x, int y, int w, int h);
extern unsigned    html_view_glass_ink(unsigned rgb);
extern int         html_view_wallpaper_light(int x, int y, int w, int h);
extern void        html_view_set_glass(int clear);
extern void        html_view_set_glass_tint(int r, int g, int b);
extern const uint16_t *html_view_wallpaper_row(int y);
extern void        html_view_set_text_adapt(int on);
extern unsigned    html_view_adapt_color(int x, int y, int w, int h, unsigned rgb);
extern void        html_view_glass_rect(int x, int y, int w, int h, int rad);
extern int         html_view_live_frames(void);
extern int         html_view_live_on(void);
extern void        html_view_live_start(unsigned now);
extern void        html_view_live_freeze(void);
extern int         html_view_live_poll(unsigned now, int *y0, int *y1);
extern int         html_view_live_wait(unsigned now);
extern void        html_view_live_snap(const uint16_t *buf);
extern void        html_view_live_snap_next(void);
extern void        html_view_live_snap_put(const uint16_t *dst);
extern void        html_view_live_fix_row(uint16_t *row, int y);
static void        maybe_dump_fb(drm_disp_t *d);

/* Install directory: the folder the binary runs from when it holds ui/, else
 * the default. An install the old plugin made under /data/plugins/zwrt-devui
 * therefore keeps its pages and settings. UI_DIR given at build time (the host
 * preview) pins the UI folder. */
#define DEVUI_DEFAULT_DIR "/data/plugins/zwrt-devui"
#ifdef UI_DIR
static const char g_fixed_ui_dir[] = UI_DIR;   /* copied now: UI_DIR is redefined below */
#define DEVUI_FIXED_UI_DIR g_fixed_ui_dir
#undef UI_DIR
#endif
static char g_app_dir[160] = DEVUI_DEFAULT_DIR;
static char g_ui_dir[176];
static char g_functions_dir[192];
static char g_device_file[192], g_conf_file[192], g_signal_cache_file[192], g_lockpin_file[192];
static char g_wp_file[192], g_wp_conf_file[192], g_wp_live_file[192];
#define UI_DIR g_ui_dir
#define FUNCTIONS_DIR g_functions_dir

static void paths_init(void)
{
    char exe[160], ui[176];
    struct stat st;
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n > 0) {
        char *slash;
        exe[n] = 0;
        slash = strrchr(exe, '/');
        if (slash && slash != exe) {
            *slash = 0;
            snprintf(ui, sizeof ui, "%s/ui", exe);
            if (stat(ui, &st) == 0 && S_ISDIR(st.st_mode))
                snprintf(g_app_dir, sizeof g_app_dir, "%s", exe);
        }
    }
#ifdef DEVUI_FIXED_UI_DIR
    snprintf(g_ui_dir, sizeof g_ui_dir, "%s", DEVUI_FIXED_UI_DIR);
#else
    snprintf(g_ui_dir, sizeof g_ui_dir, "%s/ui", g_app_dir);
#endif
    snprintf(g_functions_dir, sizeof g_functions_dir, "%s/functions", g_ui_dir);
    snprintf(g_device_file, sizeof g_device_file, "%s/.device", g_app_dir);
    snprintf(g_conf_file, sizeof g_conf_file, "%s/devui.conf", g_app_dir);
    snprintf(g_signal_cache_file, sizeof g_signal_cache_file, "%s/signal.cache", g_app_dir);
    snprintf(g_lockpin_file, sizeof g_lockpin_file, "%s/.lockpin", g_ui_dir);
    snprintf(g_wp_file, sizeof g_wp_file, "%s/wallpaper.jpg", g_app_dir);
    snprintf(g_wp_conf_file, sizeof g_wp_conf_file, "%s/wallpaper.conf", g_app_dir);
    snprintf(g_wp_live_file, sizeof g_wp_live_file, "%s/wallpaper.live", g_app_dir);
}
#define UI_FONT "/usr/ui/fonts/ZTEZhengYuan.ttf"

/* The rootfs is read-only and the vendor font is thin at small sizes, so allow
 * an override via the DEVUI_FONT env var. Falls back to UI_FONT (with a log
 * line) when the override is unset or unreadable. */
static const char *resolve_ui_font(void)
{
    const char *env = getenv("DEVUI_FONT");
    if (env && *env) {
        if (access(env, R_OK) == 0) return env;
        fprintf(stderr, "DEVUI_FONT=%s unreadable, using %s\n", env, UI_FONT);
    }
    return UI_FONT;
}
#define DATAD_HTTP_ADDR "127.0.0.1"
#define DATAD_HTTP_PORT 9460
#define DATAD_HTTP_TIMEOUT_MS 300

static volatile sig_atomic_t g_run = 1;
static void on_sig(int s) { (void)s; g_run = 0; }

static uint32_t millis(void)
{
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

#define TEMPLATE_CACHE_CAP 8
#define PAGE_HTML_CACHE_CAP 1048576

struct template_cache_entry {
    char path[320];
    long long mtime_ns;
    char *content;
    int used;
};

static struct template_cache_entry g_tmpl_cache[TEMPLATE_CACHE_CAP];
static int g_tmpl_next;

/* ---- palette ----
 * The U30 Pro screen palette: light text on a dark navy page, with a primary
 * accent (a) and a second accent (b: 5G badge, uplink) per theme. */
static const struct { const char *name, *cls; unsigned a, b; } g_themes[] = {
    { "海洋",   "th-ocean",  0x38D0FF, 0xFF7AC8 },
    { "极光",   "th-aurora", 0x4ADE80, 0xFFC857 },
    { "日落",   "th-sunset", 0xFF9F43, 0x6C8CFF },
    { "紫罗兰", "th-violet", 0xA78BFA, 0x2DD4BF },
};
#define NTHEMES ((int)(sizeof g_themes / sizeof g_themes[0]))
#define C_TXT   0xF2F6FAu
#define C_DIM   0x93A4B8u
#define C_FAINT 0x56677Au
#define C_OK    0x4ADE80u
#define C_WARN  0xFBBF24u
#define C_BAD   0xF87171u
#define C_BAR   0x070C15u   /* status bar = top of the page background (style.css) */
#define RGB3(c) (int)((c) >> 16 & 255), (int)((c) >> 8 & 255), (int)((c) & 255)

/* ---- pages / theme ---- */
static char g_pages[24][288];
static int  g_npages, g_cur;
static char g_subpage[64];       /* non-empty = a second-level page under ui/subpages */
static char g_subpage_path[300];
static int  g_theme;      /* index into g_themes */
static int  g_show_key;   /* reveal WiFi password (default hidden) */
static int  g_show_cellid; /* reveal NR Cell ID (default hidden) */
static int  g_show_imei;   /* reveal IMEI (default hidden) */
static int  g_speed_bits = 1; /* 1 = Mbps (bit rate), 0 = MB/s (byte rate) */

static unsigned theme_a(void) { return g_themes[g_theme].a; }
static unsigned theme_b(void) { return g_themes[g_theme].b; }

/* ---- device model ----
 * The U60 Pro (MU5250) and the TopFlow (MU5252) share the panel, touch and
 * power key, but not the features: the TopFlow has three modems, link
 * aggregation and fan / liquid cooling, and no reverse charging or USB
 * tethering. The model comes from datad's device.api_template. The last one
 * seen is kept in a dotfile so the right pages show from the first frame after
 * a reboot; DEVUI_DEVICE=mu5250|mu5252 overrides both.
 *
 * Pages follow the model by file name: NN-name.<tag>.html is shown only on
 * that model and replaces NN-name.html there (tag mu5250 or mu5252). The same
 * holds for subpages/<name>.<tag>.html. */
enum { DEV_U60 = 0, DEV_TOPFLOW };
static int g_dev = DEV_U60;
static int g_dev_forced;
#define DEVICE_FILE g_device_file

static int dev_is_tf(void) { return g_dev == DEV_TOPFLOW; }
static const char *dev_tag(void) { return dev_is_tf() ? "mu5252" : "mu5250"; }
static int dev_from_name(const char *s)
{
    return s && (!strcasecmp(s, "mu5252") || !strcasecmp(s, "topflow")) ? DEV_TOPFLOW : DEV_U60;
}

static void device_init(void)
{
    const char *env = getenv("DEVUI_DEVICE");
    char line[32] = "";
    if (env && env[0]) {
        g_dev = dev_from_name(env);
        g_dev_forced = 1;
        return;
    }
    FILE *fp = fopen(DEVICE_FILE, "r");
    if (fp) {
        if (fgets(line, sizeof line, fp)) line[strcspn(line, "\r\n")] = 0;
        fclose(fp);
    }
    g_dev = dev_from_name(line);
}

/* Apply the model datad reports. Returns 1 when it changed. */
static int device_update(const char *model_tag)
{
    int dev;
    if (g_dev_forced || !model_tag || !model_tag[0]) return 0;
    dev = dev_from_name(model_tag);
    if (dev == g_dev) return 0;
    g_dev = dev;
    FILE *fp = fopen(DEVICE_FILE, "w");
    if (fp) { fprintf(fp, "%s\n", dev_tag()); fclose(fp); }
    return 1;
}

/* <body> class: "dark" keeps generated markup's .dark selectors, plus the
 * palette and the model (dev-mu5250 / dev-mu5252) */
static const char *theme_body_class(void)
{
    static char cls[64];
    snprintf(cls, sizeof cls, "dark %s dev-%s%s", g_themes[g_theme].cls, dev_tag(),
             html_view_wallpaper_on() ? " wp" : "");
    return cls;
}
static int  g_show_batpct = 1; /* show percent text inside status battery */
static int  g_show_sbspeed;    /* show down/up rates in the status bar */
static int  g_text_adapt = 1;  /* text colour follows the background under it */
static long g_stat_rx, g_stat_tx;   /* bytes/s, for the status bar */
static int  g_charging;   /* set from snapshot; drives charge animation cadence */
static int  g_stat_bat, g_stat_sig, g_stat_lowbat;
static char g_stat_time[8], g_stat_gen[8];
static unsigned g_phase;  /* animation tick (battery charge sweep) */
static int  g_charge_boot; /* power-off charging boot: full-screen charging UI */
static int  g_scroll;     /* current page vertical scroll offset */
static int  g_page_h;     /* last rendered page content height */
static int  g_autooff_ms; /* auto screen-off timeout, 0 = never */
static int  g_refresh_ms = 1000; /* state refresh interval, 0 = paused */
static int  g_sig_read;   /* ML1/raw signaling read switch */
static int  g_sig_parse;  /* decoded LTE/NR signaling parse switch + page visibility */
/* The two signalling switches (高级设置: 读取信令, 解析信令) drive datad: its modem API (sigweb) or the public datad's
 * DIAG neighbour collector.  Plain OpenWrt has neither: the modem service (u60pro-celld) keeps the neighbour list by
 * itself and has no "neighbor.set", and nothing decodes signalling, so both switches did nothing there but empty the
 * signalling cards.  There they stay off and out of sight: no 高级设置 card, no 信令读取 tile, no 01a-cell.html. */
#ifdef DEVUI_PLAIN_OPENWRT
#define SIG_SETTINGS 0
#else
#define SIG_SETTINGS 1
#endif
static int  g_neighbor_open; /* expand neighbor-cell list on the first signal page */
static int  g_saved_bright = -1; /* persisted backlight level, -1 = none yet */
static int  g_auto_bright;        /* TopFlow: follow the ambient light sensor */
enum { ST_STATE_MISSING = 0, ST_STATE_IDLE, ST_STATE_RUNNING, ST_STATE_DONE, ST_STATE_FAIL };
/* better-speedtest: the OpenWrt package installs /usr/bin/better-speedtest (and links the plugin path to it); the ZTE
 * firmware's plugin keeps it under /data/plugins.  The paths are macros the host tests set to a scratch directory. */
#ifndef SPEEDTEST_BIN_PRIMARY
#define SPEEDTEST_BIN_PRIMARY "/usr/bin/better-speedtest"
#endif
#ifndef SPEEDTEST_BIN_FALLBACK
#define SPEEDTEST_BIN_FALLBACK "/data/plugins/better-speedtest/better-speedtest"
#endif
#ifndef SPEEDTEST_LOG
#define SPEEDTEST_LOG "/tmp/better-speedtest.log"
#endif
#ifndef SPEEDTEST_LOOP_FLAG
#define SPEEDTEST_LOOP_FLAG "/tmp/better-speedtest.loop"
#endif
#ifndef SPEEDTEST_LOOP_PID
#define SPEEDTEST_LOOP_PID "/tmp/better-speedtest.loop.pid"
#endif
/* the parameters of the run in progress, read by the web page (u60pro.speedtest status: params) */
#ifndef SPEEDTEST_META
#define SPEEDTEST_META "/tmp/better-speedtest.meta.json"
#endif
/* the last results, newest first, shared with the web page (u60pro.speedtest writes and reads the same file) */
#ifndef SPEEDTEST_HIST
#define SPEEDTEST_HIST "/tmp/better-speedtest.history.json"
#endif
/* the nodes of every source as `better-speedtest nodes --src all` lists them: the web page's cache */
#ifndef SPEEDTEST_NODES
#define SPEEDTEST_NODES "/tmp/better-speedtest.nodes.all.json"
#endif
/* the project the speed test comes from, named on the page */
#define SPEEDTEST_REPO "github.com/Gaimoydev/better-speedtest"
static char g_st_src[16] = "auto";
static char g_st_dir[8] = "both";
static int  g_st_dur = 15;
static int  g_st_multi = 1;    /* 1 = one source, 4 = the four best sources at once (--multi 4) */
static int  g_st_state = ST_STATE_MISSING;
static int  g_st_installed = -1;
static int  g_st_have_result;
static uint32_t g_st_poll_at;
static char g_st_phase[24], g_st_msg[160], g_st_err[160];
static char g_st_node[96], g_st_source[32], g_st_carrier[32], g_st_city[32], g_st_ulmsg[96];
static double g_st_cur_mbps, g_st_cur_peak;
static unsigned g_st_samples;      /* samples read from the log: one more is drawn even where the speed is the same */
static int  g_st_starting;         /* started here and not seen yet, at g_st_start_at: not a run that ended */
static uint32_t g_st_start_at;
#define ST_START_MS 2000
static double g_st_dl_avg, g_st_dl_peak, g_st_ul_avg, g_st_ul_peak, g_st_ping, g_st_jitter;
static int  g_st_have_ping;        /* the ping is known (before the result: from the line that names the node) */
static char g_st_run_node[96];     /* the node of the run in progress */
static int  g_st_conns_dl, g_st_conns_ul;
static int  g_st_log_done;         /* the log ends with DONE: nothing more comes */
static char g_st_pick[112];        /* the node to test with (--node), "" = the best one; not kept over a restart */
static int  g_st_picked;           /* source or node chosen after the last result: the row shows the choice again */
#define ST_HIST 48
static int g_st_dl_hist[ST_HIST], g_st_ul_hist[ST_HIST], g_st_dl_n, g_st_ul_n;
static int g_last_clock_min = -1;       /* HH:MM changes only once per minute */
static char g_render_html_cache[PAGE_HTML_CACHE_CAP];
static size_t g_render_html_cache_len;
static char g_render_html_cache_path[320];
static int g_render_html_cache_scroll;
static int g_render_html_cache_modal;
static long g_render_html_cache_sms_open;
static int g_render_html_cache_lock;
static long long g_render_html_cache_css_mtime = -1;
/* The page raster before native overlays: a cache hit restores it, so overlays
 * with alpha (ring tracks, glass discs) are not blended onto the last frame. */
static uint16_t g_render_base[320 * 480];
static int g_render_quiet;   /* render() leaves the panel alone (transition snapshots) */
static long long g_pages_dir_mtime = -1;
static uint32_t g_pages_scan_at;
static int normalize_refresh_ms(int ms);

/* ---- page-2 aux state, cached (-1 = unknown). Wi-Fi switches go through
 * datad (wifi.set_module / wifi.radio.set) and read back from wifi.state, which
 * knows the U60 Pro AP layouts the firmware can actually start; only when datad
 * is unreachable do we fall back to `ifconfig wlanN up/down` + operstate
 * (wlan0=main 2.4G, wlan2=main 5G). PSM = `iw power_save`, persisted via a
 * self-written /etc/hotplug.d/iface/99-disable-powersave script that re-applies
 * the chosen mode on every ifup (so power_save=on sticks across
 * reconnect/reboot). The DHCP pool is computed live from uci. Toggles flip
 * optimistically and hold for a moment; a throttle reconciles. */
static int  g_w24 = -1, g_w5 = -1, g_w6 = -1, g_wpsm = -1;
static int  g_dps = -1;   /* power direct-supply mode (/state power.direct_supply), -1 unknown */
static uint32_t g_wifi_hold_until, g_dps_hold_until;   /* optimistic toggle hold */
/* TopFlow cooling and aggregation (/state cooling / aggregation). A tap sets
 * the value at once and holds it until datad has applied it. Turning
 * aggregation off drops the bonded link, so the first tap only arms it. */
static char g_fan_mode[16], g_liq_mode[16];
static int  g_agg_on = -1;
static uint32_t g_fan_hold_until, g_liq_hold_until, g_agg_hold_until, g_agg_armed_until;
/* main AP config from datad wifi.status: /state no longer carries the password */
static struct { char ssid[64], key[64]; } g_wifi_cfg[3];
static int  g_adb_pending = -1; /* optimistic ADB state while USB re-enumerates */
static int  g_usb_net = -1;     /* Type-C network sharing composition active */
static int  g_typec_source = -1; /* 1 = reverse charge peer, 0 = charge U60 */
/* plain OpenWrt: reverse charging and the USB network function as the snapshot has them, and what a tap asked
 * for until the service follows (or the hold runs out) */
static int  g_pb_on = -1, g_pb_pending = -1, g_pb_blocked, g_pb_busy;
static uint32_t g_pb_tap;
static int  g_nfc_on = -1, g_nfc_pending = -1;     /* the NFC switch of the wireless service, the same way */
static char g_usbmode[8], g_usbmode_pending[8], g_usbdir[4], g_usbdir_pending[4];
static uint32_t g_usbdir_until;
static uint32_t g_pb_until, g_usbmode_until, g_nfc_until;
static int  g_cl_pending;                            /* an unlock of the cell lock on its way */
static uint32_t g_cl_until;
static uint32_t g_ota_confirm_until;   /* "restart now" was tapped once: a second tap before this restarts */
static uint32_t g_ota_hold_until;      /* an update was just asked for: the card says so until the updater does */
static int g_ota_wipe;                 /* the update on offer does not keep the settings: web page only */
static int  g_typec_attached = -1;
static int  g_usb_net_pending = -1;
static int  g_typec_pending = -1;
static uint32_t g_usb_net_until, g_typec_until;
static char g_dhcp_pool[80];
/* currently WiFi-associated client MACs (lowercased, comma-joined). DHCP leases
 * linger after a device leaves, so the device list filters against this (live
 * station dump) to match the vendor's "only connected" behavior. */
static char g_assoc_macs[640];
static int  g_assoc_known;

/* Is this MAC currently connected (Wi-Fi STA or active wired/USB bridge port)? */
static int mac_assoc(const char *mac)
{
    if (!mac || !mac[0]) return 0;
    if (!g_assoc_known) return 1;     /* first sample not yet collected */
    if (!g_assoc_macs[0]) return 0;   /* known empty: 0 connected devices */
    char lc[24]; int j = 0;
    for (const char *p = mac; *p && j < 23; p++) {
        char c = *p; if (c >= 'A' && c <= 'Z') c += 32; lc[j++] = c;
    }
    lc[j] = 0;
    return strstr(g_assoc_macs, lc) != NULL;
}

static int read_long_path(const char *path, long *out)
{
    FILE *fp = fopen(path, "r");
    if (!fp) return 0;
    long v;
    int ok = fscanf(fp, "%ld", &v) == 1;
    fclose(fp);
    if (!ok) return 0;
    *out = v;
    return 1;
}

static int read_line_path(const char *path, char *out, size_t cap)
{
    FILE *fp = fopen(path, "r");
    size_t n;
    if (!fp || cap == 0) { if (fp) fclose(fp); return 0; }
    if (!fgets(out, (int)cap, fp)) { fclose(fp); return 0; }
    fclose(fp);
    n = strcspn(out, "\r\n");
    out[n] = 0;
    return 1;
}

static int boot_is_nonsilent(void)
{
    char cmdline[2048];
    FILE *fp = fopen("/proc/cmdline", "r");
    if (!fp) return 0;
    size_t n = fread(cmdline, 1, sizeof cmdline - 1, fp);
    fclose(fp);
    cmdline[n] = 0;
    return strstr(cmdline, "silent_boot.mode=nonsilent") != NULL;
}

static int read_mode_main_state(char *out, size_t cap)
{
    FILE *fp = fopen("/etc/config/zwrt_zte_mc_tmp", "r");
    char line[256];
    if (!fp || cap == 0) { if (fp) fclose(fp); return 0; }
    while (fgets(line, sizeof line, fp)) {
        if (!strstr(line, "option mode_main_state")) continue;
        char *q = strchr(line, '\'');
        if (!q) continue;
        char *e = strchr(q + 1, '\'');
        if (!e) continue;
        size_t n = (size_t)(e - (q + 1));
        if (n >= cap) n = cap - 1;
        memcpy(out, q + 1, n);
        out[n] = 0;
        fclose(fp);
        return 1;
    }
    fclose(fp);
    return 0;
}

static int boot_is_charge_mode(void)
{
    char mode[64];
#ifdef DEVUI_PLAIN_OPENWRT
    {
        const char *cf = getenv("DEVUI_CHARGE_FILE");
        return access(cf && cf[0] ? cf : "/var/run/u60pro-charge-mode", F_OK) == 0;
    }
#endif
    if (read_mode_main_state(mode, sizeof mode)) {
        if (!strncmp(mode, "mode_power_off_", 15)) return 1;
        if (!strcmp(mode, "mode_power_on") || !strcmp(mode, "mode_power_on_charger")) return 0;
    }
    return !boot_is_nonsilent();
}

/* The time zone of the system for a libc that does not read OpenWrt's /etc/TZ by itself (this program is linked
 * statically against its own): TZ from that file, looked at again every half minute so that a change in LuCI shows. */
static void local_tz_refresh(time_t now)
{
#ifdef DEVUI_PLAIN_OPENWRT
    static time_t last;
    static char cur[64];
    char tz[64] = "";
    FILE *fp;
    size_t n;
    if (last && now - last < 30 && now >= last) return;
    last = now;
    fp = fopen("/etc/TZ", "r");
    if (!fp) return;
    if (!fgets(tz, sizeof tz, fp)) tz[0] = 0;
    fclose(fp);
    n = strcspn(tz, "\r\n");
    tz[n] = 0;
    if (!tz[0] || !strcmp(tz, cur)) return;
    snprintf(cur, sizeof cur, "%s", tz);
    setenv("TZ", cur, 1);
    tzset();
#else
    (void)now;
#endif
}

#ifndef DEVUI_PLAIN_OPENWRT
static int boot_has_external_power(void)
{
    long v;
    char st[32], pp[256];
    if (read_long_path(psy_path(pp, sizeof pp, "usb", "online"), &v) && v != 0) return 1;
    if (read_long_path("/sys/class/power_supply/charger_zte/present_mbb", &v) && v != 0) return 1;
    if (read_long_path("/sys/class/power_supply/type-c_zte/present_mbb", &v) && v != 0) return 1;
    if (read_line_path(psy_path(pp, sizeof pp, "battery", "status"), st, sizeof st)) {
        if (!strcmp(st, "Charging") || !strcmp(st, "Full")) return 1;
    }
    if (read_long_path("/sys/class/power_supply/charger_zte/status_mbb", &v) && v == 1) return 1;
    if (read_long_path("/sys/class/power_supply/battery_zte/status_mbb", &v) && v == 1) return 1;
    if (read_long_path("/sys/class/power_supply/statistics_zte/batt_status", &v) && v == 1) return 1;
    return 0;
}
#endif

/* ---- screen lock (4-digit PIN) ---- */
static char g_pin[8];        /* stored PIN ("" = lock disabled) */
static int  g_lock_state;    /* 0=normal, 1=locked preview, 2=setup pad, 3=unlock pad */
static char g_pin_entry[8];  /* digits typed so far */
static int  g_lock_err;      /* 1 = show the unlock-pad error message */
static char g_pin_first[8];  /* setting a PIN: what was typed the first time ("" = that is being typed) */
static int  g_pin_miss;      /* the second time differed: said until the next key */
static uint32_t g_pin_turn_at;

/* "x.mu5252.html" -> "mu5252"; "x.html" -> "" */
static void page_model_tag(const char *name, char *tag, size_t cap)
{
    size_t l = strlen(name);
    const char *dot;
    tag[0] = 0;
    if (l <= 5) return;
    for (dot = name + l - 6; dot > name && *dot != '.'; dot--) {}
    if (dot > name && *dot == '.') {
        size_t n = (size_t)(name + l - 5 - (dot + 1));
        /* only model names (two letters, four digits) count as a tag */
        if (n < 6 || n >= cap || !isalpha((unsigned char)dot[1]) || !isalpha((unsigned char)dot[2]))
            return;
        for (size_t k = 2; k < 6; k++)
            if (!isdigit((unsigned char)dot[1 + k])) return;
        memcpy(tag, dot + 1, n);
        tag[n] = 0;
    }
}

/* Is name for this model, and not replaced by a model-specific copy in dir? */
static int page_for_model(const char *dir, const char *name)
{
    char tag[16], path[320];
    size_t l = strlen(name);
    page_model_tag(name, tag, sizeof tag);
    if (tag[0]) return !strcasecmp(tag, dev_tag());
    snprintf(path, sizeof path, "%s/%.*s.%s.html", dir, (int)(l - 5), name, dev_tag());
    return access(path, F_OK) != 0;
}

static void scan_pages(void)
{
    g_npages = 0;
    DIR *dp = opendir(UI_DIR);
    if (!dp) return;
    char names[24][64]; int n = 0;
    struct dirent *de;
    while ((de = readdir(dp)) && n < 24) {
        size_t l = strlen(de->d_name);
        if (de->d_name[0] != '.' &&
            l > 5 && strcmp(de->d_name + l - 5, ".html") == 0 &&
            strcmp(de->d_name, "menu.html") != 0 &&
            strcmp(de->d_name, "lockscreen.html") != 0) {
            if ((!SIG_SETTINGS || !g_sig_parse) && strcmp(de->d_name, "01a-cell.html") == 0)
                continue;
            if (!page_for_model(UI_DIR, de->d_name))
                continue;
            strncpy(names[n], de->d_name, 63); names[n][63] = 0; n++;
        }
    }
    closedir(dp);
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (strcmp(names[i], names[j]) > 0) {
                char t[64]; strcpy(t, names[i]); strcpy(names[i], names[j]); strcpy(names[j], t);
            }
    for (int i = 0; i < n; i++)
        snprintf(g_pages[i], sizeof g_pages[i], "%s/%s", UI_DIR, names[i]);
    g_npages = n;
}

static void rescan_pages_keep_current(void)
{
    char cur_name[64];

    cur_name[0] = 0;
    if (g_npages > 0 && g_cur >= 0 && g_cur < g_npages) {
        const char *base = strrchr(g_pages[g_cur], '/');
        snprintf(cur_name, sizeof cur_name, "%s", base ? base + 1 : g_pages[g_cur]);
    }

    scan_pages();
    if (g_npages <= 0) {
        g_cur = 0;
        return;
    }
    if (cur_name[0]) {
        for (int i = 0; i < g_npages; i++) {
            const char *base = strrchr(g_pages[i], '/');
            const char *name = base ? base + 1 : g_pages[i];
            if (!strcmp(name, cur_name)) {
                g_cur = i;
                return;
            }
        }
    }
    if (g_cur >= g_npages) g_cur = g_npages - 1;
    if (g_cur < 0) g_cur = 0;
}

/* ---- value formatting ---- */
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static void fmt_bytes(char *o, size_t n, long b) {
    if (b >= 1024L * 1024 * 1024) snprintf(o, n, "%.2f GB", b / 1073741824.0);
    else                          snprintf(o, n, "%.1f MB", b / 1048576.0);
}
/* today's traffic: from a few bytes to a few GB (the month's own figure keeps its MB / GB) */
static void fmt_day_bytes(char *o, size_t n, double b) {
    if (b < 0) b = 0;
    if (b >= 1073741824.0)   snprintf(o, n, "%.2f GB", b / 1073741824.0);
    else if (b >= 1048576.0) snprintf(o, n, "%.1f MB", b / 1048576.0);
    else if (b >= 1024.0)    snprintf(o, n, "%.0f KB", b / 1024.0);
    else                     snprintf(o, n, "%.0f B", b);
}
static void fmt_uptime(char *o, size_t n, long s) {
    long d = s / 86400; s %= 86400;
    snprintf(o, n, "%ldd %02ld:%02ld:%02ld", d, s / 3600, (s / 60) % 60, s % 60);
}
static void fmt_uptime_s(char *o, size_t n, long s) {   /* compact, for the grid */
    long d = s / 86400, hh = (s % 86400) / 3600, mm = (s % 3600) / 60;
    if (d > 0)       snprintf(o, n, "%ld天%ld小时", d, hh);
    else if (hh > 0) snprintf(o, n, "%ld小时%ld分", hh, mm);
    else             snprintf(o, n, "%ld分", mm);
}
/* compact speed for the status bar: 3.0M / 80K / 224B */
static void fmt_speed_c(char *o, size_t n, long bps) {
    if (bps >= 1024 * 1024) snprintf(o, n, "%.1fM", bps / 1048576.0);
    else if (bps >= 1024)   snprintf(o, n, "%.0fK", bps / 1024.0);
    else                    snprintf(o, n, "%ldB", bps);
}
/* Single speed value with unit, honoring the bit/byte-rate setting (matches the
 * status-bar units): bits=1 -> bps/Kbps/Mbps/Gbps (SI 1000),
 * bits=0 -> B/s/KB/s/MB/s/GB/s (binary 1024, matching fmt_bytes). */
static void fmt_speed_u(char *o, size_t n, long bps, int bits)
{
    if (bps < 0) bps = 0;
    if (bits) {
        double v = bps * 8.0;
        if (v < 999.5) snprintf(o, n, "%.0f bps", v);
        else if (v < 999.5e3) {
            double k = v / 1e3;
            snprintf(o, n, k >= 10.0 ? "%.0f Kbps" : "%.1f Kbps", k);
        } else if (v < 999.5e6) {
            double m = v / 1e6;
            snprintf(o, n, m >= 10.0 ? "%.0f Mbps" : "%.1f Mbps", m);
        } else {
            double g = v / 1e9;
            snprintf(o, n, g >= 10.0 ? "%.1f Gbps" : "%.2f Gbps", g);
        }
    } else {
        double v = (double)bps;
        if (v < 1023.5) snprintf(o, n, "%.0f B/s", v);
        else if (v < 1023.5 * 1024.0) {
            double k = v / 1024.0;
            snprintf(o, n, k >= 10.0 ? "%.0f KB/s" : "%.1f KB/s", k);
        } else if (v < 1023.5 * 1048576.0) {
            double m = v / 1048576.0;
            snprintf(o, n, m >= 10.0 ? "%.0f MB/s" : "%.1f MB/s", m);
        } else {
            double g = v / 1073741824.0;
            snprintf(o, n, g >= 10.0 ? "%.1f GB/s" : "%.2f GB/s", g);
        }
    }
}

/* ---- {{key}} template substitution ---- */
struct kv { const char *k; const char *v; };
static void html_esc(char *dst, size_t cap, const char *src);
static int signal_value_present(const char *s);

static char *apply_template(const char *tmpl, struct kv *t, int n)
{
    static char out[1048576];
    size_t o = 0;
    for (const char *p = tmpl; *p && o < sizeof(out) - 1; ) {
        if (p[0] == '{' && p[1] == '{') {
            const char *end = strstr(p + 2, "}}");
            if (end) {
                int kl = (int)(end - (p + 2));
                const char *v = "";
                for (int i = 0; i < n; i++)
                    if ((int)strlen(t[i].k) == kl && strncmp(t[i].k, p + 2, kl) == 0) { v = t[i].v; break; }
                size_t vl = strlen(v);
                if (o + vl < sizeof(out) - 1) { memcpy(out + o, v, vl); o += vl; }
                else {
                    size_t room = sizeof(out) - 1 - o;
                    if (room) memcpy(out + o, v, room);
                    o = sizeof(out) - 1;
                    out[o] = 0;
                    break;
                }
                p = end + 2;
                continue;
            }
        }
        out[o++] = *p++;
    }
    out[o] = 0;
    return out;
}

static char *read_file(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    if (!buf) { fclose(fp); return NULL; }
    for (;;) {
        if (n + 1 >= cap) {
            size_t ncap = cap * 2;
            char *nbuf = realloc(buf, ncap);
            if (!nbuf) { free(buf); fclose(fp); return NULL; }
            buf = nbuf; cap = ncap;
        }
        size_t r = fread(buf + n, 1, cap - n - 1, fp);
        n += r;
        if (r == 0) break;
    }
    if (ferror(fp)) { free(buf); fclose(fp); return NULL; }
    buf[n] = 0; fclose(fp);
    return buf;
}

static long long file_mtime_ns(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    return (long long)st.st_mtime * 1000000000LL + (long long)st.st_mtim.tv_nsec;
}

/* Wallpaper and glass: wallpaper.jpg (any format stb_image reads), or a
 * live wallpaper clip wallpaper.live (see livewp.c; the plugin writes its
 * first frame as wallpaper.jpg too), and wallpaper.conf next to the binary.
 * The plugin writes them; the glass page on the screen writes the conf too.
 * conf: glass= transparency 0-100, dim= wallpaper darkening 0-90, tint=
 * glass colour (index into g_tints), blur= glass blur 0-100, live= where the
 * clip plays: 0 nowhere (its first frame stays), 1 the lock screen, 2 the
 * lock screen and the home page. */
static const struct { const char *name; unsigned rgb; } g_tints[] = {
    { "夜蓝", 0x161E2Cu },
    { "石墨", 0x1C1C1Eu },
    { "白雾", 0xE1E8F0u },
    { "主题", 0 },          /* the theme accent, darkened */
};
#define NTINTS ((int)(sizeof g_tints / sizeof g_tints[0]))
static int g_glass = 50, g_wp_dim = 30, g_glass_tint, g_glass_blur = 50, g_wp_live = 2;
static int g_wp_gen;                  /* bumped on every wallpaper (re)load */
static long long g_wp_stamp = -2;

static unsigned tint_rgb(int k)
{
    unsigned a = theme_a();
    if (g_tints[k].rgb) return g_tints[k].rgb;
    return ((a >> 16 & 255) * 2 / 5) << 16 | ((a >> 8 & 255) * 2 / 5) << 8 | (a & 255) * 2 / 5;
}

static void apply_glass(void)
{
    html_view_set_glass(g_glass);
    html_view_set_glass_tint(RGB3(tint_rgb(g_glass_tint)));
}

static long long wallpaper_stamp(void)
{
    /* unsigned: nanoseconds times 961 do not fit, and only a change matters */
    unsigned long long a = (unsigned long long)file_mtime_ns(g_wp_file), b = (unsigned long long)file_mtime_ns(g_wp_live_file);
    return (long long)((a * 31 + b) * 31 + (unsigned long long)file_mtime_ns(g_wp_conf_file));
}

static void live_stop(void);

/* Reload when any of the files changed; returns 1 then. */
static int wallpaper_poll(void)
{
    long long stamp = wallpaper_stamp();
    int v;
    char line[64];
    if (stamp == g_wp_stamp) return 0;
    g_wp_stamp = stamp;
    g_glass = 50; g_wp_dim = 30; g_glass_tint = 0; g_glass_blur = 50; g_wp_live = 2;
    FILE *fp = fopen(g_wp_conf_file, "r");
    if (fp) {
        while (fgets(line, sizeof line, fp)) {
            if (sscanf(line, "glass=%d", &v) == 1) g_glass = clampi(v, 0, 100);
            else if (sscanf(line, "dim=%d", &v) == 1) g_wp_dim = clampi(v, 0, 90);
            else if (sscanf(line, "tint=%d", &v) == 1) g_glass_tint = clampi(v, 0, NTINTS - 1);
            else if (sscanf(line, "blur=%d", &v) == 1) g_glass_blur = clampi(v, 0, 100);
            else if (sscanf(line, "live=%d", &v) == 1) g_wp_live = clampi(v, 0, 2);
        }
        fclose(fp);
    }
    live_stop();
    apply_glass();
    const char *wp = g_wp_live && access(g_wp_live_file, R_OK) == 0 ? g_wp_live_file : NULL;
    if (!wp || !html_view_load_wallpaper(wp, g_wp_dim, g_glass_blur))
        html_view_load_wallpaper(access(g_wp_file, R_OK) == 0 ? g_wp_file : NULL, g_wp_dim, g_glass_blur);
    g_wp_gen++;
    return 1;
}

/* Settings changed on the screen: apply them and write the conf, without
 * reloading the wallpaper for our own write. */
static void wallpaper_save(void)
{
    apply_glass();
    FILE *fp = fopen(g_wp_conf_file, "w");
    if (!fp) return;
    fprintf(fp, "glass=%d\ndim=%d\ntint=%d\nblur=%d\nlive=%d\n", g_glass, g_wp_dim, g_glass_tint, g_glass_blur, g_wp_live);
    fclose(fp);
    g_wp_stamp = wallpaper_stamp();
}

static long long ui_scan_mtime_ns(void)
{
    long long a = file_mtime_ns(UI_DIR);
    long long b = file_mtime_ns(FUNCTIONS_DIR);
    if (a < 0) a = 0;
    if (b < 0) b = 0;
    return a ^ (b << 1);
}

static int rescan_pages_if_changed(void)
{
    long long mtime = ui_scan_mtime_ns();
    if (mtime < 0 || mtime == g_pages_dir_mtime) return 0;
    g_pages_dir_mtime = mtime;
    rescan_pages_keep_current();
    g_render_html_cache_len = 0;
    g_render_html_cache_path[0] = 0;
    g_render_html_cache_css_mtime = -1;
    return 1;
}

static const char *read_template_cached(const char *path)
{
    long long mtime = file_mtime_ns(path);
    if (mtime < 0) return NULL;

    for (int i = 0; i < TEMPLATE_CACHE_CAP; i++) {
        struct template_cache_entry *e = &g_tmpl_cache[i];
        if (!e->used || !e->path[0]) continue;
        if (strcmp(e->path, path) != 0) continue;

        if (e->mtime_ns == mtime && e->content) return e->content;

        char *next = read_file(path);
        if (!next) return e->content;   /* keep previous cached copy if read fails */
        free(e->content);
        e->content = next;
        e->mtime_ns = mtime;
        return e->content;
    }

    char *tmpl = read_file(path);
    if (!tmpl) return NULL;

    for (int i = 0; i < TEMPLATE_CACHE_CAP; i++) {
        if (!g_tmpl_cache[i].used) {
            snprintf(g_tmpl_cache[i].path, sizeof(g_tmpl_cache[i].path), "%s", path);
            g_tmpl_cache[i].mtime_ns = mtime;
            g_tmpl_cache[i].content = tmpl;
            g_tmpl_cache[i].used = 1;
            return g_tmpl_cache[i].content;
        }
    }

    struct template_cache_entry *e = &g_tmpl_cache[g_tmpl_next];
    free(e->content);
    snprintf(e->path, sizeof(e->path), "%s", path);
    e->mtime_ns = mtime;
    e->content = tmpl;
    e->used = 1;
    g_tmpl_next = (g_tmpl_next + 1) % TEMPLATE_CACHE_CAP;
    return e->content;
}

/* the template at path, as read last (page_html reads it just before build_kv), has that token */
static int template_uses(const char *path, const char *token)
{
    for (int i = 0; path && i < TEMPLATE_CACHE_CAP; i++) {
        const struct template_cache_entry *e = &g_tmpl_cache[i];
        if (e->used && e->content && !strcmp(e->path, path)) return strstr(e->content, token) != NULL;
    }
    return 0;
}

static int usb_pid_is(const char *needle)
{
    int ok = 0;
    char *pid = read_file("/sys/kernel/config/usb_gadget/g1/idProduct");
    if (pid) {
        ok = strstr(pid, needle) != NULL;
        free(pid);
    }
    return ok;
}

static int usb_net_has_carrier(void)
{
    int ok = 0;
    char *c = read_file("/sys/class/net/rndis0/carrier");
    if (c) { if (c[0] == '1') ok = 1; free(c); }
    c = read_file("/sys/class/net/ecm0/carrier");
    if (c) { if (c[0] == '1') ok = 1; free(c); }
    return ok;
}

static void usb_net_watchdog_stop(void)
{
    system("pid=$(cat /tmp/u60-usbnet-watchdog.pid 2>/dev/null); "
           "[ -n \"$pid\" ] && kill \"$pid\" 2>/dev/null; "
           "rm -f /tmp/u60-usbnet-watchdog.pid /tmp/u60-usbnet-enabled");
}

static void usb_net_apply_source_async(void)
{
    system("(touch /tmp/u60-typec-source /tmp/u60-usbnet-switching; "
           "date '+%F %T usbnet apply source' >>/tmp/usb.log 2>/dev/null; "
           "ubus call zwrt_bsp.powerbank set '{\"state\":0}'; "
           "sleep 1; ubus call zwrt_bsp.typec set '{\"DR_Swap\":\"device\",\"PR_Swap\":\"sink\"}'; "
           "sleep 1; echo peripheral > /sys/bus/platform/devices/a600000.ssusb/mode 2>/dev/null; "
           "/sbin/usb_composition 90B1 n n y n; "
           "for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do "
           "att=$(ubus call zwrt_bsp.typec list 2>/dev/null | grep cc_attch_state | grep -o '[0-9]' | head -1); "
           "pid2=$(cat /sys/kernel/config/usb_gadget/g1/idProduct 2>/dev/null); "
           "e=$(cat /sys/class/net/ecm0/carrier 2>/dev/null); "
           "if [ \"$att\" = \"1\" ] && { [ \"$pid2\" = \"0x90b1\" ] || [ \"$pid2\" = \"0x90B1\" ]; } && [ \"$e\" = \"1\" ]; then break; fi; "
           "sleep 1; done; "
           "if [ \"$att\" = \"1\" ] && { [ \"$pid2\" = \"0x90b1\" ] || [ \"$pid2\" = \"0x90B1\" ]; } && [ \"$e\" = \"1\" ]; then "
           "ubus call zwrt_bsp.typec set '{\"DR_Swap\":\"device\",\"PR_Swap\":\"source\"}'; "
           "sleep 1; ubus call zwrt_bsp.powerbank set '{\"state\":1}'; "
           "sleep 1; ubus call zwrt_bsp.typec set '{\"DR_Swap\":\"device\"}'; "
           "sleep 1; /sbin/usb_composition 90B1 n n y n; "
           "for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do "
           "r=$(cat /sys/class/net/rndis0/carrier 2>/dev/null); "
           "e=$(cat /sys/class/net/ecm0/carrier 2>/dev/null); "
           "if [ \"$r\" = \"1\" ] || [ \"$e\" = \"1\" ]; then break; fi; "
           "sleep 1; done; "
           "else "
           "date '+%F %T usbnet source no ecm carrier, try rndis' >>/tmp/usb.log 2>/dev/null; "
           "rm -f /tmp/u60-typec-source; "
           "/sbin/usb_composition 9057 n n y n; "
           "sleep 10; "
           "r=$(cat /sys/class/net/rndis0/carrier 2>/dev/null); "
           "e=$(cat /sys/class/net/ecm0/carrier 2>/dev/null); "
           "if [ \"$r\" != \"1\" ] && [ \"$e\" != \"1\" ]; then "
           "date '+%F %T usbnet rndis no carrier, fallback 90B1' >>/tmp/usb.log 2>/dev/null; "
           "/sbin/usb_composition 90B1 n n y n; fi; "
           "fi; "
           "rm -f /tmp/u60-usbnet-switching) >/tmp/u60-usbnet-switch.log 2>&1 &");
}

static void usb_net_apply_sink_async(void)
{
    system("(touch /tmp/u60-usbnet-switching; rm -f /tmp/u60-typec-source; "
           "date '+%F %T usbnet apply sink' >>/tmp/usb.log 2>/dev/null; "
           "ubus call zwrt_bsp.powerbank set '{\"state\":0}'; "
           "sleep 1; ubus call zwrt_bsp.typec set '{\"DR_Swap\":\"device\",\"PR_Swap\":\"sink\"}'; "
           "sleep 1; echo peripheral > /sys/bus/platform/devices/a600000.ssusb/mode 2>/dev/null; "
           "/sbin/usb_composition 9057 n n y n; "
           "sleep 10; "
           "r=$(cat /sys/class/net/rndis0/carrier 2>/dev/null); "
           "e=$(cat /sys/class/net/ecm0/carrier 2>/dev/null); "
           "if [ \"$r\" != \"1\" ] && [ \"$e\" != \"1\" ]; then "
           "date '+%F %T usbnet fallback 90B1' >>/tmp/usb.log 2>/dev/null; "
           "/sbin/usb_composition 90B1 n n y n; fi; "
           "rm -f /tmp/u60-usbnet-switching) >/tmp/u60-usbnet-switch.log 2>&1 &");
}

static void usb_power_only_apply_async(int source)
{
    if (source) {
        system("(touch /tmp/u60-typec-source /tmp/u60-usbnet-switching; "
               "date '+%F %T usbpower apply source' >>/tmp/usb.log 2>/dev/null; "
               "ubus call zwrt_bsp.typec set '{\"DR_Swap\":\"device\",\"PR_Swap\":\"source\"}'; "
               "sleep 1; ubus call zwrt_bsp.powerbank set '{\"state\":1}'; "
               "sleep 1; ubus call zwrt_bsp.typec set '{\"DR_Swap\":\"device\"}'; "
               "sleep 1; SER=$(cat /sys/kernel/config/usb_gadget/g1/strings/0x409/serialnumber 2>/dev/null); "
               "sh /sbin/usb/compositions/usb_switch 0x19d2 0x1225 mass_storage \"$SER\"; "
               "rm -f /tmp/u60-usbnet-switching) >/tmp/u60-usbnet-switch.log 2>&1 &");
    } else {
        system("(touch /tmp/u60-usbnet-switching; rm -f /tmp/u60-typec-source; "
               "date '+%F %T usbpower apply sink' >>/tmp/usb.log 2>/dev/null; "
               "ubus call zwrt_bsp.powerbank set '{\"state\":0}'; "
               "sleep 1; ubus call zwrt_bsp.typec set '{\"DR_Swap\":\"device\",\"PR_Swap\":\"sink\"}'; "
               "sleep 1; SER=$(cat /sys/kernel/config/usb_gadget/g1/strings/0x409/serialnumber 2>/dev/null); "
               "sh /sbin/usb/compositions/usb_switch 0x19d2 0x1225 mass_storage \"$SER\"; "
               "rm -f /tmp/u60-usbnet-switching) >/tmp/u60-usbnet-switch.log 2>&1 &");
    }
}

static void usb_net_watchdog_start(void)
{
    usb_net_watchdog_stop();
    system("cat >/tmp/u60-usbnet-watchdog.sh <<'EOF'\n"
           "#!/bin/sh\n"
           "touch /tmp/u60-usbnet-enabled\n"
           "echo $$ >/tmp/u60-usbnet-watchdog.pid\n"
           "while [ -f /tmp/u60-usbnet-enabled ]; do\n"
           "  if [ -f /tmp/u60-usbnet-switching ]; then sleep 2; continue; fi\n"
           "  pid=$(cat /sys/kernel/config/usb_gadget/g1/idProduct 2>/dev/null)\n"
           "  tc=$(ubus call zwrt_bsp.typec list 2>/dev/null)\n"
           "  att=$(echo \"$tc\" | grep cc_attch_state | grep -o '[0-9]' | head -1)\n"
           "  pr=$(echo \"$tc\" | grep power_role | grep -o 'source\\|sink' | head -1)\n"
           "  r=$(cat /sys/class/net/rndis0/carrier 2>/dev/null)\n"
           "  e=$(cat /sys/class/net/ecm0/carrier 2>/dev/null)\n"
            "  case \"$pid\" in 0x9057|0x90b1|0x90B1) netpid=1;; *) netpid=0;; esac\n"
            "  wantsrc=0; [ -f /tmp/u60-typec-source ] && wantsrc=1\n"
            "  rolebad=0\n"
            "  if [ \"$wantsrc\" = 1 ] && [ \"$pr\" != source ]; then rolebad=1; fi\n"
            "  if [ \"$wantsrc\" != 1 ] && [ \"$pr\" != sink ]; then rolebad=1; fi\n"
            "  if [ \"$att\" = 1 ] && { [ \"$rolebad\" = 1 ] || [ \"$netpid\" != 1 ] || { [ \"$r\" != 1 ] && [ \"$e\" != 1 ]; }; }; then\n"
            "    date '+%F %T usbnet watchdog rearm' >>/tmp/usb.log 2>/dev/null\n"
            "    touch /tmp/u60-usbnet-switching\n"
            "    if [ \"$wantsrc\" = 1 ]; then\n"
            "      ubus call zwrt_bsp.powerbank set '{\"state\":0}' >/dev/null 2>&1\n"
            "      sleep 1\n"
            "      ubus call zwrt_bsp.typec set '{\"DR_Swap\":\"device\",\"PR_Swap\":\"sink\"}' >/dev/null 2>&1\n"
            "      sleep 1\n"
            "      echo peripheral > /sys/bus/platform/devices/a600000.ssusb/mode 2>/dev/null\n"
            "      /sbin/usb_composition 90B1 n n y n >>/tmp/usb.log 2>&1\n"
            "      for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do\n"
            "        att=$(ubus call zwrt_bsp.typec list 2>/dev/null | grep cc_attch_state | grep -o '[0-9]' | head -1)\n"
            "        pid2=$(cat /sys/kernel/config/usb_gadget/g1/idProduct 2>/dev/null)\n"
            "        e=$(cat /sys/class/net/ecm0/carrier 2>/dev/null)\n"
            "        if [ \"$att\" = 1 ] && { [ \"$pid2\" = 0x90b1 ] || [ \"$pid2\" = 0x90B1 ]; } && [ \"$e\" = 1 ]; then break; fi\n"
            "        sleep 1\n"
            "      done\n"
            "      if [ \"$att\" = 1 ] && { [ \"$pid2\" = 0x90b1 ] || [ \"$pid2\" = 0x90B1 ]; } && [ \"$e\" = 1 ]; then\n"
            "      ubus call zwrt_bsp.typec set '{\"DR_Swap\":\"device\",\"PR_Swap\":\"source\"}' >/dev/null 2>&1\n"
            "      sleep 1\n"
            "      ubus call zwrt_bsp.powerbank set '{\"state\":1}' >/dev/null 2>&1\n"
            "      sleep 1\n"
            "      ubus call zwrt_bsp.typec set '{\"DR_Swap\":\"device\"}' >/dev/null 2>&1\n"
            "      sleep 1\n"
            "      /sbin/usb_composition 90B1 n n y n >>/tmp/usb.log 2>&1\n"
            "      for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do\n"
            "        r=$(cat /sys/class/net/rndis0/carrier 2>/dev/null)\n"
            "        e=$(cat /sys/class/net/ecm0/carrier 2>/dev/null)\n"
            "        if [ \"$r\" = 1 ] || [ \"$e\" = 1 ]; then break; fi\n"
            "        sleep 1\n"
            "      done\n"
            "      else\n"
            "        date '+%F %T usbnet watchdog source no ecm carrier, try rndis' >>/tmp/usb.log 2>/dev/null\n"
            "        rm -f /tmp/u60-typec-source\n"
            "        /sbin/usb_composition 9057 n n y n >>/tmp/usb.log 2>&1\n"
            "        sleep 10\n"
            "        r=$(cat /sys/class/net/rndis0/carrier 2>/dev/null)\n"
            "        e=$(cat /sys/class/net/ecm0/carrier 2>/dev/null)\n"
            "        if [ \"$r\" != 1 ] && [ \"$e\" != 1 ]; then\n"
            "          date '+%F %T usbnet watchdog rndis no carrier, fallback 90B1' >>/tmp/usb.log 2>/dev/null\n"
            "          /sbin/usb_composition 90B1 n n y n >>/tmp/usb.log 2>&1\n"
            "        fi\n"
            "      fi\n"
            "    else\n"
            "      ubus call zwrt_bsp.powerbank set '{\"state\":0}' >/dev/null 2>&1\n"
            "      ubus call zwrt_bsp.typec set '{\"DR_Swap\":\"device\",\"PR_Swap\":\"sink\"}' >/dev/null 2>&1\n"
            "      sleep 1\n"
            "      echo peripheral > /sys/bus/platform/devices/a600000.ssusb/mode 2>/dev/null\n"
            "      /sbin/usb_composition 9057 n n y n >>/tmp/usb.log 2>&1\n"
            "      sleep 10\n"
            "      r=$(cat /sys/class/net/rndis0/carrier 2>/dev/null)\n"
            "      e=$(cat /sys/class/net/ecm0/carrier 2>/dev/null)\n"
            "      if [ \"$r\" != 1 ] && [ \"$e\" != 1 ]; then\n"
            "        date '+%F %T usbnet watchdog fallback 90B1' >>/tmp/usb.log 2>/dev/null\n"
            "        /sbin/usb_composition 90B1 n n y n >>/tmp/usb.log 2>&1\n"
            "      fi\n"
            "    fi\n"
            "    rm -f /tmp/u60-usbnet-switching\n"
            "  fi\n"
            "  sleep 12\n"
            "done\n"
           "EOF\n"
           "chmod +x /tmp/u60-usbnet-watchdog.sh\n"
           "nohup /tmp/u60-usbnet-watchdog.sh >/tmp/u60-usbnet-watchdog.log 2>&1 &");
}

/* Read page-2 aux state into the cache: band on/off from netdev operstate (the
 * live truth on this firmware), PSM from `iw power_save`, and the DHCP pool
 * range computed live from uci (lan ip + start/limit offsets). One shell
 * round-trip, called on a throttle. */
static int signal_json_next_object(const char **pp, char *dst, size_t cap);

/* Band switches from datad wifi.state. Returns 0 when datad did not answer. */
/* datad "wifi.state" reply -> radio switch states; 0 if it is unusable */
static int wifi_state_parse(const char *reply)
{
    static char result[8192];
    char part[2048], obj[512], band[8], en[8];
    const char *p;
    int w24 = -1, w5 = -1, w6 = -1, listed = 0;

    if (!json_get(reply, "result", result, sizeof result))
        return 0;
    if (json_get(result, "radios", part, sizeof part)) {
        listed = 1;
        p = part;
        while (signal_json_next_object(&p, obj, sizeof obj)) {
            if (!json_get(obj, "band", band, sizeof band) ||
                !json_get(obj, "enabled", en, sizeof en) || !strcmp(en, "null"))
                continue;
            if (!strcmp(band, "2g")) w24 = !strcmp(en, "true");
            else if (!strcmp(band, "5g")) w5 = !strcmp(en, "true");
            else if (!strcmp(band, "6g")) w6 = !strcmp(en, "true");
        }
    }
    /* The module switch overrides the bands, except while the firmware is
     * restarting Wi-Fi (busy), when it briefly reads as off. */
    if (json_get(result, "busy", en, sizeof en) && strcmp(en, "true") &&
        json_get(result, "module", part, sizeof part) &&
        json_get(part, "enabled", en, sizeof en) && !strcmp(en, "false")) {
#ifdef DEVUI_PLAIN_OPENWRT
        /* only the bands that have a radio */
        if (w24 >= 0) w24 = 0;
        if (w5 >= 0) w5 = 0;
#else
        w24 = w5 = 0;
#endif
        if (w6 >= 0) w6 = 0;
    }
#ifdef DEVUI_PLAIN_OPENWRT
    /* The two radios of this system change bands (2.4 + 5, 5 + 6, both on 6 GHz as one): a band that is not
     * listed any more has no radio, and its switch goes away. */
    if (listed) { g_w24 = w24; g_w5 = w5; g_w6 = w6; }
#else
    (void)listed;
    if (w24 >= 0) g_w24 = w24;
    if (w5 >= 0) g_w5 = w5;
    if (w6 >= 0) g_w6 = w6;
#endif
    return 1;
}

/* Main AP ssid/key from datad wifi.status (2.4G, 5G, 6G). */
/* datad "wifi.status" reply -> SSIDs and keys per band */
static void wifi_cfg_parse(const char *reply)
{
    static const char *const sections[3] = { "main_2g", "main_5g", "main_6g" };
    char result[4096], sec[1024];

    if (!json_get(reply, "result", result, sizeof result))
        return;
    for (int i = 0; i < 3; i++) {
        g_wifi_cfg[i].ssid[0] = g_wifi_cfg[i].key[0] = 0;
        if (!json_get(result, sections[i], sec, sizeof sec)) continue;
        if (!json_get(sec, "ssid", g_wifi_cfg[i].ssid, sizeof g_wifi_cfg[i].ssid))
            g_wifi_cfg[i].ssid[0] = 0;
        if (!json_get(sec, "key", g_wifi_cfg[i].key, sizeof g_wifi_cfg[i].key))
            g_wifi_cfg[i].key[0] = 0;
    }
}

/* Password of the AP broadcasting ssid; falls back to the first one set. */
static const char *wifi_key_for(const char *ssid)
{
    const char *first = "";
    for (int i = 0; i < 3; i++) {
        if (!g_wifi_cfg[i].key[0]) continue;
        if (ssid && ssid[0] && !strcmp(g_wifi_cfg[i].ssid, ssid)) return g_wifi_cfg[i].key;
        if (!first[0]) first = g_wifi_cfg[i].key;
    }
    return first;
}

/* ---- WiFi / USB / Type-C facts the datad snapshot lacks: radio switches
 * and AP settings (datad wifi.state / wifi.status), power save, the DHCP pool,
 * associated stations, USB networking and the Type-C role. Getting them takes
 * datad ~100 ms and iw / uci / ubus process spawns, so a worker thread collects
 * them every AUX_PERIOD_MS while the screen is on and the UI thread only takes
 * the latest sample. ---- */
#define AUX_PERIOD_MS (dev_is_tf() ? 4000 : 1500)
#define AUX_CFG_MS    30000
#define AUX_UCI_MS    60000
typedef struct {
    int w0_up, w2_up, psm, usbnet, typec_src, typec_attached, macs_known;
    char pool[80];
    char macs[sizeof g_assoc_macs];
    int state_ok, cfg_ok;           /* replies fetched in this sample */
    char state[8192], cfg[4096];
} aux_sample_t;

static pthread_mutex_t g_aux_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_aux_cv = PTHREAD_COND_INITIALIZER;
static aux_sample_t g_aux;            /* latest sample, under g_aux_mu */
static unsigned g_aux_gen, g_aux_seen;
static int g_aux_awake = 1, g_aux_kick, g_aux_started;

static int read_line_file(const char *path, char *out, size_t cap)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int ok = fgets(out, (int)cap, f) != NULL;
    fclose(f);
    if (ok) out[strcspn(out, "\r\n")] = 0;
    return ok;
}

static void macs_add(char *list, size_t cap, const char *mac)
{
    char lc[24];
    size_t n = 0, len = strlen(list);
    for (; mac[n] && n < sizeof lc - 2 && mac[n] != ' ' && mac[n] != '\n'; n++)
        lc[n] = (char)tolower((unsigned char)mac[n]);
    lc[n++] = ',';
    lc[n] = 0;
    if (len + n < cap) memcpy(list + len, lc, n + 1);
}

#include "season.h"

static void aux_collect(aux_sample_t *a, uint32_t now)
{
    static uint32_t uci_at, cfg_at;
    static char pool[80];   /* "a.b.c.st - a.b.c.end" */
    char v[64], cmd[1024];   /* room for a status query per access point */
    int o = 0;

    memset(a, 0, sizeof *a);
    season_sync();                  /* the holiday decorations' setting (UCI), first: a tap is written at once */
    a->state_ok = datad_control("wifi.state", NULL, a->state, sizeof a->state, 800) != 0;
    if (!cfg_at || now - cfg_at >= AUX_CFG_MS) {
        a->cfg_ok = datad_control("wifi.status", NULL, a->cfg, sizeof a->cfg, 800) != 0;
        if (a->cfg_ok) cfg_at = now;
    }
    if (read_line_file("/sys/class/net/wlan0/operstate", v, sizeof v)) a->w0_up = !strcmp(v, "up");
    if (read_line_file("/sys/class/net/wlan2/operstate", v, sizeof v)) a->w2_up = !strcmp(v, "up");
    if (read_line_file("/sys/kernel/config/usb_gadget/g1/idProduct", v, sizeof v))
        a->usbnet = !strcasecmp(v, "0x9057") || !strcasecmp(v, "0x90b1");

    /* one shell for the tools; each section is tagged for the parser */
    o += snprintf(cmd + o, sizeof cmd - o,
                  "echo @PS; iw dev wlan0 get power_save 2>/dev/null || iw dev wlan2 get power_save 2>/dev/null;"
                  "echo @ST;");
#ifdef DEVUI_PLAIN_OPENWRT
    /* Query hostapd directly via ctrl sockets: instant, zero kernel dmesg spam, works in MLO & non-MLO */
    if (access("/var/run/u60wifi/ctrl", X_OK) == 0) {
        if (access("/var/run/u60wifi/mlo.active", F_OK) == 0 &&
            access("/usr/libexec/u60pro-wifi/hostapd_cli-mlo", X_OK) == 0) {
            o += snprintf(cmd + o, sizeof cmd - o,
                          "/usr/libexec/u60pro-wifi/hostapd_cli-mlo -p /var/run/u60wifi/ctrl -i wlan0 -l 0 list_sta 2>/dev/null;"
                          "/usr/libexec/u60pro-wifi/hostapd_cli-mlo -p /var/run/u60wifi/ctrl -i wlan0 -l 1 list_sta 2>/dev/null;");
        } else {
            for (int i = 0; i < 4; i++) {
                char sp[64];
                snprintf(sp, sizeof sp, "/var/run/u60wifi/ctrl/wlan%d", i);
                if (access(sp, F_OK) == 0)
                    o += snprintf(cmd + o, sizeof cmd - o,
                                  "LD_LIBRARY_PATH=/opt/qca/lib /opt/qca/sbin/hostapd_cli -p /var/run/u60wifi/ctrl -i wlan%d list_sta 2>/dev/null;", i);
            }
        }
    } else {
        static devui_data_t live;
        int want_st = data_refresh_live(&live) && live.clients_wifi > 0;
        for (int i = 0; want_st && i < 4; i++) {
            char path[48];
            snprintf(path, sizeof path, "/sys/class/net/wlan%d", i);
            if (access(path, F_OK) == 0)
                o += snprintf(cmd + o, sizeof cmd - o, "iw dev wlan%d station dump 2>/dev/null;", i);
        }
    }
#else
    for (int i = 0; i < 4; i++) {
        char path[48];
        snprintf(path, sizeof path, "/sys/class/net/wlan%d", i);
        if (access(path, F_OK) == 0)
            o += snprintf(cmd + o, sizeof cmd - o, "iw dev wlan%d station dump 2>/dev/null;", i);
    }
    if (!dev_is_tf())   /* the TopFlow has no reverse charging */
        o += snprintf(cmd + o, sizeof cmd - o, "echo @TC; ubus call zwrt_bsp.typec list 2>/dev/null;");
#endif
    int want_uci = !uci_at || now - uci_at >= AUX_UCI_MS;
    if (want_uci)
        snprintf(cmd + o, sizeof cmd - o,
                 "echo @UCI; uci -q get network.lan.ipaddr; uci -q get dhcp.lan.start; uci -q get dhcp.lan.limit");

    FILE *fp = popen(cmd, "r");
    if (fp) {
        char line[256], sec = 0, ip[20] = "";
        int uci_n = 0, st = 0, lim = 0;
        a->typec_src = -1;
        while (fgets(line, sizeof line, fp)) {
            if (line[0] == '@') { sec = line[1]; continue; }
            if (sec == 'P' && strstr(line, "Power save:")) a->psm = strstr(line, ": on") != NULL;
            else if (sec == 'S') {
                if (!strncmp(line, "Station ", 8)) macs_add(a->macs, sizeof a->macs, line + 8);
                else if (strlen(line) >= 17 && line[2] == ':' && line[5] == ':' && line[8] == ':' && line[11] == ':' && line[14] == ':')
                    macs_add(a->macs, sizeof a->macs, line);
            }
            else if (sec == 'T' && a->typec_src < 0 && strstr(line, "power_role")) {
                if (strstr(line, "source")) a->typec_src = 1;
                else if (strstr(line, "sink")) a->typec_src = 0;
            } else if (sec == 'T' && strstr(line, "cc_attch_state")) {
                const char *d = strpbrk(line, "0123456789");
                if (d) a->typec_attached = *d != '0';
            } else if (sec == 'U') {
                line[strcspn(line, "\r\n")] = 0;
                if (uci_n == 0) snprintf(ip, sizeof ip, "%.15s", line);
                else if (uci_n == 1) st = atoi(line);
                else if (uci_n == 2) lim = atoi(line);
                uci_n++;
            }
        }
        pclose(fp);
        if (want_uci) {
            uci_at = now;
            char *dot = strrchr(ip, '.');
            pool[0] = 0;
            if (dot && st > 0) {
                int end = st + lim - 1;
                if (end > 254) end = 254;
                *dot = 0;
                snprintf(pool, sizeof pool, "%s.%d - %s.%d", ip, st, ip, end);
            }
        }
    }
    snprintf(a->pool, sizeof a->pool, "%s", pool);

    /* Wired / USB clients: read br-lan FDB directly and include ONLY non-local MACs on
     * active (carrier=1) non-wireless bridge ports. Disconnected Wi-Fi clients linger in
     * /proc/net/arp as 0x2 (STALE) for minutes, so we never pull Wi-Fi ports from ARP/FDB. */
    int used_fdb = 0;
    FILE *fdb = fopen("/sys/class/net/br-lan/brforward", "rb");
    if (fdb) {
        unsigned char wired_port[256];
        memset(wired_port, 0, sizeof wired_port);
        DIR *bd = opendir("/sys/class/net/br-lan/brif");
        if (bd) {
            struct dirent *de;
            while ((de = readdir(bd)) != NULL) {
                if (de->d_name[0] == '.') continue;
                char p[160], pb[32];
                snprintf(p, sizeof p, "/sys/class/net/%s/wireless", de->d_name);
                if (access(p, F_OK) == 0) continue;   /* wireless port: tracked by hostapd/iw only */
                snprintf(p, sizeof p, "/sys/class/net/%s/carrier", de->d_name);
                if (!read_line_file(p, pb, sizeof pb) || pb[0] != '1') continue;
                snprintf(p, sizeof p, "/sys/class/net/br-lan/brif/%s/port_no", de->d_name);
                if (read_line_file(p, pb, sizeof pb)) {
                    unsigned long pn = strtoul(pb, NULL, 0);
                    if (pn > 0 && pn < 256) wired_port[pn] = 1;
                }
            }
            closedir(bd);
        }
        unsigned char ent[16];
        while (fread(ent, 1, sizeof ent, fdb) == sizeof ent) {
            int pno = ent[6] | ((int)ent[12] << 8);
            int is_local = ent[7];
            if (!is_local && pno > 0 && pno < 256 && wired_port[pno]) {
                char mac[20];
                snprintf(mac, sizeof mac, "%02x:%02x:%02x:%02x:%02x:%02x",
                         ent[0], ent[1], ent[2], ent[3], ent[4], ent[5]);
                macs_add(a->macs, sizeof a->macs, mac);
            }
        }
        fclose(fdb);
        used_fdb = 1;
    }
    if (!used_fdb) {
        FILE *arp = fopen("/proc/net/arp", "r");
        if (arp) {
            char line[256], ipa[64], hw[32], flags[16], mac[32];
            int first = 1;
            while (fgets(line, sizeof line, arp)) {
                if (first) { first = 0; continue; }
                if (sscanf(line, "%63s %31s %15s %31s", ipa, hw, flags, mac) == 4 && strcmp(flags, "0x0"))
                    macs_add(a->macs, sizeof a->macs, mac);
            }
            fclose(arp);
        }
    }
    a->macs_known = 1;
}

static void *aux_worker(void *arg)
{
    static aux_sample_t smp;
    (void)arg;
    for (;;) {
        aux_collect(&smp, millis());
        pthread_mutex_lock(&g_aux_mu);
        g_aux = smp;
        g_aux_gen++;
        while (!g_aux_kick) {
            if (!g_aux_awake) { pthread_cond_wait(&g_aux_cv, &g_aux_mu); continue; }
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec += AUX_PERIOD_MS / 1000;
            if (pthread_cond_timedwait(&g_aux_cv, &g_aux_mu, &ts) != 0) break;
        }
        g_aux_kick = 0;
        pthread_mutex_unlock(&g_aux_mu);
    }
    return NULL;
}

/* Screen on: sample now and keep sampling; off: pause the worker. */
static void aux_set_awake(int awake)
{
    pthread_mutex_lock(&g_aux_mu);
    if (awake && !g_aux_awake) g_aux_kick = 1;
    g_aux_awake = awake;
    pthread_cond_signal(&g_aux_cv);
    pthread_mutex_unlock(&g_aux_mu);
}

/* Sample now: something waits to be written (season.h). */
static void aux_kick(void)
{
    pthread_mutex_lock(&g_aux_mu);
    g_aux_kick = 1;
    pthread_cond_signal(&g_aux_cv);
    pthread_mutex_unlock(&g_aux_mu);
}

static void aux_start(void)
{
    pthread_t t;
    if (g_aux_started) return;
    if (pthread_create(&t, NULL, aux_worker, NULL) == 0) {
        pthread_detach(t);
        g_aux_started = 1;
    }
}

/* Take a new sample from the worker, if there is one. */
static void aux_apply(void)
{
    static aux_sample_t a;
    pthread_mutex_lock(&g_aux_mu);
    int fresh = g_aux_gen != g_aux_seen;
    g_aux_seen = g_aux_gen;
    if (fresh) a = g_aux;
    pthread_mutex_unlock(&g_aux_mu);
    if (!fresh) return;

    /* right after a switch the radios settle; keep the state the tap set */
    int settled = (int32_t)(millis() - g_wifi_hold_until) >= 0;
    int have_datad = settled && a.state_ok && wifi_state_parse(a.state);
    if (a.cfg_ok) wifi_cfg_parse(a.cfg);
    /* operstate is only the fallback for a datad that is not answering
     * (U60 Pro: wlan0 = 2.4G, wlan2 = 5G; TopFlow: wlan0 = 5G) */
    if (!have_datad && settled) {
        if (dev_is_tf()) g_w5 = a.w0_up;
        else { g_w24 = a.w0_up; g_w5 = a.w2_up; }
    }
    g_wpsm = a.psm;
    if (a.pool[0]) snprintf(g_dhcp_pool, sizeof g_dhcp_pool, "%s", a.pool);
    snprintf(g_assoc_macs, sizeof g_assoc_macs, "%s", a.macs);
    if (a.macs_known) g_assoc_known = 1;
    g_usb_net = a.usbnet;
    if (a.typec_src >= 0) g_typec_source = a.typec_src;
    g_typec_attached = a.typec_attached;
}

/* ---- screen lock (PIN) persistence. The PIN lives in a dotfile under the UI
 * dir (which always exists) so it survives reboots and isn't clobbered by
 * pushing the .html pages. lock_enabled() == "a PIN is set". ---- */
#define LOCK_PIN_FILE g_lockpin_file
static int lock_enabled(void) { return g_pin[0] != 0; }
static void load_pin(void)
{
    g_pin[0] = 0;
    FILE *fp = fopen(LOCK_PIN_FILE, "r");
    if (!fp) return;
    char b[16]; int o = 0;
    if (fgets(b, sizeof b, fp))
        for (const char *p = b; *p && o < 4; p++)
            if (*p >= '0' && *p <= '9') g_pin[o++] = *p;
    g_pin[o] = 0;
    if (o != 4) g_pin[0] = 0;   /* ignore anything malformed */
    fclose(fp);
    g_refresh_ms = normalize_refresh_ms(g_refresh_ms);
}
static void save_pin(const char *pin)
{
    snprintf(g_pin, sizeof g_pin, "%s", pin);
    FILE *fp = fopen(LOCK_PIN_FILE, "w");
    if (fp) { fprintf(fp, "%s\n", pin); fclose(fp); }
}
static void clear_pin(void) { g_pin[0] = 0; remove(LOCK_PIN_FILE); }
/* Enter the lock pad. setup=1 -> set a new PIN; setup=0 -> unlock prompt. */
/* The screen locks as on the U30 Pro, PIN or not: at start, on every screen
 * off, and after a minute untouched when it never sleeps. The locked preview
 * is page 1 with live data and no actions. With a PIN a swipe or a short hold
 * opens the pad; without one only a LOCK_HOLD_MS hold unlocks, so a pocket or
 * an NFC tap cannot flip switches. */
#define LOCK_HOLD_MS     600
#define LOCK_PAD_HOLD_MS 450
#define LOCK_IDLE_MS     60000
static int g_lock_hold;      /* 0..100: progress of the unlock hold, drawn on the badge */

/* defined after the overlay state it clears (dialogs, sheets, armed taps) */
static void enter_lock(int setup);

/* ---- persisted UI settings (theme / speed unit / auto-off / refresh interval).
 * Stored next to the binary (devui.conf in the install directory) so they survive reinstalling the
 * binary and re-pushing UI files (the PIN persists separately in .lockpin). */
#define CONF_FILE g_conf_file
static void load_conf(void)
{
    FILE *fp = fopen(CONF_FILE, "r");
    if (!fp) return;
    char line[64], sval[16]; int v;
    while (fgets(line, sizeof line, fp)) {
        if      (sscanf(line, "theme=%d", &v) == 1)      { if (v >= 0 && v < NTHEMES) g_theme = v; }
        else if (sscanf(line, "speed_bits=%d", &v) == 1) g_speed_bits = !!v;
        else if (sscanf(line, "show_batpct=%d", &v) == 1) g_show_batpct = !!v;
        else if (sscanf(line, "show_sbspeed=%d", &v) == 1) g_show_sbspeed = !!v;
        else if (sscanf(line, "text_adapt=%d", &v) == 1) g_text_adapt = !!v;
        else if (sscanf(line, "autooff=%d", &v) == 1)    g_autooff_ms = v;
        else if (sscanf(line, "refresh_ms=%d", &v) == 1) g_refresh_ms = normalize_refresh_ms(v);
        else if (sscanf(line, "sig_read=%d", &v) == 1)   g_sig_read = !!v;
        else if (sscanf(line, "sig_parse=%d", &v) == 1)  g_sig_parse = !!v;
        else if (sscanf(line, "bright=%d", &v) == 1)     g_saved_bright = v;
        else if (sscanf(line, "auto_bright=%d", &v) == 1) g_auto_bright = !!v;
        else if (sscanf(line, "st_src=%15s", sval) == 1) snprintf(g_st_src, sizeof g_st_src, "%s", sval);
        else if (sscanf(line, "st_dir=%15s", sval) == 1) snprintf(g_st_dir, sizeof g_st_dir, "%s", sval);
        else if (sscanf(line, "st_dur=%d", &v) == 1)     g_st_dur = v;
        else if (sscanf(line, "st_multi=%d", &v) == 1)   g_st_multi = v;
    }
    fclose(fp);
    if (!SIG_SETTINGS) g_sig_read = g_sig_parse = 0;   /* a devui.conf from elsewhere: nothing to switch on here */
}
static void save_conf(void)
{
    FILE *fp = fopen(CONF_FILE, "w");
    if (!fp) return;
    fprintf(fp,
            "theme=%d\nspeed_bits=%d\nshow_batpct=%d\nshow_sbspeed=%d\ntext_adapt=%d\nautooff=%d\nrefresh_ms=%d\nsig_read=%d\nsig_parse=%d\nbright=%d\nauto_bright=%d\nst_src=%s\nst_dir=%s\nst_dur=%d\nst_multi=%d\n",
            g_theme, g_speed_bits, g_show_batpct, g_show_sbspeed, g_text_adapt, g_autooff_ms, g_refresh_ms,
            g_sig_read, g_sig_parse, backlight_get(), g_auto_bright, g_st_src, g_st_dir, g_st_dur, g_st_multi);
    fclose(fp);
}
static void screen_settings_push(void);
static void save_settings(void)
{
    save_conf();
    screen_settings_push();
}

/* Where the backend keeps the screen settings itself (UCI u60pro.screen on
 * plain OpenWrt, also edited in the web interface), those win over devui.conf:
 * a change made there is taken over while running, and one made on the screen
 * is written back. */
static int g_sys_bright = -1, g_sys_timeout = -1, g_sys_screen;
static void screen_settings_pull(void)
{
    int b, t;
    if (!data_screen_settings(&b, &t)) return;
    g_sys_screen = 1;
    if (t >= 0 && t != g_sys_timeout) {
        g_sys_timeout = t;
        g_autooff_ms = t * 1000;
    }
    if (b >= 1 && b != g_sys_bright && backlight_is_on()) {   /* a dark screen takes it over when it is lit */
        int max = backlight_max(), lvl = (max * b + 50) / 100;
        g_sys_bright = b;
        backlight_set(lvl < 1 ? 1 : lvl);
    }
}
static void screen_settings_push(void)
{
    int max = backlight_max(), pct;
    if (!g_sys_screen) return;
    pct = max > 0 ? (backlight_get() * 100 + max / 2) / max : -1;
    if (pct < 1) pct = 1;
    g_sys_bright = pct;
    g_sys_timeout = g_autooff_ms / 1000;
    data_screen_settings_save(pct, g_sys_timeout);
}

static const char *speedtest_norm_src(const char *src)
{
    if (!strcmp(src, "cnspeed")) return "cnspeed";
    if (!strcmp(src, "ookla")) return "ookla";
    if (!strcmp(src, "cdn")) return "cdn";
    if (!strcmp(src, "custom")) return "custom";
    return "auto";
}

static const char *speedtest_norm_dir(const char *dir)
{
    if (!strcmp(dir, "dl")) return "dl";
    if (!strcmp(dir, "ul")) return "ul";
    return "both";
}

static int speedtest_norm_dur(int sec)
{
    if (sec == 0) return 0;   /* 0 = loop until stopped by the user */
    if (sec == 10 || sec == 15 || sec == 20) return sec;
    return 15;
}

static int speedtest_loop_mode(void)
{
    return g_st_dur == 0;
}

static int speedtest_norm_multi(int n)
{
    return n == 4 ? 4 : 1;   /* the screen offers one source or the four best */
}

static void speedtest_apply_saved_prefs(void)
{
    snprintf(g_st_src, sizeof g_st_src, "%s", speedtest_norm_src(g_st_src));
    snprintf(g_st_dir, sizeof g_st_dir, "%s", speedtest_norm_dir(g_st_dir));
    g_st_dur = speedtest_norm_dur(g_st_dur);
    g_st_multi = speedtest_norm_multi(g_st_multi);
}

/* a node name that may go on the command line (in single quotes) and into JSON as it is: no quotes, no shell characters,
 * and all of it: long names differ at their end */
#define ST_PICK_MAX 108
static int speedtest_node_ok(const char *n)
{
    size_t l = strlen(n);
    if (!l || l > ST_PICK_MAX || n[0] == '-') return 0;
    for (; *n; n++) if ((unsigned char)*n < 32 || *n == 127 || strchr("`$\\;\"'<>|&", *n)) return 0;
    return 1;
}

/* the better-speedtest binary: the OpenWrt package's first, then the ZTE plugin's; NULL when neither is there */
static const char *speedtest_bin_path(void)
{
    if (access(SPEEDTEST_BIN_PRIMARY, X_OK) == 0) return SPEEDTEST_BIN_PRIMARY;
    if (access(SPEEDTEST_BIN_FALLBACK, X_OK) == 0) return SPEEDTEST_BIN_FALLBACK;
    return NULL;
}

static int speedtest_binary_ready(void)
{
    return speedtest_bin_path() != NULL;
}

/* the run's parameters for the web page (LuCI 网络测速 shows a run started here with them); written whole, then renamed */
static void speedtest_write_meta(void)
{
    char tmp[sizeof SPEEDTEST_META + 8];
    FILE *f;
    snprintf(tmp, sizeof tmp, "%s.tmp", SPEEDTEST_META);
    f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "{\"src\":\"%s\",\"dir\":\"%s\",\"dur\":%d,\"multi\":%d,\"node\":\"%s\",\"started_at\":%ld,\"from\":\"screen\"}\n",
            speedtest_norm_src(g_st_src), speedtest_norm_dir(g_st_dir), speedtest_norm_dur(g_st_dur),
            speedtest_norm_multi(g_st_multi), speedtest_node_ok(g_st_pick) ? g_st_pick : "", (long)time(NULL));
    if (fclose(f) != 0 || rename(tmp, SPEEDTEST_META) != 0) unlink(tmp);
}

/* Is a better-speedtest process running (started here or elsewhere)? Polled
 * every 300 ms while the page is open, and a /proc walk over a few hundred
 * processes costs 10-25 ms on TopFlow, so the pid found last is checked
 * first and a full walk that found nothing is repeated at most every
 * ST_SCAN_MS (speedtest_start forces the next one). */
#define ST_SCAN_MS 2000
static long g_st_pid;
static uint32_t g_st_scan_at;
static int g_st_scan_due = 1;

/* argv of a better-speedtest process (/proc/<pid>/cmdline: n bytes, NUL-separated): a run is `better-speedtest test ...`;
 * the `ip` and `nodes` lookups of the web page are not one (counted, they showed a run on the screen while LuCI loaded
 * its node list) */
static int speedtest_cmdline_is_test(const char *buf, size_t n)
{
    size_t a0 = 0;
    while (a0 < n && buf[a0]) a0++;            /* argv[0] */
    if (a0 + 5 > n) return 0;
    return !memcmp(buf + a0 + 1, "test", 4) && (a0 + 5 == n || buf[a0 + 5] == 0);
}

static int speedtest_is_pid(long pid)
{
    char path[48], comm[32], cmd[256];
    int fd;
    ssize_t n;
    snprintf(path, sizeof path, "/proc/%ld/comm", pid);
    if (!(pid > 0 && read_line_file(path, comm, sizeof comm) && !strcmp(comm, "better-speedtes"))) return 0;
    snprintf(path, sizeof path, "/proc/%ld/cmdline", pid);
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    n = read(fd, cmd, sizeof cmd);
    close(fd);
    return n > 0 && speedtest_cmdline_is_test(cmd, (size_t)n);
}

static int speedtest_running(void)
{
    if (!speedtest_binary_ready()) return 0;
    if (g_st_pid > 0 && speedtest_is_pid(g_st_pid)) return 1;
    g_st_pid = 0;
    uint32_t now = millis();
    if (!g_st_scan_due && (uint32_t)(now - g_st_scan_at) < ST_SCAN_MS) return 0;
    g_st_scan_due = 0;
    g_st_scan_at = now;
    DIR *d = opendir("/proc");
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        long pid = strtol(e->d_name, NULL, 10);
        if (speedtest_is_pid(pid)) { g_st_pid = pid; break; }
    }
    closedir(d);
    return g_st_pid > 0;
}

static int speedtest_loop_running(void)
{
    long pid = 0;
    if (access(SPEEDTEST_LOOP_FLAG, F_OK) != 0) return 0;
    if (read_long_path(SPEEDTEST_LOOP_PID, &pid) && pid > 0 && kill((pid_t)pid, 0) == 0)
        return 1;
    return speedtest_running();
}

static void speedtest_clear_data(void)
{
    g_st_have_result = 0;
    g_st_phase[0] = 0;
    g_st_msg[0] = 0;
    g_st_err[0] = 0;
    g_st_node[0] = 0;
    g_st_source[0] = 0;
    g_st_carrier[0] = 0;
    g_st_city[0] = 0;
    g_st_ulmsg[0] = 0;
    g_st_cur_mbps = g_st_cur_peak = 0;
    g_st_samples = 0;
    g_st_dl_avg = g_st_dl_peak = 0;
    g_st_ul_avg = g_st_ul_peak = 0;
    g_st_ping = g_st_jitter = 0;
    g_st_have_ping = 0;
    g_st_run_node[0] = 0;
    g_st_log_done = 0;
}

static void speedtest_hist_clear(void)
{
    g_st_dl_n = 0;
    g_st_ul_n = 0;
}

static void speedtest_hist_push(int *hist, int *n, double mbps)
{
    int v;
    if (mbps < 0.0) mbps = 0.0;
    v = (int)(mbps * 10.0 + 0.5);
    if (*n < ST_HIST) {
        hist[(*n)++] = v;
    } else {
        memmove(hist, hist + 1, (ST_HIST - 1) * sizeof hist[0]);
        hist[ST_HIST - 1] = v;
    }
}

static int speedtest_json_str(const char *line, const char *key, char *out, size_t cap)
{
    char needle[48];
    const char *p;
    size_t o = 0;
    snprintf(needle, sizeof needle, "\"%s\":", key);
    p = strstr(line, needle);
    if (!p || cap == 0) return 0;
    p += strlen(needle);
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return 0;
    p++;
    while (*p && *p != '"' && o + 1 < cap) {
        unsigned c;
        if (*p == '\\' && p[1] == 'u' && sscanf(p + 2, "%4x", &c) == 1 && c >= 0x20 && c < 0x80) {   /* Go writes & < > so */
            out[o++] = (char)c;
            for (int k = 0; k < 6 && *p; k++) p++;
            continue;
        }
        if (*p == '\\' && p[1]) p++;
        out[o++] = *p++;
    }
    out[o] = 0;
    return 1;
}

static void speedtest_custom_urls(char *dl, size_t dl_cap, char *ul, size_t ul_cap)
{
    static const char *const paths[] = { "/etc/better-speedtest/config.json", "/data/plugins/better-speedtest/config.json" };
    char buf[8192];
    FILE *f = NULL;
    size_t n;
    const char *p, *end;
    if (dl && dl_cap) dl[0] = 0;
    if (ul && ul_cap) ul[0] = 0;
    for (size_t i = 0; i < sizeof paths / sizeof paths[0] && !f; i++) f = fopen(paths[i], "r");
    if (!f) return;
    n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    p = strstr(buf, "\"custom\"");
    if (!p) return;
    p = strchr(p, '{');
    if (!p) return;
    end = strchr(p, '}');
    if (end) {
        size_t len = (size_t)(end - p + 1);
        char sub[2048];
        if (len >= sizeof sub) len = sizeof sub - 1;
        memcpy(sub, p, len);
        sub[len] = 0;
        if (dl && dl_cap) (void)speedtest_json_str(sub, "dl", dl, dl_cap);
        if (ul && ul_cap) (void)speedtest_json_str(sub, "ul", ul, ul_cap);
    }
}

static void speedtest_url_host(const char *url, char *out, size_t cap)
{
    const char *p = url;
    size_t i = 0;
    if (!out || !cap) return;
    out[0] = 0;
    if (!p || !*p) return;
    if (!strncmp(p, "https://", 8)) p += 8;
    else if (!strncmp(p, "http://", 7)) p += 7;
    while (*p && *p != '/' && *p != '?' && *p != '#' && i + 1 < cap)
        out[i++] = *p++;
    out[i] = 0;
}

static int speedtest_json_num(const char *line, const char *key, double *out)
{
    char needle[48];
    char *end = NULL;
    const char *p;
    snprintf(needle, sizeof needle, "\"%s\":", key);
    p = strstr(line, needle);
    if (!p) return 0;
    p += strlen(needle);
    while (*p == ' ' || *p == '\t') p++;
    *out = strtod(p, &end);
    return end && end != p;
}

static const char *speedtest_phase_label(const char *phase)
{
    if (!strcmp(phase, "download")) return "下行测速";
    if (!strcmp(phase, "upload")) return "上行测速";
    if (!strcmp(phase, "start")) return "准备测速";
    if (!strcmp(phase, "geo")) return "定位中";
    if (!strcmp(phase, "node")) return "选择节点";
    if (!strcmp(phase, "probe")) return "探测中";
    if (!strcmp(phase, "result")) return "测速完成";
    if (!strcmp(phase, "error")) return "测速失败";
    return "测速中";
}

/* an error of the program for the page, in a few words: what the network library says (dial tcp ..., no such host) is said
 * in Chinese, what is in brackets after "下载失败" is left out */
static const char *speedtest_err_text(const char *msg)
{
    static const char *const net[] = { "dial tcp", "dial udp", "lookup ", "no such host", "unreachable", "timeout", "Timeout",
                                       "deadline", "connection re", "EOF", "Get \"" };
    for (size_t i = 0; i < sizeof net / sizeof net[0]; i++)
        if (strstr(msg, net[i])) return "连不上测速服务器";
    if (strstr(msg, "所有就近节点")) return "就近的节点都测不通";
    if (strstr(msg, "下载失败")) return "节点下载失败";
    if (strstr(msg, "上传失败")) return "节点上传失败";
    if (strstr(msg, "获取失败") || !strncmp(msg, "全量表", strlen("全量表")) || !strncmp(msg, "就近节点", strlen("就近节点"))) return "没有取到节点";
    if (strstr(msg, "无候选节点") || strstr(msg, "无可用测速源")) return "没有可用的节点";
    return msg[0] ? msg : "测速失败";
}

/* "<name> 1.2.3.4:8080 ping=18ms 下载中", "<name> ping=18ms", "<name> 上传中": the node of the run and its ping */
static void speedtest_parse_node(const char *msg)
{
    const char *ping = strstr(msg, " ping="), *end = ping;
    char name[sizeof g_st_run_node], *sp;
    if (!end) end = strstr(msg, " 下载中");
    if (!end) end = strstr(msg, " 上传中");
    if (ping) { g_st_ping = strtod(ping + 6, NULL); g_st_have_ping = 1; }
    if (!end || end == msg || (size_t)(end - msg) >= sizeof name) return;
    snprintf(name, sizeof name, "%.*s", (int)(end - msg), msg);
    sp = strrchr(name, ' ');                        /* the address goes: the name says enough */
    if (sp && strchr(sp, ':') && isdigit((unsigned char)name[strlen(name) - 1])) *sp = 0;
    snprintf(g_st_run_node, sizeof g_st_run_node, "%s", name);
}

static void speedtest_parse_line(const char *line)
{
    char phase[24];
    if (line && !strcmp(line, "DONE")) g_st_log_done = 1;
    if (!line || !line[0] || !strcmp(line, "DONE")) return;
    if (!speedtest_json_str(line, "phase", phase, sizeof phase)) return;
    if (strcmp(g_st_phase, phase)) g_st_cur_peak = 0;
    snprintf(g_st_phase, sizeof g_st_phase, "%s", phase);
    if (!strcmp(phase, "download") || !strcmp(phase, "upload")) {
        double pk = 0;
        g_st_cur_mbps = 0;                          /* the program leaves a speed of 0 out of the line (omitempty) */
        (void)speedtest_json_num(line, "mbps", &g_st_cur_mbps);
        if (speedtest_json_num(line, "peak", &pk) && pk > g_st_cur_peak) g_st_cur_peak = pk;
        g_st_samples++;
        if (!strcmp(phase, "download")) {
            g_st_dl_peak = g_st_cur_peak;
            speedtest_hist_push(g_st_dl_hist, &g_st_dl_n, g_st_cur_mbps);
        } else {
            g_st_ul_peak = g_st_cur_peak;
            speedtest_hist_push(g_st_ul_hist, &g_st_ul_n, g_st_cur_mbps);
        }
        g_st_state = ST_STATE_RUNNING;
        return;
    }
    if (!strcmp(phase, "result")) {
        g_st_have_result = g_st_have_ping = 1;
        (void)speedtest_json_str(line, "node", g_st_node, sizeof g_st_node);
        (void)speedtest_json_str(line, "source", g_st_source, sizeof g_st_source);
        (void)speedtest_json_str(line, "carrier", g_st_carrier, sizeof g_st_carrier);
        (void)speedtest_json_str(line, "city", g_st_city, sizeof g_st_city);
        (void)speedtest_json_str(line, "ul_msg", g_st_ulmsg, sizeof g_st_ulmsg);
        (void)speedtest_json_num(line, "dl_avg", &g_st_dl_avg);
        (void)speedtest_json_num(line, "dl_peak", &g_st_dl_peak);
        (void)speedtest_json_num(line, "ul_avg", &g_st_ul_avg);
        (void)speedtest_json_num(line, "ul_peak", &g_st_ul_peak);
        (void)speedtest_json_num(line, "ping", &g_st_ping);
        (void)speedtest_json_num(line, "jitter", &g_st_jitter);
        {
            double c = 0, u = 0;
            (void)speedtest_json_num(line, "dl_conns", &c);
            (void)speedtest_json_num(line, "ul_conns", &u);
            g_st_conns_dl = (int)c; g_st_conns_ul = (int)u;
        }
        g_st_state = ST_STATE_DONE;
        return;
    }
    if (speedtest_json_str(line, "msg", g_st_msg, sizeof g_st_msg)) {
        g_st_cur_mbps = g_st_cur_peak = 0;          /* a new stage starts from nothing */
        if (!strcmp(phase, "node")) speedtest_parse_node(g_st_msg);
        if (!strcmp(phase, "error")) {
            snprintf(g_st_err, sizeof g_st_err, "%s", speedtest_err_text(g_st_msg));
            g_st_state = ST_STATE_FAIL;
        } else {
            g_st_state = ST_STATE_RUNNING;
        }
    }
}

/* The next object of a JSON array, its text into buf (one too long for it is passed over).  0 at the end. */
static int st_json_object(const char **pp, char *buf, size_t cap)
{
    const char *p = *pp;
    for (;;) {
        const char *a;
        int depth = 0, str = 0;
        while (*p && *p != '{') p++;
        if (!*p) { *pp = p; return 0; }
        for (a = p; *p; p++) {
            if (str) {
                if (*p == '\\' && p[1]) p++;
                else if (*p == '"') str = 0;
            } else if (*p == '"') str = 1;
            else if (*p == '{') depth++;
            else if (*p == '}' && !--depth) break;
        }
        if (!*p) { *pp = p; return 0; }             /* cut off */
        p++;
        if ((size_t)(p - a) >= cap) continue;
        memcpy(buf, a, (size_t)(p - a));
        buf[p - a] = 0;
        *pp = p;
        return 1;
    }
}

static void st_json_esc(char *dst, size_t cap, const char *src)
{
    size_t o = 0;
    for (; *src && o + 3 < cap; src++) {
        if ((unsigned char)*src < 0x20) continue;
        if (*src == '"' || *src == '\\') dst[o++] = '\\';
        dst[o++] = *src;
    }
    dst[o] = 0;
}

/* ---- the last results ----
 * One file for the web page and the screen: whoever sees a finished run first writes it down, under the mark (_sig) the
 * web service (u60pro.speedtest) gives it, so that the other one knows it is there. */
#define ST_RUNS 15
struct st_run { long ts; char src[12], node[96], dir[8]; double dl, ul, ping; };
static struct st_run g_st_runs[ST_RUNS];
static int g_st_nruns;
static int g_st_runs_gen;

static int speedtest_hist_sync(void)
{
    static long long was = -2;
    long long now = file_mtime_ns(SPEEDTEST_HIST);
    char *raw, o[1024], sig[96], last[96] = "";
    const char *p;
    if (now == was) return 0;
    was = now;
    g_st_nruns = 0;
    g_st_runs_gen++;
    if (now < 0 || !(raw = read_file(SPEEDTEST_HIST))) return 1;
    for (p = raw; g_st_nruns < ST_RUNS && st_json_object(&p, o, sizeof o); ) {
        struct st_run *r = &g_st_runs[g_st_nruns];
        double ts = 0;
        sig[0] = 0;
        (void)speedtest_json_str(o, "_sig", sig, sizeof sig);
        if (sig[0] && !strcmp(sig, last)) continue;     /* both wrote it down in the same moment */
        snprintf(last, sizeof last, "%s", sig);
        memset(r, 0, sizeof *r);
        if (!speedtest_json_num(o, "ts", &ts)) continue;
        r->ts = (long)ts;
        (void)speedtest_json_str(o, "source", r->src, sizeof r->src);
        (void)speedtest_json_str(o, "node", r->node, sizeof r->node);
        (void)speedtest_json_str(o, "dir", r->dir, sizeof r->dir);
        (void)speedtest_json_num(o, "dl_avg", &r->dl);
        (void)speedtest_json_num(o, "ul_avg", &r->ul);
        (void)speedtest_json_num(o, "ping", &r->ping);
        g_st_nruns++;
    }
    free(raw);
    return 1;
}

static void speedtest_hist_record(void)
{
    static char seen[96];
    static const char tmp[] = SPEEDTEST_HIST ".screen";
    struct stat st;
    char sig[96], first[1024], node[220], src[40], car[80], city[80], dir[8] = "both", o[1024];
    char *raw, *meta;
    const char *p;
    double multi = 1;
    FILE *f;
    int n = 1;
    if (stat(SPEEDTEST_LOG, &st) != 0) return;
    snprintf(sig, sizeof sig, "%ld:%ld:%.2f:%.2f:%.2f", (long)st.st_mtime, (long)st.st_size, g_st_dl_avg, g_st_ul_avg, g_st_ping);
    if (!strcmp(sig, seen)) return;
    snprintf(seen, sizeof seen, "%s", sig);
    raw = read_file(SPEEDTEST_HIST);
    p = raw ? raw : "";
    if (st_json_object(&p, o, sizeof o) && speedtest_json_str(o, "_sig", first, sizeof first) && !strcmp(first, sig)) {
        free(raw);
        return;                                      /* the web page was first */
    }
    if ((meta = read_file(SPEEDTEST_META))) {
        (void)speedtest_json_str(meta, "dir", dir, sizeof dir);
        (void)speedtest_json_num(meta, "multi", &multi);
        free(meta);
    }
    st_json_esc(node, sizeof node, g_st_node);
    st_json_esc(src, sizeof src, g_st_source);
    st_json_esc(car, sizeof car, g_st_carrier);
    st_json_esc(city, sizeof city, g_st_city);
    if (!(f = fopen(tmp, "w"))) { free(raw); return; }
    fprintf(f, "[ { \"_sig\": \"%s\", \"ts\": %ld, \"node\": \"%s\", \"source\": \"%s\", \"carrier\": \"%s\", \"city\": \"%s\", "
               "\"dl_avg\": %.2f, \"dl_peak\": %.2f, \"ul_avg\": %.2f, \"ul_peak\": %.2f, \"ping\": %.2f, \"jitter\": %.2f, "
               "\"dl_conns\": %d, \"ul_conns\": %d, \"multi\": %d, \"dir\": \"%s\" }",
            sig, (long)st.st_mtime, node, src, car, city, g_st_dl_avg, g_st_dl_peak, g_st_ul_avg, g_st_ul_peak, g_st_ping,
            g_st_jitter, g_st_conns_dl, g_st_conns_ul, (int)multi, speedtest_norm_dir(dir));
    for (p = raw ? raw : ""; n < ST_RUNS && st_json_object(&p, o, sizeof o); n++) fprintf(f, ", %s", o);
    fputs(" ]\n", f);
    free(raw);
    if (fclose(f) != 0 || rename(tmp, SPEEDTEST_HIST) != 0) unlink(tmp);
}

/* ---- the nodes to choose from ----
 * Asked for in the background when their page opens (the list is a few small requests), kept ten minutes. */
#define ST_NODES_MAX 80
#define ST_NODES_KEEP_S 600
#define ST_NODES_WAIT_MS 60000
enum { ST_NODES_NONE, ST_NODES_BUSY, ST_NODES_OK, ST_NODES_FAIL };
struct st_node { char name[112], src[12], where[96]; };
static struct st_node g_st_nodes[ST_NODES_MAX];
static int g_st_nnodes, g_st_nodes_state;
static uint32_t g_st_nodes_at;

static void speedtest_nodes_load(void)
{
    static const char *const order[] = { "cnspeed", "ookla", "cdn" };
    char *raw = read_file(SPEEDTEST_NODES), o[2048];
    const char *p;
    g_st_nnodes = 0;
    for (int k = 0; raw && k < 3; k++)
        for (p = raw; g_st_nnodes < ST_NODES_MAX && st_json_object(&p, o, sizeof o); ) {
            struct st_node *n = &g_st_nodes[g_st_nnodes];
            char car[40] = "", place[40] = "";
            int dup = 0;
            memset(n, 0, sizeof *n);
            if (!speedtest_json_str(o, "source", n->src, sizeof n->src) || strcmp(n->src, order[k])) continue;
            if (!speedtest_json_str(o, "name", n->name, sizeof n->name) || !n->name[0] || strpbrk(n->name, "`$\\;\"'<>|&") || n->name[0] == '-') continue;
            for (int i = 0; i < g_st_nnodes && !dup; i++) dup = !strcmp(g_st_nodes[i].name, n->name);
            if (dup) continue;
            (void)speedtest_json_str(o, "carrier", car, sizeof car);
            if (!speedtest_json_str(o, "city", place, sizeof place) || !place[0]) (void)speedtest_json_str(o, "province", place, sizeof place);
            if (strstr(n->name, car)) car[0] = 0;          /* (Ookla: the name says it already) */
            snprintf(n->where, sizeof n->where, "%s%s%s", car, car[0] && place[0] ? " · " : "", place);
            g_st_nnodes++;
        }
    free(raw);
    g_st_nodes_state = g_st_nnodes ? ST_NODES_OK : ST_NODES_FAIL;
}

static void speedtest_nodes_ask(int again)
{
    static const char part[] = SPEEDTEST_NODES ".screen";
    const char *bin = speedtest_bin_path();
    char cmd[700];
    struct stat st;
    if (g_st_nodes_state == ST_NODES_BUSY) return;
    if (!again && stat(SPEEDTEST_NODES, &st) == 0) {
        long age = (long)(time(NULL) - st.st_mtime);
        if (age >= 0 && age < ST_NODES_KEEP_S) { speedtest_nodes_load(); if (g_st_nnodes) return; }
    }
    g_st_nodes_state = ST_NODES_FAIL;
    if (!bin) return;
    snprintf(cmd, sizeof cmd, ": > %s; (%s nodes --src all > %s 2>/dev/null; if [ -s %s ]; then mv %s " SPEEDTEST_NODES "; else rm -f %s; fi) "
             "</dev/null >/dev/null 2>&1 &", part, bin, part, part, part, part);
    if (system(cmd) != 0) return;
    g_st_nodes_state = ST_NODES_BUSY;
    g_st_nodes_at = millis();
}

/* 1 when the list came, or did not */
static int speedtest_nodes_poll(uint32_t now)
{
    if (g_st_nodes_state != ST_NODES_BUSY) return 0;
    if (access(SPEEDTEST_NODES ".screen", F_OK) == 0) {
        if ((uint32_t)(now - g_st_nodes_at) < ST_NODES_WAIT_MS) return 0;
        unlink(SPEEDTEST_NODES ".screen");
    }
    speedtest_nodes_load();
    return 1;
}

static int speedtest_poll(uint32_t now_ms)
{
    int prev_state = g_st_state, prev_installed = g_st_installed, prev_have_result = g_st_have_result;
    double prev_cur = g_st_cur_mbps, prev_peak = g_st_cur_peak, prev_dl = g_st_dl_avg, prev_ul = g_st_ul_avg;
    double prev_ping = g_st_ping, prev_jitter = g_st_jitter;
    unsigned prev_samples = g_st_samples;
    char prev_phase[24], prev_msg[160], prev_err[160], prev_node[96], prev_source[32], prev_ulmsg[96];
    snprintf(prev_phase, sizeof prev_phase, "%s", g_st_phase);
    snprintf(prev_msg, sizeof prev_msg, "%s", g_st_msg);
    snprintf(prev_err, sizeof prev_err, "%s", g_st_err);
    snprintf(prev_node, sizeof prev_node, "%s", g_st_node);
    snprintf(prev_source, sizeof prev_source, "%s", g_st_source);
    snprintf(prev_ulmsg, sizeof prev_ulmsg, "%s", g_st_ulmsg);

    g_st_installed = speedtest_binary_ready();
    if (g_st_installed < 0) g_st_installed = 0;
    {
        int fresh = g_st_starting && (uint32_t)(millis() - g_st_start_at) < ST_START_MS;
        if (fresh) g_st_scan_due = 1;              /* its process may not be there yet: looked for on every poll till then */
        int running = speedtest_running();
        int loop_running = speedtest_loop_running();
        char *log = read_file(SPEEDTEST_LOG);
        if (loop_running) running = 1;
        if (running || !fresh) g_st_starting = 0;
        if (log && log[0]) {
            char *save = NULL;
            speedtest_clear_data();
            speedtest_hist_clear();
            for (char *line = strtok_r(log, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save))
                speedtest_parse_line(line);
            if (running) {
                if (!g_st_have_result && g_st_state != ST_STATE_FAIL)
                    g_st_state = ST_STATE_RUNNING;
                if (loop_running && g_st_have_result)
                    g_st_state = ST_STATE_RUNNING;
            } else if (g_st_have_result) {
                g_st_state = ST_STATE_DONE;
            } else if (g_st_starting && !g_st_err[0] && !g_st_log_done) {
                g_st_state = ST_STATE_RUNNING;
            } else if (g_st_err[0] || g_st_phase[0] || g_st_msg[0]) {
                if (!g_st_err[0]) snprintf(g_st_err, sizeof g_st_err, "测速结束但没有结果");
                g_st_state = ST_STATE_FAIL;
            } else {
                g_st_state = g_st_installed ? ST_STATE_IDLE : ST_STATE_MISSING;
            }
        } else if (!running && !g_st_starting) {
            if (!g_st_installed) g_st_state = ST_STATE_MISSING;
            else if (g_st_state == ST_STATE_RUNNING) g_st_state = ST_STATE_IDLE;
            else if (g_st_state == ST_STATE_MISSING) g_st_state = ST_STATE_IDLE;
        } else {
            g_st_state = ST_STATE_RUNNING;
            if (!g_st_msg[0] && !g_st_phase[0]) snprintf(g_st_msg, sizeof g_st_msg, "测速中");
        }
        free(log);
        if (g_st_state == ST_STATE_RUNNING) g_st_picked = 0;
        if (g_st_have_result && (g_st_log_done || !running)) speedtest_hist_record();
    }
    g_st_poll_at = now_ms;
    if (speedtest_hist_sync() | speedtest_nodes_poll(now_ms)) return 1;
    return prev_state != g_st_state || prev_samples != g_st_samples || prev_installed != g_st_installed || prev_have_result != g_st_have_result ||
           strcmp(prev_phase, g_st_phase) || strcmp(prev_msg, g_st_msg) || strcmp(prev_err, g_st_err) ||
           strcmp(prev_node, g_st_node) || strcmp(prev_source, g_st_source) || strcmp(prev_ulmsg, g_st_ulmsg) ||
           fabs(prev_cur - g_st_cur_mbps) > 0.04 || fabs(prev_peak - g_st_cur_peak) > 0.04 ||
           fabs(prev_dl - g_st_dl_avg) > 0.04 || fabs(prev_ul - g_st_ul_avg) > 0.04 ||
           fabs(prev_ping - g_st_ping) > 0.04 || fabs(prev_jitter - g_st_jitter) > 0.04;
}

static void speedtest_start(void)
{
    char cmd[1024], extra[220] = "";
    const char *bin;
    speedtest_apply_saved_prefs();
    bin = speedtest_bin_path();
    g_st_installed = bin != NULL;
    if (!bin) {
        speedtest_clear_data();
        speedtest_hist_clear();
        snprintf(g_st_err, sizeof g_st_err, "未安装测速器");
        g_st_state = ST_STATE_MISSING;
        return;
    }
    if (speedtest_loop_mode() && !strcmp(g_st_dir, "both")) {
        char dl[512] = "", ul[512] = "";
        if (!strcmp(g_st_src, "custom")) speedtest_custom_urls(dl, sizeof dl, ul, sizeof ul);
        snprintf(g_st_dir, sizeof g_st_dir, "%s", (!strcmp(g_st_src, "custom") && !dl[0] && ul[0]) ? "ul" : "dl");
    }
    if (!strcmp(g_st_dir, "dl")) snprintf(extra, sizeof extra, " --no-upload");
    else if (!strcmp(g_st_dir, "ul")) snprintf(extra, sizeof extra, " --no-download");
    if (strcmp(g_st_src, "custom")) {
        if (g_st_multi > 1)
            snprintf(extra + strlen(extra), sizeof extra - strlen(extra), " --multi %d", g_st_multi);
        if (speedtest_node_ok(g_st_pick))
            snprintf(extra + strlen(extra), sizeof extra - strlen(extra), " --node '%s'", g_st_pick);
    }
    speedtest_clear_data();
    speedtest_hist_clear();
    snprintf(g_st_msg, sizeof g_st_msg, "正在启动");
    g_st_state = ST_STATE_RUNNING;
    speedtest_write_meta();
    if (speedtest_loop_mode()) {
        snprintf(cmd, sizeof cmd,
                 "rm -f " SPEEDTEST_LOG " " SPEEDTEST_LOOP_PID "; : > " SPEEDTEST_LOG "; touch " SPEEDTEST_LOOP_FLAG "; "
                 "%s test --json --continuous --log-file " SPEEDTEST_LOG " --src %s%s >/dev/null 2>&1 &",
                 bin, g_st_src, extra);
    } else {
        unlink(SPEEDTEST_LOOP_FLAG);
        unlink(SPEEDTEST_LOOP_PID);
        snprintf(cmd, sizeof cmd,
                 "rm -f " SPEEDTEST_LOG "; : > " SPEEDTEST_LOG "; %s test --json --src %s --dur %d%s > " SPEEDTEST_LOG " 2>&1 &",
                 bin, g_st_src, g_st_dur, extra);
    }
    g_st_scan_due = 1;                         /* look for the new process on the next poll */
    g_st_starting = 1;
    g_st_start_at = millis();
    if (system(cmd) != 0) {
        speedtest_hist_clear();
        g_st_starting = 0;
        snprintf(g_st_err, sizeof g_st_err, "启动失败");
        g_st_state = ST_STATE_FAIL;
    }
}

static void speedtest_stop(void)
{
    g_st_starting = 0;
    unlink(SPEEDTEST_LOOP_FLAG);
    system("if [ -s " SPEEDTEST_LOOP_PID " ]; then kill -9 $(cat " SPEEDTEST_LOOP_PID ") 2>/dev/null || true; fi; "
           "for p in $(pidof better-speedtest 2>/dev/null); do kill -9 $p; done");
    unlink(SPEEDTEST_LOOP_PID);
    unlink(SPEEDTEST_LOG);
    speedtest_clear_data();
    speedtest_hist_clear();
    g_st_installed = speedtest_binary_ready();
    g_st_state = g_st_installed ? ST_STATE_IDLE : ST_STATE_MISSING;
    snprintf(g_st_msg, sizeof g_st_msg, "已停止");
}

static int path_is_speedtest(const char *path)
{
    const char *base = strrchr(path, '/');
    if (!base) base = path; else base++;
    return !strcmp(base, "07-speedtest.html") || !strcmp(base, "speedtest.html") ||
           strstr(base, "-speedtest.html") != NULL;
}

static int path_is_signal_detail(const char *path)
{
    const char *base = strrchr(path, '/');
    if (!base) base = path; else base++;
    return !strcmp(base, "01a-cell.html") || strstr(base, "cell.html") != NULL;
}

static int path_is_signal_home(const char *path)
{
    const char *base = strrchr(path, '/');
    if (!base) base = path; else base++;
    return !strcmp(base, "01-signal.html");
}

static int path_is_signal_page(const char *path)
{
    return path_is_signal_home(path) || path_is_signal_detail(path);
}

static int signal_live_enabled(void)
{
    /* Raw reads may stay on for datad, but UI decoded cards obey parse only. */
    return SIG_SETTINGS && g_sig_parse;
}

static int speedtest_page_index(void)
{
    for (int i = 0; i < g_npages; i++)
        if (path_is_speedtest(g_pages[i])) return i;
    return -1;
}

static int subpage_name_ok(const char *name)
{
    size_t l;
    if (!name || !*name) return 0;
    if (strstr(name, "..") || strchr(name, '/') || strchr(name, '\\')) return 0;
    if (strpbrk(name, "\"'<>&")) return 0;
    l = strlen(name);
    return l > 5 && strcmp(name + l - 5, ".html") == 0;
}

/* Pulled sheets, as on the U30 Pro: the control center comes down from the top
 * edge, the SMS list up from the bottom edge. Each is an ordinary subpage
 * (taps, scrolling and act:backfunc work as usual); g_sheet only remembers
 * which edge pull opened it so the reverse pull can close it. */
#define SHEET_CONTROL 1
#define SHEET_SMS     2

/* "再点一次" for a tap that cuts devices or the link off (U60 only; the TOPFLOW acts at once, dev_is_tf): switching the
 * Wi-Fi off with devices on it, opening the hotspot, the other SIM card.  One action waits at a time, by its name
 * without "act:"; the second tap within ARM_MS runs it.  A tap ARM_DUP_MS or less after the first is the same finger
 * bouncing, and so is one just after it ran.  The power menu, messages, the updater and the TOPFLOW's own switches
 * have theirs. */
#define ARM_MS     4000
#define ARM_DUP_MS 350
static struct arm { char act[24]; uint32_t at; char done[24]; uint32_t done_at; int fresh; } g_arm;
static void arm_clear(void) { g_arm.act[0] = 0; }
/* a is the one waiting, whether or not its time is over by now (it is until the page is drawn again) */
static int arm_held(const char *a) { return g_arm.act[0] && !strcmp(g_arm.act, a); }
/* a waits for its second tap */
static int arm_is(const char *a, uint32_t now) { return arm_held(a) && (int32_t)(now - g_arm.at) < ARM_MS; }
/* a tapped: 1 run it now, 0 it waits (draw the page again) */
static int arm_ask(const char *a, uint32_t now)
{
    if (dev_is_tf()) return 1;
    if (arm_is(a, now)) {
        if ((int32_t)(now - g_arm.at) < ARM_DUP_MS) return 0;
        arm_clear();
        snprintf(g_arm.done, sizeof g_arm.done, "%s", a);
        g_arm.done_at = now;
        g_arm.fresh = 2;
        return 1;
    }
    snprintf(g_arm.act, sizeof g_arm.act, "%s", a);
    g_arm.at = now;
    g_arm.fresh = 1;
    return 0;
}
/* the page was drawn: both times count from when the tap's answer is on the screen, so that a finger bouncing while a
 * slow page was being drawn is no second tap either */
static void arm_shown(uint32_t now)
{
    if (g_arm.fresh == 1) g_arm.at = now;
    if (g_arm.fresh == 2) g_arm.done_at = now;
    g_arm.fresh = 0;
}
/* a third tap right after a ran: dropped (a switch would go back at once) */
static int arm_bounce(const char *a, uint32_t now)
{
    return g_arm.done[0] && !strcmp(g_arm.done, a) && (int32_t)(now - g_arm.done_at) < ARM_DUP_MS;
}
/* every turn of the main loop: 1 when the time to tap again just ran out (draw the page again) */
static int arm_tick(uint32_t now)
{
    if (g_arm.done[0] && (int32_t)(now - g_arm.done_at) >= ARM_DUP_MS) g_arm.done[0] = 0;
    if (!g_arm.act[0] || (int32_t)(now - g_arm.at) < ARM_MS) return 0;
    arm_clear();
    return 1;
}

static int g_sheet;

static void render(drm_disp_t *disp, const char *path);

static int subpage_open(const char *name)
{
    char path[300];
    size_t l;
    g_sheet = 0;
    arm_clear();
    if (!subpage_name_ok(name)) return 0;
    /* a model-specific copy (wifi.mu5252.html) wins over the shared page */
    l = strlen(name);
    snprintf(path, sizeof path, "%s/subpages/%.*s.%s.html", UI_DIR, (int)(l - 5), name, dev_tag());
    if (access(path, R_OK) != 0)
        snprintf(path, sizeof path, "%s/subpages/%s", UI_DIR, name);
    if (access(path, R_OK) != 0) return 0;
    snprintf(g_subpage, sizeof g_subpage, "%s", name);
    snprintf(g_subpage_path, sizeof g_subpage_path, "%s", path);
    g_scroll = 0;
    return 1;
}

/* The card of the firmware updater on the system page, from the line on the home page: that page, scrolled so that the
 * card is in the middle of the screen. */
static int update_card_open(drm_disp_t *disp)
{
    int x, y, w, h, maxs;
    for (int i = 0; i < g_npages; i++) {
        const char *base = strrchr(g_pages[i], '/');
        if (!base || !strstr(base, "-system.")) continue;
        g_sheet = 0;
        arm_clear();
        g_subpage[0] = g_subpage_path[0] = 0;
        g_cur = i;
        g_scroll = 0;
        render(disp, g_pages[i]);
        if (html_view_rect_nth(".updbtn", 0, &x, &y, &w, &h)) {
            maxs = g_page_h > disp->height ? g_page_h - disp->height : 0;
            g_scroll = y + h / 2 - disp->height / 2;
            if (g_scroll > maxs) g_scroll = maxs;
            if (g_scroll < 0) g_scroll = 0;
        }
        return 1;
    }
    return 0;
}

static int function_page_open(const char *name)
{
    char path[300];
    arm_clear();
    if (!subpage_name_ok(name)) return 0;
    snprintf(path, sizeof path, "%s/%s", FUNCTIONS_DIR, name);
    if (access(path, R_OK) != 0) return 0;
    snprintf(g_subpage, sizeof g_subpage, "func:%s", name);
    snprintf(g_subpage_path, sizeof g_subpage_path, "%s", path);
    g_scroll = 0;
    return 1;
}

static char g_toast[48];
static uint32_t g_toast_until;

static void subpage_close(void)
{
    g_sheet = 0;
    arm_clear();
    g_subpage[0] = 0;
    g_subpage_path[0] = 0;
    g_scroll = 0;
    g_toast[0] = 0;
    g_toast_until = 0;
}

/* the pages under the speed test (nodes-speedtest.html, about-speedtest.html) go back to it, where it was scrolled to */
static int g_st_scroll;
static int speedtest_child_open(const char *name)
{
    int at = g_scroll;
    if (!subpage_open(name)) return 0;
    g_st_scroll = at;
    return 1;
}
static void subpage_back(void)
{
    size_t l = strlen(g_subpage);
    int child = l > 15 && !strcmp(g_subpage + l - 15, "-speedtest.html");
    subpage_close();
    if (child && subpage_open("speedtest.html")) g_scroll = g_st_scroll;
}

#ifdef DEVUI_PLAIN_OPENWRT
/* ---- the Wi-Fi as a QR code (wifiqr.html) ---- */
static int g_qr_sel, g_qr_from_wifi;       /* the network shown; opened from the Wi-Fi page: back goes there */
static char g_qr_text[700];                /* what the code says, "" for none (built with the page) */
static int wifi_qr_open(void)
{
    int from = !strcmp(g_subpage, "wifi.html");
    if (!subpage_open("wifiqr.html")) return 0;
    g_qr_from_wifi = from;
    g_qr_sel = 0;
    return 1;
}
/* Bright enough for a camera while the code shows, the user's level when it goes.  A screen gone dark takes the code
 * with it: a password is not what the next one to press the key should see. */
static void wifi_qr_tick(void)
{
    int on = !strcmp(g_subpage, "wifiqr.html");
    if (on && !backlight_is_on()) { subpage_close(); on = 0; }
    if (!on) on = backlight_is_on() && !strcmp(g_subpage, "about-speedtest.html");
    if (on) { int m = backlight_max(); on = (m > 0 ? m : 255) * 85 / 100; }
    backlight_least(on);
}
#endif

/* joined without a password: open, or OWE (encrypted all the same) */
static int wifi_enc_keyless(const char *e) { return !strcmp(e, "none") || !strcmp(e, "owe"); }
/* Wi-Fi is off for certain: a band is known and none is on */
static int wifi_known_off(void)
{
    return (g_w24 >= 0 || g_w5 >= 0 || g_w6 >= 0) && g_w24 != 1 && g_w5 != 1 && g_w6 != 1;
}
/* the devices that lose their link with the Wi-Fi: the hotspot's and the guest network's (not USB; 0 when not known) */
static int wifi_devices(void)
{
    static devui_data_t live;
    return data_refresh_live(&live) ? live.clients_wifi + live.guest_clients : 0;
}
/* the small print under a Wi-Fi switch that waits for its second tap */
static const char *wifi_ask_text(void)
{
    static char t[80];
    int n = wifi_devices();
    if (n > 0) snprintf(t, sizeof t, "<span class='askt'>再点一次，%d 台会断网</span>", n);
    else       snprintf(t, sizeof t, "<span class='askt'>再点一次</span>");
    return t;
}

static const char *active_page_path(void)
{
    if (g_subpage[0]) return g_subpage_path;
    if (g_npages > 0 && g_cur >= 0 && g_cur < g_npages) return g_pages[g_cur];
    return "";
}

static int path_is_function_page(const char *path)
{
    size_t l = strlen(FUNCTIONS_DIR);
    return path && !strncmp(path, FUNCTIONS_DIR, l) && path[l] == '/';
}

static void function_label_from_name(char *dst, size_t cap, const char *name)
{
    size_t l;
    if (!dst || cap == 0) return;
    dst[0] = 0;
    if (!name) return;
    l = strlen(name);
    if (l > 5 && !strcmp(name + l - 5, ".html")) l -= 5;
    if (l >= cap) l = cap - 1;
    memcpy(dst, name, l);
    dst[l] = 0;
    for (size_t i = 0; dst[i]; i++)
        if (dst[i] == '_' || dst[i] == '-') dst[i] = ' ';
}

static int function_title_from_html(const char *html, char *dst, size_t cap)
{
    const char *p, *gt, *end;
    size_t l;
    if (!html || !dst || cap == 0) return 0;
    p = strcasestr(html, "<title");
    if (!p) return 0;
    gt = strchr(p, '>');
    if (!gt) return 0;
    gt++;
    end = strcasestr(gt, "</title>");
    if (!end || end <= gt) return 0;
    while (gt < end && (*gt == ' ' || *gt == '\t' || *gt == '\r' || *gt == '\n')) gt++;
    while (end > gt && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) end--;
    l = (size_t)(end - gt);
    if (l >= cap) l = cap - 1;
    memcpy(dst, gt, l);
    dst[l] = 0;
    return dst[0] != 0;
}

static void function_title_for_file(char *dst, size_t cap, const char *path, const char *name)
{
    char *html = read_file(path);
    if (html) {
        if (function_title_from_html(html, dst, cap)) {
            free(html);
            return;
        }
        free(html);
    }
    function_label_from_name(dst, cap, name);
}

static int g_st_home_open = 0;

static const char *speedtest_home_button_html(void)
{
    if (g_lock_state || !speedtest_binary_ready()) return "";
    return g_st_home_open ?
           "<a href='act:sttoggle' class='speed-home on'>收起测速</a>" :
           "<a href='act:sttoggle' class='speed-home'>网络测速</a>";
}

static const char *speedtest_function_tile_html(void)
{
    if (!speedtest_binary_ready()) return "";
    return "<a href='act:sub:speedtest.html' class='func-tile ft-speed'>"
           "<span class='func-ic' id='fic-speed'></span><span class='func-go'>&gt;</span>"
           "<span class='func-name'>网络测速</span>"
           "<span class='func-desc'>打开完整测速仪表盘</span>"
           "</a>";
}

/* TOPFLOW: the MU5252 page (the three lines' cards and this month's traffic) */
static const char *tf_function_tile_html(void)
{
    if (!dev_is_tf()) return "";
    return "<a href='act:sub:mu5252.html' class='func-tile ft-signal'>"
           "<span class='func-ic' id='fic-tf'></span><span class='func-go'>&gt;</span>"
           "<span class='func-name'>MU5252</span>"
           "<span class='func-desc'>三路切卡和本月流量</span>"
           "</a>";
}

static const char *custom_function_tiles_html(void)
{
    static char buf[8192];
    char names[32][64];
    int n = 0;
    DIR *dp;
    struct dirent *de;
    int o = 0;

    buf[0] = 0;
    mkdir(FUNCTIONS_DIR, 0755);
    dp = opendir(FUNCTIONS_DIR);
    if (!dp) return buf;
    while ((de = readdir(dp)) && n < 32) {
        if (de->d_name[0] == '.') continue;
        if (!subpage_name_ok(de->d_name)) continue;
        snprintf(names[n], sizeof names[n], "%s", de->d_name);
        n++;
    }
    closedir(dp);
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (strcmp(names[i], names[j]) > 0) {
                char t[64]; strcpy(t, names[i]); strcpy(names[i], names[j]); strcpy(names[j], t);
            }

    for (int i = 0; i < n; i++) {
        char path[300], raw[96], title[160], href[160];
        snprintf(path, sizeof path, "%s/%s", FUNCTIONS_DIR, names[i]);
        function_title_for_file(raw, sizeof raw, path, names[i]);
        html_esc(title, sizeof title, raw);
        html_esc(href, sizeof href, names[i]);
        o += snprintf(buf + o, sizeof buf - o,
                      "<a href=\"act:func:%s\" class=\"func-tile func-custom\">"
                      "<span class=\"func-ic\" id=\"fic-custom-%d\"></span><span class=\"func-go\">&gt;</span>"
                      "<span class=\"func-name\">%s</span>"
                      "<span class=\"func-desc\">自定义页面</span>"
                      "</a>",
                      href, i, title);
        if (o >= (int)sizeof(buf) - 256) break;
    }
    return buf;
}

/* ---- the speed test page (subpages/speedtest.html) ----
 * Four option rows, each a segmented control in the r53 manner (the same table track as #netseg: equal cells over the
 * card's width, one row, never wrapped): a landing finger only arms it, a horizontal drag or a tap takes it, a vertical
 * drag scrolls the page past it (seg_arm_at, speedtest_seg_apply).  While a run is on they are locked: dimmed, not
 * armed, a tap says 测速进行中. */
enum { SEG_ST_SRC = 5, SEG_ST_DIR, SEG_ST_DUR, SEG_ST_MULTI };
struct st_opt { const char *v, *lab; };
static const struct st_opt g_st_src_opts[] = { { "auto", "自动" }, { "cnspeed", "全球网测" }, { "ookla", "Ookla" }, { "cdn", "CDN" }, { "custom", "自定义" } };
static const struct st_opt g_st_dir_opts[] = { { "both", "上下行" }, { "dl", "仅下行" }, { "ul", "仅上行" } };
static const struct st_opt g_st_dur_opts[] = { { "10", "10秒" }, { "15", "15秒" }, { "20", "20秒" }, { "0", "持续" } };
static const struct st_opt g_st_multi_opts[] = { { "1", "单源" }, { "4", "多源聚合" } };
static int g_segdrag;   /* (defined with the gestures below) the segmented control being dragged: its cells unhighlighted */

static int speedtest_locked(void)
{
    return g_st_state == ST_STATE_RUNNING;
}

static const struct st_opt *speedtest_seg_opts(int which, int *n)
{
    switch (which) {
    case SEG_ST_SRC:   *n = 5; return g_st_src_opts;
    case SEG_ST_DIR:   *n = 3; return g_st_dir_opts;
    case SEG_ST_DUR:   *n = 4; return g_st_dur_opts;
    case SEG_ST_MULTI: *n = 2; return g_st_multi_opts;
    }
    *n = 0;
    return NULL;
}

static int speedtest_seg_active(int which)
{
    char v[16];
    int n;
    const struct st_opt *o = speedtest_seg_opts(which, &n);
    switch (which) {
    case SEG_ST_SRC: snprintf(v, sizeof v, "%s", speedtest_norm_src(g_st_src)); break;
    case SEG_ST_DIR: snprintf(v, sizeof v, "%s", speedtest_norm_dir(g_st_dir)); break;
    case SEG_ST_DUR: snprintf(v, sizeof v, "%d", speedtest_norm_dur(g_st_dur)); break;
    default:         snprintf(v, sizeof v, "%d", speedtest_norm_multi(g_st_multi)); break;
    }
    for (int k = 0; k < n; k++)
        if (!strcmp(o[k].v, v)) return k;
    return 0;
}

static const char *speedtest_seg_html(int which)
{
    static const char *const ids[] = { "stsrcseg", "stdirseg", "stdurseg", "stmultiseg" };
    static const char *const acts[] = { "stsrc", "stdir", "stdur", "stmulti" };
    static char bufs[4][720];
    int n, i = which - SEG_ST_SRC;
    const struct st_opt *opts = speedtest_seg_opts(which, &n);
    char *buf;
    int o, hl;
    if (!opts) return "";
    buf = bufs[i];
    hl = g_segdrag == which ? -1 : speedtest_seg_active(which);   /* while dragged the native box is the highlight */
    o = snprintf(buf, sizeof bufs[0], "<div id='%s' class='seg seg%d stseg2%s'>", ids[i], n, speedtest_locked() ? " dis" : "");
    for (int k = 0; k < n && o < (int)sizeof bufs[0]; k++)
        o += snprintf(buf + o, sizeof bufs[0] - (size_t)o, "<a href='act:%s:%s' class='segc%s%s'>%s</a>",
                      acts[i], opts[k].v, k == hl ? " seg-on" : "",
                      which == SEG_ST_DUR && !strcmp(opts[k].v, "0") ? " loop" : "", opts[k].lab);
    if (o < (int)sizeof bufs[0]) snprintf(buf + o, sizeof bufs[0] - (size_t)o, "</div>");
    return buf;
}

static const char *speedtest_src_html(void)   { return speedtest_seg_html(SEG_ST_SRC); }
static const char *speedtest_dir_html(void)   { return speedtest_seg_html(SEG_ST_DIR); }
static const char *speedtest_dur_html(void)   { return speedtest_seg_html(SEG_ST_DUR); }
static const char *speedtest_multi_html(void) { return speedtest_seg_html(SEG_ST_MULTI); }

/* option cell k of segmented control `which` picked (a tap, the end of a drag): applied and kept, or refused with a toast
 * while a run is on.  1 when applied. */
static int speedtest_seg_apply(int which, int k, uint32_t now)
{
    int n;
    const struct st_opt *opts = speedtest_seg_opts(which, &n);
    if (!opts || k < 0 || k >= n) return 0;
    if (speedtest_locked()) {
        snprintf(g_toast, sizeof g_toast, "测速进行中");
        g_toast_until = now + 1600;
        return 0;
    }
    switch (which) {
    case SEG_ST_SRC:
        if (strcmp(g_st_src, opts[k].v)) g_st_pick[0] = 0;      /* the node was one of the other source */
        snprintf(g_st_src, sizeof g_st_src, "%s", opts[k].v);
        g_st_picked = 1;
        break;
    case SEG_ST_DIR:
        snprintf(g_st_dir, sizeof g_st_dir, "%s", opts[k].v);
        if (!strcmp(g_st_dir, "both") && g_st_dur == 0) g_st_dur = 15;
        break;
    case SEG_ST_DUR:
        g_st_dur = speedtest_norm_dur(atoi(opts[k].v));
        if (g_st_dur == 0 && !strcmp(g_st_dir, "both")) {
            char dl[512] = "", ul[512] = "";
            if (!strcmp(g_st_src, "custom")) speedtest_custom_urls(dl, sizeof dl, ul, sizeof ul);
            snprintf(g_st_dir, sizeof g_st_dir, "%s", (!strcmp(g_st_src, "custom") && !dl[0] && ul[0]) ? "ul" : "dl");
        }
        break;
    case SEG_ST_MULTI: g_st_multi = speedtest_norm_multi(atoi(opts[k].v)); break;
    }
    save_settings();
    return 1;
}

/* act:stsrc:<v>, act:stdir:<v>, act:stdur:<v>, act:stmulti:<v> (a tap on an option cell, the links of the segments); 1 when
 * `a` was one of them */
static int speedtest_option_act(const char *a, uint32_t now)
{
    static const char *const acts[] = { "stsrc:", "stdir:", "stdur:", "stmulti:" };
    for (int i = 0; i < 4; i++) {
        size_t l = strlen(acts[i]);
        int n;
        const struct st_opt *opts;
        if (strncmp(a, acts[i], l)) continue;
        opts = speedtest_seg_opts(SEG_ST_SRC + i, &n);
        for (int k = 0; k < n; k++)
            if (!strcmp(a + l, opts[k].v)) { (void)speedtest_seg_apply(SEG_ST_SRC + i, k, now); break; }
        return 1;
    }
    return 0;
}

static const char *speedtest_src_label(const char *v)
{
    for (size_t k = 0; k < sizeof g_st_src_opts / sizeof g_st_src_opts[0]; k++)
        if (!strcmp(g_st_src_opts[k].v, v)) return k == 0 ? "自动择优" : g_st_src_opts[k].lab;
    return v && v[0] ? v : "-";
}

static const char *speedtest_loop_hint_html(void)
{
    if (!speedtest_loop_mode()) return "";
    return "<div class='stloop-warn'>持续拉流为单向不间断传输，手动停止前不会中断，注意流量消耗。</div>";
}

static const char *speedtest_install_html(void)
{
    static char buf[320], esc[160];
    const char *bin = speedtest_bin_path();
    if (bin) return "";
    html_esc(esc, sizeof esc, SPEEDTEST_BIN_PRIMARY);
    snprintf(buf, sizeof buf, "<div class='sthint bad'>未安装测速器：<span class='mono'>%s</span></div>", esc);
    return buf;
}

static float dial_clamp(float v);
#define WRAP_TAIL 1
#define WRAP_FLAT 2
static void html_wrap(char *dst, size_t cap, const char *src, int px, int w1, int w2, int lines, int how);

static const char *speedtest_action_html(void)
{
    if (g_st_installed <= 0) return "<span class='stbtn dis'>安装后可用</span>";
    if (g_st_state == ST_STATE_RUNNING) return "<a href='act:ststop' class='stbtn stop'>停止测速</a>";
    if (speedtest_loop_mode()) return "<a href='act:ststart' class='stbtn loop'>开始持续拉流</a>";
    return "<a href='act:ststart' class='stbtn'>开始测速</a>";
}

/* where the run is, for the ring (its colour) and the pill under it */
enum { SG_IDLE, SG_PREP, SG_PING, SG_DL, SG_UL, SG_DONE, SG_FAIL };
static int speedtest_stage(void)
{
    if (g_st_state == ST_STATE_MISSING || g_st_state == ST_STATE_FAIL) return SG_FAIL;
    if (g_st_state != ST_STATE_RUNNING) return g_st_have_result ? SG_DONE : SG_IDLE;
    if (g_st_have_result) return SG_DONE;                    /* the loop, between two rounds */
    if (!strcmp(g_st_phase, "download")) return SG_DL;
    if (!strcmp(g_st_phase, "upload")) return SG_UL;
    if (!strcmp(g_st_phase, "probe")) return SG_PING;
    if (!strcmp(g_st_phase, "node")) {
        if (strstr(g_st_msg, " 下载中")) return SG_DL;
        if (strstr(g_st_msg, " 上传中")) return SG_UL;
        if (strstr(g_st_msg, " ping=")) return SG_PING;
    }
    return SG_PREP;
}

/* a speed: one decimal below 1000, as on the web page */
static void speedtest_num(char *dst, size_t cap, double v)
{
    if (v < 0.0) v = 0.0;
    snprintf(dst, cap, v >= 999.95 ? "%.0f" : "%.1f", v);
}

/* what the ring shows: the speed now, or the result (the upload where only that was measured); -1 for none */
static double speedtest_display_mbps(int *up)
{
    int sg = speedtest_stage();
    *up = 0;
    if (sg == SG_DL || sg == SG_UL) { *up = sg == SG_UL; return g_st_cur_mbps; }
    if (sg != SG_DONE) return -1.0;
    *up = g_st_dl_avg <= 0.0 && g_st_ul_avg > 0.0;
    return *up ? g_st_ul_avg : g_st_dl_avg;
}

/* how far round a speed goes: 0 .. 1, even steps for 10, 100, 1000 rather than for the Mbps (5000 is all the way) */
static float speedtest_level(double mbps)
{
    if (mbps <= 0.0) return 0.f;
    return dial_clamp((float)(log1p(mbps / 10.0) / log1p(500.0)));
}

/* the ring follows the speed in a few steps between two samples (one a second); it stands still otherwise */
static float g_st_ring;
static uint32_t g_st_ring_at;
static float speedtest_ring(void)
{
    int up;
    float to = speedtest_level(speedtest_display_mbps(&up));
    uint32_t now = millis(), dt = now - g_st_ring_at;
    g_st_ring_at = now;
    if (g_st_state != ST_STATE_RUNNING || dt > 2000 || fabsf(to - g_st_ring) < .004f) g_st_ring = to;
    else g_st_ring += (to - g_st_ring) * (1.f - expf(-(float)dt / 260.f));
    return g_st_ring;
}
/* 1 while the ring has somewhere to go, or turns (nothing measured yet) */
static int speedtest_moving(void)
{
    int up, sg = speedtest_stage();
    if (g_st_state != ST_STATE_RUNNING) return 0;
    return sg == SG_PREP || sg == SG_PING || fabsf(speedtest_level(speedtest_display_mbps(&up)) - g_st_ring) >= .004f;
}

/* the state in one word for the pill in the opening of the ring, and its class */
static const char *speedtest_phase_pill(const char **cls)
{
    int sg = speedtest_stage();
    *cls = "idle";
    if (g_st_state == ST_STATE_MISSING) { *cls = "fail"; return "未安装"; }
    switch (sg) {
    case SG_FAIL: *cls = "fail"; return "测速失败";
    case SG_DL:   *cls = "dl"; return "下行测速";
    case SG_UL:   *cls = "ul"; return "上行测速";
    case SG_PING: *cls = "run"; return strcmp(g_st_phase, "probe") ? "测延迟" : "探测节点";
    case SG_PREP: *cls = "run"; return speedtest_loop_mode() ? "持续拉流中" : g_st_phase[0] ? speedtest_phase_label(g_st_phase) : "准备测速";
    case SG_DONE: *cls = "done"; return g_st_state == ST_STATE_RUNNING ? "循环测速中" : "测速完成";
    }
    return "待机就绪";
}

/* the ring (drawn over #st-gauge-dial by draw_speedtest_widgets, with the speed in it) and the state in its opening */
static const char *speedtest_dial_html(void)
{
    static char buf[320];
    const char *cls, *pill = speedtest_phase_pill(&cls);
    snprintf(buf, sizeof buf,
             "<div class='st-card st-gauge'><div id='st-gauge-dial' class='st-gauge-dial'></div>"
             "<div class='st-pillrow'><span class='st-pill %s'>%s</span></div></div>", cls, pill);
    return buf;
}

/* down, up, ping, jitter.  The speeds and their peaks change with every sample: drawn over #st-v-.. and #st-p-.. */
static const char *speedtest_result_card_html(void)
{
    static char buf[900];
    char ping[48], jit[48];
    if (g_st_have_ping) snprintf(ping, sizeof ping, "%.1f<small> ms</small>", g_st_ping);
    else snprintf(ping, sizeof ping, "<span class='dim'>--</span>");
    if (g_st_have_result) snprintf(jit, sizeof jit, "%.1f<small> ms</small>", g_st_jitter);
    else snprintf(jit, sizeof jit, "<span class='dim'>--</span>");
    snprintf(buf, sizeof buf,
             "<div class='st-card st-res'><table class='st-rt'>"
             "<tr class='st-r1'><td class='rl'><div class='st-rl'><div id='st-p-dl' class='st-rp'></div><span class='l1d'>↓</span> 下行</div><div id='st-v-dl' class='st-rv'></div></td>"
             "<td class='rr'><div class='st-rl'><div id='st-p-ul' class='st-rp'></div><span class='l2d'>↑</span> 上行</div><div id='st-v-ul' class='st-rv'></div></td></tr>"
             "<tr class='st-r2'><td class='rl'><div id='st-ping' class='st-rk'>延迟<b>%s</b></div></td><td class='rr'><div id='st-jit' class='st-rk'>抖动<b>%s</b></div></td></tr>"
             "</table></div>", ping, jit);
    return buf;
}

/* "电信/上海/上海" -> "电信 · 上海" */
static void speedtest_place(char *dst, size_t cap, const char *msg)
{
    char m[160], *save, last[160] = "";
    size_t o = 0;
    dst[0] = 0;
    if (strchr(msg, ' ')) { snprintf(dst, cap, "%s", msg); return; }     /* a sentence */
    snprintf(m, sizeof m, "%s", msg);
    for (char *p = strtok_r(m, "/", &save); p && o < cap; p = strtok_r(NULL, "/", &save)) {
        if (!strcmp(p, last)) continue;
        o += (size_t)snprintf(dst + o, cap - o, "%s%s", o ? " · " : "", p);
        snprintf(last, sizeof last, "%s", p);
    }
}

/* the four best sources at once?  A node chosen of Ookla or CDN is tested alone whatever the option says (testCDN). */
static int speedtest_multi_used(void)
{
    return strcmp(g_st_src, "custom") && g_st_multi > 1 && !(g_st_pick[0] && strcmp(g_st_src, "cnspeed"));
}

/* One line for the source and the node: what the next run uses (a tap chooses), what this one uses, where the last one
 * went, or why it failed. */
static const char *speedtest_node_row_html(void)
{
    static char buf[1500];
    char raw[320], line[700];
    const char *src = g_st_src, *cls = "";
    int run = g_st_state == ST_STATE_RUNNING;
    if (run) {
        if (g_st_run_node[0]) snprintf(raw, sizeof raw, "%s", g_st_run_node);
        else if (!strcmp(g_st_phase, "geo")) speedtest_place(raw, sizeof raw, g_st_msg);
        else snprintf(raw, sizeof raw, "%s", g_st_msg[0] && strncmp(g_st_msg, "iface=", 6) ? g_st_msg : "正在准备");
    } else if (g_st_state == ST_STATE_MISSING) {
        snprintf(raw, sizeof raw, "安装测速器后可用");
    } else if (g_st_state == ST_STATE_FAIL && !g_st_picked) {
        snprintf(raw, sizeof raw, "%s", g_st_err[0] ? g_st_err : "测速失败");
        cls = " bad";
    } else if (g_st_have_result && !g_st_picked) {
        src = g_st_source[0] ? g_st_source : g_st_src;
        snprintf(raw, sizeof raw, "%s%s%s", g_st_node[0] ? g_st_node : "-", g_st_carrier[0] ? " · " : "", g_st_carrier);
    } else if (!strcmp(g_st_src, "custom")) {
        char dl[512], ul[512], dh[128], uh[128];
        speedtest_custom_urls(dl, sizeof dl, ul, sizeof ul);
        speedtest_url_host(dl, dh, sizeof dh);
        speedtest_url_host(ul, uh, sizeof uh);
        if (!dl[0] && !ul[0]) {
            snprintf(raw, sizeof raw, "未配置链接，请在网页端填写");
            cls = " bad";
        } else if (dl[0] && ul[0]) {
            if (!strcmp(dh, uh) && dh[0]) snprintf(raw, sizeof raw, "↓↑ %s", dh);
            else snprintf(raw, sizeof raw, "↓ %s · ↑ %s", dh[0] ? dh : dl, uh[0] ? uh : ul);
        } else if (dl[0]) {
            snprintf(raw, sizeof raw, "↓ %s（仅下载）", dh[0] ? dh : dl);
        } else {
            snprintf(raw, sizeof raw, "↑ %s（仅上传）", uh[0] ? uh : ul);
        }
    } else {
        snprintf(raw, sizeof raw, "%s", g_st_pick[0] ? g_st_pick : "自动选择节点");
    }
    html_wrap(line, sizeof line, raw, 13, 244, 244, 1, WRAP_FLAT);
    snprintf(buf, sizeof buf,
             "<%s class='st-card st-node'><span class='st-ng'>%s</span><span class='st-nt'>%s%s</span><span class='st-ns%s'>%s</span></%s>",
             g_st_state == ST_STATE_MISSING ? "div" : "a href='act:stnodes'", run || g_st_state == ST_STATE_MISSING ? "" : "&gt;", speedtest_src_label(src),
             speedtest_multi_used() ? " · 多源聚合" : "", cls, line, g_st_state == ST_STATE_MISSING ? "div" : "a");
    return buf;
}

/* the live curves, side by side: download in the theme's first colour, upload in its second */
static const char *speedtest_lines_html(void)
{
    return "<div class='st-card st-lines'><table class='st-rt'><tr>"
           "<td class='rl'><div class='st-rl'><span class='l1d'>↓</span> 下行曲线</div><div id='st-chart-dl' class='st-line-chart'></div></td>"
           "<td class='rr'><div class='st-rl'><span class='l2d'>↑</span> 上行曲线</div><div id='st-chart-ul' class='st-line-chart'></div></td>"
           "</tr></table></div>";
}

/* the options: direction, time per direction (the loop warned about), one source or four */
static const char *speedtest_options_html(void)
{
    static char buf[4200];
    int is_custom = !strcmp(speedtest_norm_src(g_st_src), "custom");
    if (is_custom) {
        snprintf(buf, sizeof buf,
                 "<div class='st-card st-options'>"
                 "<div class='st-caption first'>测速源</div>%s"
                 "<div class='st-caption'>方向</div>%s"
                 "<div class='st-caption'>单向时长</div>%s"
                 "%s"
                 "</div>",
                 speedtest_src_html(), speedtest_dir_html(), speedtest_dur_html(), speedtest_loop_hint_html());
    } else {
        snprintf(buf, sizeof buf,
                 "<div class='st-card st-options'>"
                 "<div class='st-caption first'>测速源</div>%s"
                 "<div class='st-caption'>方向</div>%s"
                 "<div class='st-caption'>单向时长</div>%s"
                 "%s"
                 "<div class='st-caption'>并发</div>%s"
                 "</div>",
                 speedtest_src_html(), speedtest_dir_html(), speedtest_dur_html(), speedtest_loop_hint_html(), speedtest_multi_html());
    }
    return buf;
}

/* the last results: three, or all of them after a tap on the title */
#define ST_RUNS_SHORT 3
static int g_st_hist_all;
static const char *speedtest_history_html(const char *path)
{
    static char buf[ST_RUNS * 900 + 600];
    static int gen = -1, all;
    size_t o;
    if (!path || !path_is_speedtest(path)) return "";
    if (gen == g_st_runs_gen && all == g_st_hist_all) return buf;
    gen = g_st_runs_gen;
    all = g_st_hist_all;
    o = (size_t)snprintf(buf, sizeof buf, "<div class='st-card st-hist'>");
    if (g_st_nruns > ST_RUNS_SHORT)
        o += (size_t)snprintf(buf + o, sizeof buf - o, "<a href='act:sthist' class='st-hh'>最近记录<span class='st-hm'>%s</span></a>", all ? "收起" : "全部");
    else
        o += (size_t)snprintf(buf + o, sizeof buf - o, "<div class='st-hh'>最近记录</div>");
    if (!g_st_nruns) o += (size_t)snprintf(buf + o, sizeof buf - o, "<div class='st-hnone'>还没有测速记录</div>");
    for (int i = 0; i < g_st_nruns && (all || i < ST_RUNS_SHORT); i++) {
        const struct st_run *r = &g_st_runs[i];
        char dl[16] = "--", ul[16] = "--", when[24], raw[160], node[500];
        time_t t = (time_t)r->ts;
        struct tm tm;
        if (r->dl > 0) speedtest_num(dl, sizeof dl, r->dl);
        if (r->ul > 0) speedtest_num(ul, sizeof ul, r->ul);
        localtime_r(&t, &tm);
        strftime(when, sizeof when, "%m-%d %H:%M", &tm);
        snprintf(raw, sizeof raw, "%s · %s", speedtest_src_label(r->src), r->node[0] ? r->node : "-");
        html_wrap(node, sizeof node, raw, 12, 200, 200, 1, WRAP_FLAT);
        o += (size_t)snprintf(buf + o, sizeof buf - o,
                              "<div class='st-hr'><div class='st-h1'><span class='st-hv'><span class='l1d'>↓</span> %s <span class='l2d u'>↑</span> %s</span>%s</div>"
                              "<div class='st-h2'><span class='st-hv'>%.0f ms</span>%s</div></div>", dl, ul, when, r->ping, node);
    }
    snprintf(buf + o, sizeof buf - o, "</div>");
    return buf;
}

/* whose work it is */
static const char *speedtest_about_html(void)
{
    return "<a href='act:stabout' class='st-card st-about'><span class='st-ng'>&gt;</span>"
           "<span class='st-nt'>better-speedtest</span><span class='st-ns'>开源项目 · 作者 Gaimoydev</span>"
           "<span class='st-url'>" SPEEDTEST_REPO "</span></a>";
}

/* a node's name on one line, or on two: broken after a word, and where it is longer still its end is on the second, for
 * long names differ there.  1 for one line, 2 for two. */
static int speedtest_name_html(char *dst, size_t cap, const char *name, int px, int w)
{
    char head[96];
    size_t n = 0, word = 0, l;
    if (html_view_text_width_px(name, px) <= w) { html_wrap(dst, cap, name, px, w, w, 1, WRAP_FLAT); return 1; }
    for (size_t i = 0; name[i] && i + 5 < sizeof head; i = n) {
        for (n = i + 1; (name[n] & 0xC0) == 0x80; n++) { }
        snprintf(head, sizeof head, "%.*s", (int)n, name);
        if (html_view_text_width_px(head, px) > w) { n = i; break; }
        if (name[n] == ' ') word = n;
    }
    if (word > n / 2) n = word;                      /* (Chinese, or one endless word: at the edge) */
    snprintf(head, sizeof head, "%.*s", (int)n, name);
    html_wrap(dst, cap, head, px, w, w, 1, WRAP_FLAT);
    l = strlen(dst);
    if (l + 8 < cap) l += (size_t)snprintf(dst + l, cap - l, "<br>");
    while (name[n] == ' ') n++;
    html_wrap(dst + l, cap - l, name + n, px, w, w, 1, WRAP_TAIL | WRAP_FLAT);
    return 2;
}

/* nodes-speedtest.html: the best node, or one of the list; the source above it says which are shown */
#define ST_NODES_SHOWN 32
#define ST_NODES_PX    (ST_NODES_SHOWN * 52)      /* their height, 52 or 71 px each: the page fits the scroll buffer */
static const char *speedtest_nodes_html(const char *path)
{
    static char buf[ST_NODES_SHOWN * 1100 + 1200];
    const char *src = speedtest_norm_src(g_st_src);
    int any = !strcmp(src, "auto"), shown = 0, more = 0, px = 0;
    size_t o;
    if (!path || !strstr(path, "nodes-speedtest.html")) return "";
    if (!strcmp(src, "custom")) {
        char dl[512], ul[512], dline[700], uline[700];
        speedtest_custom_urls(dl, sizeof dl, ul, sizeof ul);
        if (!dl[0] && !ul[0]) {
            snprintf(buf, sizeof buf,
                     "<div class='st-card st-nmsg'>尚未配置自定义链接<br>请打开网页端「网络测速」填写下载或上传链接</div>"
                     "<a href='act:stnode:custom' class='st-card st-nre acc'>返回测速</a>");
        } else {
            html_wrap(dline, sizeof dline, dl[0] ? dl : "未配置", 12, 244, 244, 2, WRAP_FLAT);
            html_wrap(uline, sizeof uline, ul[0] ? ul : "未配置", 12, 244, 244, 2, WRAP_FLAT);
            snprintf(buf, sizeof buf,
                     "<div class='st-card st-nlist'>"
                     "<div class='st-nl'><span class='st-nt'>自定义下载链接</span><span class='st-ns'>%s</span></div>"
                     "<div class='st-nl'><span class='st-nt'>自定义上传链接</span><span class='st-ns'>%s</span></div>"
                     "</div>"
                     "<a href='act:stnode:custom' class='st-card st-nre acc'>使用自定义链接</a>",
                     dline, uline);
        }
        return buf;
    }
    o = (size_t)snprintf(buf, sizeof buf, "<a href='act:stnode:auto' class='st-card st-nd'><span class='st-nk'>%s</span>"
                         "<span class='st-nt'>自动选择</span><span class='st-ns'>测速时就近择优</span></a>", g_st_pick[0] ? "" : "已选");
    if (g_st_nodes_state == ST_NODES_BUSY)
        o += (size_t)snprintf(buf + o, sizeof buf - o, "<div class='st-card st-nmsg'>正在获取节点</div>");
    for (int i = 0; i < g_st_nnodes && g_st_nodes_state == ST_NODES_OK; i++) {
        const struct st_node *n = &g_st_nodes[i];
        char name[700], raw[120], sub[400];
        if (!any && strcmp(n->src, src)) continue;
        px += speedtest_name_html(name, sizeof name, n->name, 14, 232) == 2 ? 71 : 52;
        if (px > ST_NODES_PX) { more++; continue; }
        snprintf(raw, sizeof raw, "%s%s%s", speedtest_src_label(n->src), n->where[0] ? " · " : "", n->where);
        html_wrap(sub, sizeof sub, raw, 12, 232, 232, 1, WRAP_FLAT);
        o += (size_t)snprintf(buf + o, sizeof buf - o, "%s<a href='act:stnode:%d' class='st-nl'><span class='st-nk'>%s</span><span class='st-nt'>%s</span><span class='st-ns'>%s</span></a>",
                              shown ? "" : "<div class='st-card st-nlist'>", i, !strncmp(g_st_pick, n->name, ST_PICK_MAX - 3) ? "已选" : "", name, sub);
        shown++;
    }
    if (shown) o += (size_t)snprintf(buf + o, sizeof buf - o, "</div>");
    if (more) o += (size_t)snprintf(buf + o, sizeof buf - o, "<div class='st-nmore'>还有 %d 个，选测速源可缩小范围</div>", more);
    if (!shown && g_st_nodes_state != ST_NODES_BUSY)
        o += (size_t)snprintf(buf + o, sizeof buf - o, "<div class='st-card st-nmsg'>没有取到节点</div>");
    if (g_st_nodes_state != ST_NODES_BUSY)
        snprintf(buf + o, sizeof buf - o, "<a href='act:streload' class='st-card st-nre acc'>重新获取</a>");
    return buf;
}

/* the actions of the page but its options; 1 when `a` was one of them */
static int speedtest_page_act(const char *a, uint32_t now)
{
    if (!strcmp(a, "sthist")) { g_st_hist_all = !g_st_hist_all; return 1; }
    if (!strcmp(a, "stabout")) { (void)speedtest_child_open("about-speedtest.html"); return 1; }
    if (!strcmp(a, "stnodes")) {
        if (speedtest_locked()) { snprintf(g_toast, sizeof g_toast, "测速进行中"); g_toast_until = now + 1600; }
        else if (speedtest_child_open("nodes-speedtest.html")) speedtest_nodes_ask(0);
        return 1;
    }
    if (!strcmp(a, "streload")) { speedtest_nodes_ask(1); g_scroll = 0; return 1; }
    if (!strncmp(a, "stnode:", 7)) {
        int i = atoi(a + 7), sc = g_st_scroll;
        if (speedtest_locked()) return 1;
        if (!strcmp(a + 7, "auto")) g_st_pick[0] = 0;
        else if (!strcmp(a + 7, "custom")) { g_st_pick[0] = 0; snprintf(g_st_src, sizeof g_st_src, "custom"); save_settings(); }
        else if (a[7] >= '0' && a[7] <= '9' && i < g_st_nnodes) {
            size_t l = strlen(g_st_nodes[i].name);           /* the program looks for a part of the name: its start will do */
            if (l > ST_PICK_MAX) for (l = ST_PICK_MAX; l && (g_st_nodes[i].name[l] & 0xC0) == 0x80; l--) { }
            snprintf(g_st_pick, sizeof g_st_pick, "%.*s", (int)l, g_st_nodes[i].name);
            snprintf(g_st_src, sizeof g_st_src, "%s", g_st_nodes[i].src);   /* only this source knows it */
            save_settings();
        }
        g_st_picked = 1;
        subpage_back();
        g_scroll = sc;
        return 1;
    }
    return 0;
}

static const char *speedtest_home_inline_html(void)
{
    static char buf[9000];
    if (g_lock_state || !g_st_home_open || !speedtest_binary_ready()) return "";
    snprintf(buf, sizeof buf,
             "<div class='st-home-panel'>%s%s<div class='st-actionbar'>%s</div>%s%s</div>",
             speedtest_dial_html(), speedtest_result_card_html(), speedtest_action_html(), speedtest_lines_html(), speedtest_options_html());
    return buf;
}

/* (the r53 name of the result card) */
static const char *speedtest_log_card_html(void)
{
    return speedtest_result_card_html();
}

static int hsr_freq_is_whitelist(long arfcn)
{
    static const long hsr_arfcn[] = {
        507150, 527070, 531390, 153370,
        505230, 627744, 634464, 423630
    };

    for (size_t i = 0; i < sizeof(hsr_arfcn) / sizeof(hsr_arfcn[0]); i++)
        if (arfcn == hsr_arfcn[i])
            return 1;
    return 0;
}

static int hsr_freq_hint(int mcc, const char *arfcn)
{
    char *end = NULL;
    long v;

    if (mcc != 460 || !arfcn || !arfcn[0] || !strcmp(arfcn, "-"))
        return 0;
    v = strtol(arfcn, &end, 10);
    if (end == arfcn || v <= 0)
        return 0;
    return hsr_freq_is_whitelist(v);
}

#define SIGNAL_MAX_CARRIERS 16
#define SIGNAL_MAX_NEIGHBORS 16

struct signal_carrier_metric {
    int valid;
    int used;
    char name[32];
    char type[16];
    char pci[16];
    char arfcn[32];
    char rb[16];
    char grants[16];
    char dl_rb[16];
    char dl_grants[16];
    char ul_rb[16];
    char ul_grants[16];
    char mcs[16];
    char modulation[32];
    char mimo[48];
    char layers[16];
    char bler[16];
    char ssb[16];
    char serving_ssb[16];
    char ml1_rsrp[16];
    char ml1_rsrq[16];
    char ml1_sinr[16];
};

struct signal_neighbor_metric {
    int valid;
    char pci[16];
    char band[24];
    char arfcn[32];
    char rsrp[16];
    char rsrq[16];
};

static void signal_carrier_metric_reset(struct signal_carrier_metric *c)
{
    if (!c) return;
    memset(c, 0, sizeof *c);
    snprintf(c->name, sizeof c->name, "-");
    snprintf(c->type, sizeof c->type, "-");
    snprintf(c->pci, sizeof c->pci, "-");
    snprintf(c->arfcn, sizeof c->arfcn, "-");
    snprintf(c->rb, sizeof c->rb, "-");
    snprintf(c->grants, sizeof c->grants, "-");
    snprintf(c->dl_rb, sizeof c->dl_rb, "-");
    snprintf(c->dl_grants, sizeof c->dl_grants, "-");
    snprintf(c->ul_rb, sizeof c->ul_rb, "-");
    snprintf(c->ul_grants, sizeof c->ul_grants, "-");
    snprintf(c->mcs, sizeof c->mcs, "-");
    snprintf(c->modulation, sizeof c->modulation, "-");
    snprintf(c->mimo, sizeof c->mimo, "-");
    snprintf(c->layers, sizeof c->layers, "-");
    snprintf(c->bler, sizeof c->bler, "-");
    snprintf(c->ssb, sizeof c->ssb, "-");
    snprintf(c->serving_ssb, sizeof c->serving_ssb, "-");
    snprintf(c->ml1_rsrp, sizeof c->ml1_rsrp, "-");
    snprintf(c->ml1_rsrq, sizeof c->ml1_rsrq, "-");
    snprintf(c->ml1_sinr, sizeof c->ml1_sinr, "-");
}

static void signal_neighbor_metric_reset(struct signal_neighbor_metric *n)
{
    if (!n) return;
    memset(n, 0, sizeof *n);
    snprintf(n->pci, sizeof n->pci, "-");
    snprintf(n->band, sizeof n->band, "-");
    snprintf(n->arfcn, sizeof n->arfcn, "-");
    snprintf(n->rsrp, sizeof n->rsrp, "-");
    snprintf(n->rsrq, sizeof n->rsrq, "-");
}

static const char *signal_carrier_val(const char *v)
{
    return signal_value_present(v) ? v : "-";
}

/* "RB 100/20": one figure, or a downlink / uplink pair, where there is any */
static int metric_item(char *dst, size_t cap, int o, const char *name, const char *v, const char *v2)
{
    char a[64], b[64] = "";
    int n;
    if (!signal_value_present(v) && !(v2 && signal_value_present(v2))) return o;
    html_esc(a, sizeof a, signal_carrier_val(v));
    if (v2) html_esc(b, sizeof b, signal_carrier_val(v2));
    n = snprintf(dst + o, cap - (size_t)o, "%s%s %s%s%s", o ? " · " : "", name, a, v2 ? "/" : "", b);
    if (n < 0 || (size_t)n >= cap - (size_t)o) { dst[o] = 0; return o; }   /* whole figures only */
    return o + n;
}

/* the extra figures of the signalling reader: one quiet line under the carrier, only what there is */
static void carrier_metric_html(char *dst, size_t cap, const struct signal_carrier_metric *m, int is_nr)
{
    char t[600] = "";
    int o = 0;

    if (!dst || cap == 0) return;
    dst[0] = 0;
    if (!m || !m->valid) return;
    if (is_nr) o = metric_item(t, sizeof t, o, "MIMO", m->mimo, NULL);
    else       o = metric_item(t, sizeof t, o, "MCS", signal_value_present(m->modulation) ? m->modulation : m->mcs, NULL);
    o = metric_item(t, sizeof t, o, "L", m->layers, NULL);
    if (is_nr) {
        o = metric_item(t, sizeof t, o, "G", m->dl_grants, m->ul_grants);
        o = metric_item(t, sizeof t, o, "RB", m->dl_rb, m->ul_rb);
    } else {
        o = metric_item(t, sizeof t, o, "G", m->grants, NULL);
        o = metric_item(t, sizeof t, o, "RB", m->rb, NULL);
    }
    o = metric_item(t, sizeof t, o, "BLER", m->bler, NULL);
    if (is_nr) o = metric_item(t, sizeof t, o, "SSB", signal_value_present(m->serving_ssb) ? m->serving_ssb : m->ssb, NULL);
    o = metric_item(t, sizeof t, o, "ML1 RSRP", m->ml1_rsrp, NULL);
    o = metric_item(t, sizeof t, o, "ML1 RSRQ", m->ml1_rsrq, NULL);
    o = metric_item(t, sizeof t, o, "ML1 SINR", m->ml1_sinr, NULL);
    if (o) snprintf(dst, cap, "<div class='car-x'>%s</div>", t);
}

/* ---- the carriers of the signal page ----
 * As the web page's card (luci-app-u60pro, carriers.js): the bandwidth in use in the title, then a line for each: band,
 * role and bandwidth, RSRP and SINR, four bars.  A carrier the network keeps configured but switched off (state
 * deactivated, or the -140 dBm floor) stands by: grey, no figures, not in the sum. */
struct carrier {
    char band[12], rsrp[12], sinr[12];     /* "": not known */
    int  mhz;                              /* 0: not known */
    int  first, standby, hsr;              /* first: the serving cell of its network */
    const struct signal_carrier_metric *metric;
};
static struct carrier g_cars[SIGNAL_MAX_CARRIERS];
static int g_cars_n;

static void car_add(const char *band, const char *bw, const char *rsrp, const char *sinr, int first, int standby, int hsr,
                    const struct signal_carrier_metric *metric)
{
    struct carrier *c;
    if (g_cars_n >= SIGNAL_MAX_CARRIERS) return;
    c = &g_cars[g_cars_n++];
    memset(c, 0, sizeof *c);
    snprintf(c->band, sizeof c->band, "%s", band);
    if (signal_value_present(rsrp) && atof(rsrp) < 0 && atof(rsrp) > -140.0)
        snprintf(c->rsrp, sizeof c->rsrp, "%.4g", atof(rsrp));
    if (signal_value_present(sinr)) snprintf(c->sinr, sizeof c->sinr, "%.3g", atof(sinr));
    c->mhz = bw && atoi(bw) > 0 ? atoi(bw) : 0;
    c->first = first;
    c->standby = standby;
    c->hsr = hsr;
    c->metric = metric;
}

/* 3 good, 2 fair, 1 poor, 0 not known: the worse of RSRP and SINR (carriers.js grade) */
static int car_grade(const struct carrier *c)
{
    int a = 0, b = 0;
    if (c->standby) return 0;
    if (c->rsrp[0]) { double v = atof(c->rsrp); a = v >= -85 ? 3 : v >= -105 ? 2 : 1; }
    if (c->sinr[0]) { double v = atof(c->sinr); b = v >= 13 ? 3 : v >= 0 ? 2 : 1; }
    return !a ? b : !b ? a : a < b ? a : b;
}

/* how many of the four bars, from RSRP (carriers.js bars) */
static int car_bars(const struct carrier *c)
{
    double v = atof(c->rsrp);
    return c->standby || !c->rsrp[0] ? 0 : v >= -80 ? 4 : v >= -95 ? 3 : v >= -110 ? 2 : 1;
}

/* the bars, at the right end of each line of the page just drawn: a part of the page, kept with it */
static void draw_carriers(void)
{
    int x, y, w, h;
    for (int i = 0; i < g_cars_n && html_view_rect_nth(".car", i, &x, &y, &w, &h); i++) {
        int grade = car_grade(&g_cars[i]), n = car_bars(&g_cars[i]);
        unsigned col = grade == 3 ? C_OK : grade == 2 ? C_WARN : C_BAD;
        for (int k = 0; k < 4; k++)
            html_view_fill_round_rect(x + w - 22 + k * 6, y + 39 - (6 + k * 4), 4, 6 + k * 4, 1,
                                      RGB3(k < n ? col : C_TXT), k < n ? 255 : g_cars[i].standby ? 26 : 44);
    }
}

static int car_row(char *buf, size_t cap, const struct carrier *c, int both)
{
    int nr = c->band[0] == 'n', n;
    char sub[120], fig[120], extra[700];

    n = snprintf(sub, sizeof sub, "%s%s", !both ? "" : nr ? "5G " : "4G ", c->first ? "主载波" : "辅载波");
    if (c->mhz) n += snprintf(sub + n, sizeof sub - (size_t)n, " · %d MHz", c->mhz);
    if (c->hsr) snprintf(sub + n, sizeof sub - (size_t)n, both ? " · 高铁" : " · 高铁专网");   /* (short beside the network) */
    if (c->standby)      snprintf(fig, sizeof fig, "<div class='car-n one'>待命</div>");
    else if (!c->rsrp[0] && !c->sinr[0]) snprintf(fig, sizeof fig, "<div class='car-n one'>—</div>");
    else if (!c->sinr[0]) snprintf(fig, sizeof fig, "<div class='car-n one'>%s dBm</div>", c->rsrp);
    else snprintf(fig, sizeof fig, "<div class='car-n'>%s%s<div class='car-s'>SINR %s</div></div>",
                  c->rsrp[0] ? c->rsrp : "—", c->rsrp[0] ? " dBm" : "", c->sinr);
    carrier_metric_html(extra, sizeof extra, c->metric, nr);
    n = snprintf(buf, cap, "<div class='car%s'>%s<div class='car-b'>%s</div><div class='car-s'>%s</div>%s</div>",
                 c->standby ? " idle" : "", fig, c->band, sub, extra);
    if (n < 0 || (size_t)n >= cap) { buf[0] = 0; return 0; }   /* a whole line or none */
    return n;
}

static void carriers_html(char *buf, size_t cap)
{
    int nr = 0, lte = 0, sum = 0;
    size_t o;

    for (int i = 0; i < g_cars_n; i++) {
        if (g_cars[i].band[0] == 'n') nr = 1; else lte = 1;
        if (!g_cars[i].standby) sum += g_cars[i].mhz;
    }
    o = (size_t)snprintf(buf, cap, "<div class='car-top'>载波");
    if (!g_cars_n) o += (size_t)snprintf(buf + o, cap - o, "<span>无载波</span>");
    else if (sum)  o += (size_t)snprintf(buf + o, cap - o, "<span>正在使用 <b>%d MHz</b></span>", sum);
    o += (size_t)snprintf(buf + o, cap - o, "</div>");
    for (int i = 0; i < g_cars_n; i++) o += (size_t)car_row(buf + o, cap - o, &g_cars[i], nr && lte);
}

static int carrier_is_inactive(const char *rsrp)
{
    return atof((rsrp && rsrp[0]) ? rsrp : "") <= -140.0;
}

/* Split a CA group "f0,f1,..." into fields[] (returns count). */
static int ca_split(char *g, char **f, int maxf)
{
    int n = 0; char *save;
    for (char *tk = strtok_r(g, ",", &save); tk && n < maxf; tk = strtok_r(NULL, ",", &save)) f[n++] = tk;
    return n;
}

static int ca_groups(char *s, char **g, int maxg)
{
    int n = 0; char *save;
    for (char *tk = strtok_r(s, ";", &save); tk && n < maxg; tk = strtok_r(NULL, ";", &save)) g[n++] = tk;
    return n;
}

/* LTE SCC signal is sometimes exposed separately from legacy 5-field lteca.
 * We accept both full 11-field groups and shorter signal-only groups by
 * locating the first "RSRP-like" value (typically <= -40 dBm), then taking
 * SINR from two fields later when present. */
static int ca_sig_pick(char *g, const char **rsrp, const char **sinr)
{
    char *f[16];
    int nf = ca_split(g, f, 16), rp = -1;
    *rsrp = *sinr = NULL;
    for (int i = 0; i < nf; i++) {
        if (atof(f[i]) <= -40.0) { rp = i; break; }
    }
    if (rp < 0) return 0;
    *rsrp = f[rp];
    if (rp + 2 < nf)      *sinr = f[rp + 2];
    else if (rp + 1 < nf) *sinr = f[rp + 1];
    return 1;
}

/* how many of the four bars, on the home page and in the status bar (the signal page's lines: car_bars, the same steps) */
static int signal_level(int rsrp)
{
    int lvl;
    if      (rsrp == 0)    lvl = 0;   /* unknown / no signal */
    else if (rsrp >= -80)  lvl = 4;
    else if (rsrp >= -95)  lvl = 3;
    else if (rsrp >= -110) lvl = 2;
    else                   lvl = 1;
    return lvl;
}

/* ---- rolling history for the charts page (sampled once per second) ---- */
#define HIST 48
static int    h_n;
static int    h_cpu[HIST], h_mem[HIST], h_ct[HIST], h_bt[HIST], h_pwr[HIST];
static long   h_rx[HIST], h_tx[HIST];
static time_t h_last;

/* charge (charger input) or discharge (battery) power, in milliwatts. */
/* Battery power in milliwatts (use battery_voltage * |battery_current|). */
static int power_mw(const devui_data_t *d)
{
    double w = (d->bat_uv / 1e6) * (labs(d->bat_ua) / 1e6);
    return (int)(w * 1000);
}

static void hist_push(const devui_data_t *d)
{
    if (h_n < HIST) h_n++;
    else {
        memmove(h_cpu, h_cpu + 1, (HIST - 1) * sizeof h_cpu[0]);
        memmove(h_mem, h_mem + 1, (HIST - 1) * sizeof h_mem[0]);
        memmove(h_ct,  h_ct + 1,  (HIST - 1) * sizeof h_ct[0]);
        memmove(h_bt,  h_bt + 1,  (HIST - 1) * sizeof h_bt[0]);
        memmove(h_pwr, h_pwr + 1, (HIST - 1) * sizeof h_pwr[0]);
        memmove(h_rx,  h_rx + 1,  (HIST - 1) * sizeof h_rx[0]);
        memmove(h_tx,  h_tx + 1,  (HIST - 1) * sizeof h_tx[0]);
    }
    int i = h_n - 1;
    h_cpu[i] = d->cpu_usage < 0 ? 0 : (int)d->cpu_usage;
    h_mem[i] = d->mem_used_pct < 0 ? 0 : (int)d->mem_used_pct;
    h_ct[i]  = (int)d->cpu_temp;
    h_bt[i]  = d->bat_temp;
    h_pwr[i] = power_mw(d);
    h_rx[i]  = d->rx_speed;
    h_tx[i]  = d->tx_speed;
}

/* Draw the chart placeholders (#chart-cpu/#chart-mem/#chart-net) natively as
 * Bresenham polylines over the history. Called after the page is rendered; a
 * no-op on pages without those elements. */
static void draw_charts(void)
{
    int x, y, w, h;
    if (html_view_rect("#chart-cpu", &x, &y, &w, &h)) {
        html_view_polyline(x, y, w, h, h_cpu, h_n, 0, 100, RGB3(theme_a()), 2, 26); /* CPU usage */
        html_view_polyline(x, y, w, h, h_ct,  h_n, 20, 70, RGB3(theme_b()), 2, 0);  /* temperature */
    }
    if (html_view_rect("#chart-mem", &x, &y, &w, &h))
        html_view_polyline(x, y, w, h, h_mem, h_n, 0, 100, RGB3(C_OK), 2, 34); /* memory */
    if (html_view_rect("#chart-net", &x, &y, &w, &h)) {
        static int rxi[HIST], txi[HIST];
        long mx = 1;
        for (int i = 0; i < h_n; i++) { if (h_rx[i] > mx) mx = h_rx[i]; if (h_tx[i] > mx) mx = h_tx[i]; }
        for (int i = 0; i < h_n; i++) { rxi[i] = (int)h_rx[i]; txi[i] = (int)h_tx[i]; }
        html_view_polyline(x, y, w, h, rxi, h_n, 0, (int)mx, RGB3(theme_a()), 2, 22); /* downlink */
        html_view_polyline(x, y, w, h, txi, h_n, 0, (int)mx, RGB3(theme_b()), 2, 0);  /* uplink */
    }
    if (html_view_rect("#chart-batt", &x, &y, &w, &h)) {
        static int tn[HIST], pn[HIST];
        int mx = 1;
        for (int i = 0; i < h_n; i++) if (h_pwr[i] > mx) mx = h_pwr[i];
        for (int i = 0; i < h_n; i++) { tn[i] = (h_bt[i] - 20) * 2; pn[i] = (int)((long)h_pwr[i] * 100 / mx); }
        html_view_polyline(x, y, w, h, pn, h_n, 0, 100, RGB3(theme_a()), 2, 22); /* power */
        html_view_polyline(x, y, w, h, tn, h_n, 0, 100, RGB3(theme_b()), 2, 0);  /* temperature */
    }
}

/* Locked preview badge at the bottom: a pill with a padlock and the hint;
 * while the finger holds, the pill fills with the accent. */
static void draw_lock_icon(void)
{
    const int w = 132, h = 32, x = (320 - w) / 2, y = 440;
    const char *hint = lock_enabled() ? "滑动输入密码" : "长按解锁";
    const float cx = (float)x + 24.f, cy = (float)y + h / 2.f + 1.f;
    int tw = html_view_text_width_px(hint, 14);

    html_view_glass_rect(x, y, w, h, h / 2);
    unsigned fg = html_view_glass_ink(C_TXT);   /* light glass: dark glyph */
    if (g_lock_hold > 0)
        html_view_fill_round_rect(x, y, w * g_lock_hold / 100 < h ? h : w * g_lock_hold / 100, h, h / 2,
                                  RGB3(theme_a()), 200);
    /* padlock: shackle arc over a rounded body */
    html_view_arc(cx, cy - 3.f, 4.5f, 2.f, -90.f, 90.f, RGB3(fg), 255);
    html_view_line(cx - 4.5f, cy - 3.f, cx - 4.5f, cy, 2.f, RGB3(fg), 255);
    html_view_line(cx + 4.5f, cy - 3.f, cx + 4.5f, cy, 2.f, RGB3(fg), 255);
    html_view_fill_round_rect((int)cx - 7, (int)cy, 14, 10, 2, RGB3(fg), 255);
    html_view_draw_text_px((int)cx + 14 + (w - 38 - tw) / 2, y + 7, hint, 14, 0, RGB3(fg), 255);
}

/* SMS detail dialog + status-bar envelope state. */
static long g_sms_open = -1;   /* opened SMS message id for detail dialog (-1 = none) */
static int  g_sms_unread_now;  /* unread SMS present -> draw the status-bar envelope */
static char g_sms_num[40], g_sms_date[16], g_sms_text[DEVUI_SMS_TEXT_MAX];   /* opened message */
static int  g_sms_scroll, g_sms_scroll_max;
static int  g_sms_view_x, g_sms_view_y, g_sms_view_w, g_sms_view_h;

#ifdef DEVUI_PLAIN_OPENWRT
/* plain OpenWrt: deleting a message (asked twice in its dialog) and messages just deleted, kept off the list
 * until the modem service has caught up */
static long     g_sms_del_armed = -1;
static uint32_t g_sms_del_until;
static long     g_sms_gone[4];
static uint32_t g_sms_gone_until[4];
static long     g_sms_read[8];
static uint32_t g_sms_read_until[8];
static void sms_mark_local_read(long id, uint32_t now)
{
    for (int i = 0; i < 8; i++)
        if (g_sms_read[i] == id) { g_sms_read_until[i] = now + 30000; return; }
    int slot = 0;
    for (int i = 0; i < 8; i++)
        if (!g_sms_read[i] || now >= g_sms_read_until[i]) { slot = i; break; }
    g_sms_read[slot] = id;
    g_sms_read_until[slot] = now + 30000;   /* covers the mark's retries (data_ubus.c mark_read_job) */
}
static int sms_local_read(long id, uint32_t now)
{
    for (int i = 0; i < 8; i++)
        if (g_sms_read[i] == id && now < g_sms_read_until[i]) return 1;
    return 0;
}
static void sms_gone_add(long id, uint32_t now)
{
    int k = 0;
    for (int i = 1; i < 4; i++) if (g_sms_gone_until[i] < g_sms_gone_until[k]) k = i;
    g_sms_gone[k] = id;
    g_sms_gone_until[k] = now + 30000;
}
static int sms_gone(long id, uint32_t now)
{
    for (int i = 0; i < 4; i++) if (g_sms_gone[i] == id && now < g_sms_gone_until[i]) return 1;
    return 0;
}
/* writing a message (smsnew.html): the number and the text, which field the keyboard writes to (0 the number,
 * 1 the text) and its layer (0 small letters, 1 capitals, 2 digits and signs); sending until an answer */
static char     g_cmp_num[24], g_cmp_text[320];
static int      g_cmp_field, g_cmp_layer;
static uint32_t g_cmp_sending_until;
/* Wi-Fi settings editor (wifiedit.html): SSID, password, encryption, active field (0 SSID, 1 password),
 * keyboard layer (0 lower, 1 upper, 2 digits/symbols), and save-in-flight guard */
static char     g_wf_ssid[64], g_wf_key[68], g_wf_enc[16] = "sae";   /* encryption "": one this page does not know */
static char     g_wf_key0[68], g_wf_enc0[16];      /* the password and the encryption as loaded */
static int      g_wf_field, g_wf_layer;
static int      g_wf_show;            /* the password in clear (off each time the page opens) */
static uint32_t g_wf_peek_until;      /* the character just typed stays readable until then */
static uint32_t g_wf_saving_until;
/* the encryption of the service: one of the five, "sae" where it says nothing (its own default), "" for one not known here */
static const char *wifi_enc_norm(const char *e)
{
    static const char *const known[] = { "none", "psk2", "sae-mixed", "sae", "owe" };
    if (!e || !e[0]) return "sae";
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) if (!strcmp(e, known[i])) return known[i];
    return "";
}
/* what the screen sets: never OWE, which only the web page turns on (an older service does not know it) */
static int wifi_enc_settable(const char *e)
{
    return !strcmp(e, "none") || !strcmp(e, "psk2") || !strcmp(e, "sae-mixed") || !strcmp(e, "sae");
}
static void wifi_err_zh(char *dst, size_t cap, const char *err, const char *fallback)
{
    if (err && err[0]) {
        if (strcasestr(err, "MLO") && strcasestr(err, "locked")) { snprintf(dst, cap, "MLO 开启时仅支持 WPA3"); return; }
        if (strcasestr(err, "MLO")) { snprintf(dst, cap, "请先设置 8 位以上密码"); return; }
        if (strcasestr(err, "6 GHz") && strcasestr(err, "region")) { snprintf(dst, cap, "当前地区不支持 6 GHz"); return; }
        if (strcasestr(err, "6 GHz")) { snprintf(dst, cap, "6 GHz 需要设置密码"); return; }
        if (strcasestr(err, "8 to 63") || strcasestr(err, "at least 8")) { snprintf(dst, cap, "密码需 8-63 位字符"); return; }
        if (strcasestr(err, "too long") && strcasestr(err, "name")) { snprintf(dst, cap, "名称不能超过 32 字节"); return; }
        if (strcasestr(err, "too long")) { snprintf(dst, cap, "密码需 8-63 位字符"); return; }
    }
    snprintf(dst, cap, "%s", fallback);
}
static void wifi_gen_pass(char *dst, size_t cap)
{
    static const char cs[] = "23456789abcdefghjkmnpqrstuvwxyzABCDEFGHJKMNPQRSTUVWXYZ";
    unsigned char rnd[8];
    size_t n = 0;
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) { n = fread(rnd, 1, sizeof rnd, f); fclose(f); }
    uint32_t seed = millis() ^ (uint32_t)time(NULL) ^ 0x9e3779b9u;
    for (size_t i = n; i < sizeof rnd; i++) { seed = seed * 1664525u + 1013904223u; rnd[i] = (unsigned char)(seed >> 24); }
    size_t out_n = cap > 9 ? 8 : (cap ? cap - 1 : 0);
    for (size_t i = 0; i < out_n; i++) dst[i] = cs[rnd[i] % (sizeof cs - 1)];
    if (cap) dst[out_n] = 0;
}
static void wifi_edit_load(const devui_data_t *d, const char *enc_override, int field)
{
    snprintf(g_wf_ssid, sizeof g_wf_ssid, "%s", d && d->wifi_ssid[0] ? d->wifi_ssid : "");
    snprintf(g_wf_key, sizeof g_wf_key, "%s", d && d->wifi_key[0] ? d->wifi_key : "");
    snprintf(g_wf_key0, sizeof g_wf_key0, "%s", g_wf_key);
    snprintf(g_wf_enc0, sizeof g_wf_enc0, "%s", wifi_enc_norm(d ? d->wifi_enc : ""));
    snprintf(g_wf_enc, sizeof g_wf_enc, "%s", enc_override ? enc_override : g_wf_enc0);
    g_wf_field = field;
    g_wf_layer = 0;
    g_wf_saving_until = 0;
    g_wf_show = 0;
    g_wf_peek_until = 0;
}
/* The password as the edit page shows it: in clear, or stars with the character just typed. */
static void wf_key_shown(char *dst, size_t cap, uint32_t now)
{
    size_t n;
    snprintf(dst, cap, "%s", g_wf_key);
    n = strlen(dst);
    if (g_wf_show) return;
    for (size_t i = 0; i < n; i++)
        if (i + 1 < n || !g_wf_peek_until || (int32_t)(now - g_wf_peek_until) >= 0) dst[i] = '*';
}
/* the SIM page (simpin.html): the digits typed, the PUK kept while the new PIN is typed (stage 1), the SIM
 * state they belong to, and a check under way */
static char     g_sim_entry[12], g_sim_puk[12], g_sim_seen[12];
static int      g_sim_stage;
static uint32_t g_sim_busy_until;
static int      g_sim_dual, g_sim_slot, g_simslot_pending;
static uint32_t g_simslot_until;
/* TOPFLOW's MU5252 page: a card switch is asked twice (the first tap arms it for 4 s: no switch by a stray or a double
 * tap), then held as pending - the line's control greyed - until the device says the switch runs and then that it is
 * over (or 15 s pass without it saying so).  Lines: 0 the built-in 5G (SIM slots 1 / 2), 1 module V3E1 (4G2),
 * 2 module V3E2 (4G1) (cards 0 the tray's SIM / 1 the built-in card).  cur / dis as the page last showed them. */
static char     g_tfcard_arm[8];
static uint32_t g_tfcard_arm_until;
static int      g_tfcard_pend[3] = { -1, -1, -1 }, g_tfcard_cur[3] = { -1, -1, -1 }, g_tfcard_dis[3] = { 1, 1, 1 };
static uint32_t g_tfcard_pend_at[3];
static char     g_tfmode_arm[8];
static uint32_t g_tfmode_arm_until;
static int      g_tfmode_pend[3] = { -1, -1, -1 }, g_tfmode_cur[3] = { -1, -1, -1 }, g_tfmode_dis[3] = { 1, 1, 1 };
static uint32_t g_tfmode_pend_at[3];
static void sim_entry_clear(void)
{
    memset(g_sim_entry, 0, sizeof g_sim_entry);
    memset(g_sim_puk, 0, sizeof g_sim_puk);
    g_sim_stage = 0;
}
/* The keyboard under a text field, for messages and the Wi-Fi name and password: small letters, capitals, digits with the
 * usual signs, the rest of ASCII.  `act` names the action its keys send (kb / wfkb), `go` the key at the lower right (ask:
 * it waits for its second tap). */
enum { KBD_LOWER, KBD_UPPER, KBD_SYM, KBD_SYM2, KBD_LAYERS };
static const char *const k_kbd_rows[KBD_LAYERS][3] = {
    { "qwertyuiop", "asdfghjkl", "zxcvbnm" }, { "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM" },
    { "1234567890", "-/:;()@&\"'", "?!#%*_" }, { "[]{}<>^~`|", "+=\\$", "" } };
static void html_esc(char *dst, size_t cap, const char *src);
static int kbd_html(char *buf, size_t cap, const char *act, int layer, const char *go, const char *golab, int ask)
{
    int o = 0;
#define KB(cls, k, lab) (o += snprintf(buf + o, cap - o, "<a href='act:%s:%s' class='kk%s'>%s</a>", act, k, cls, lab))
#define KBR() (o += snprintf(buf + o, cap - o, "<div class='kbr'>"))
#define KBE() (o += snprintf(buf + o, cap - o, "</div>"))
    if (layer < 0 || layer >= KBD_LAYERS) layer = 0;
    for (int r = 0; r < 3; r++) {
        KBR();
        if (r == 2) {
            if (layer < KBD_SYM) KB(layer == KBD_UPPER ? " kw on" : " kw", "shift", "⇧");
            else KB(" kw", layer == KBD_SYM ? "sym2" : "sym", layer == KBD_SYM ? "#+=" : "123");
        }
        for (const char *p = k_kbd_rows[layer][r]; *p; p++) {
            char a[8], lab[12];
            snprintf(a, sizeof a, "x%02x", (unsigned char)*p);
            html_esc(lab, sizeof lab, (char[]){ *p, 0 });
            KB("", a, lab);
        }
        if (r == 2) KB(" kw", "del", "删");
        KBE();
    }
    KBR();
    KB(" kw", layer >= KBD_SYM ? "abc" : "sym", layer >= KBD_SYM ? "abc" : "123");
    KB("", "x2c", ",");
    KB(" ksp", "x20", "空格");
    KB("", "x2e", ".");
    KB(ask ? " kgo ask" : " kgo", go, golab);
    KBE();
#undef KB
#undef KBR
#undef KBE
    return o;
}
/* The keys that change the keyboard; 1 when k was one. */
static int kbd_layer_key(const char *k, int *layer)
{
    if (!strcmp(k, "shift")) *layer = *layer == KBD_UPPER ? KBD_LOWER : KBD_UPPER;
    else if (!strcmp(k, "sym")) *layer = KBD_SYM;
    else if (!strcmp(k, "sym2")) *layer = KBD_SYM2;
    else if (!strcmp(k, "abc")) *layer = KBD_LOWER;
    else return 0;
    return 1;
}
/* The character of key "xHH", 0 for none.  Keys tapped in a burst are looked up on the keyboard that was on screen: a letter
 * takes the case that holds by now (shift, or the capital before it, may not be drawn yet). */
static int kbd_char(const char *k, int layer)
{
    int c;
    if (k[0] != 'x' || !isxdigit((unsigned char)k[1]) || !isxdigit((unsigned char)k[2])) return 0;
    c = (int)strtol(k + 1, NULL, 16);
    if (c < 0x20 || c >= 0x7f) return 0;
    if (isalpha(c)) c = layer == KBD_UPPER ? toupper(c) : tolower(c);
    return c;
}
/* a JSON string body (no quotes) */
static void json_body(char *dst, size_t cap, const char *src)
{
    size_t o = 0;
    for (; *src && o + 7 < cap; src++) {
        unsigned char c = (unsigned char)*src;
        if (c == '"' || c == '\\') { dst[o++] = '\\'; dst[o++] = (char)c; }
        else if (c == '\n') { dst[o++] = '\\'; dst[o++] = 'n'; }
        else if (c < 0x20) o += (size_t)snprintf(dst + o, cap - o, "\\u%04x", c);
        else dst[o++] = (char)c;
    }
    dst[o] = 0;
}
#endif

/* Closing an SMS removes its overlay before the next input pass.  Discard every
 * latched gesture, rather than one queue entry, so an older release cannot be
 * replayed against the SMS card exposed underneath. */
static void sms_close(touch_input_t *touch, int *need_render)
{
    g_sms_open = -1;
    g_sms_scroll = g_sms_scroll_max = 0;
    touch_input_clear_taps(touch);
    *need_render = 1;
}

#define SBAR_TIME_X 10
static unsigned g_sbar_fg = C_TXT;   /* status-bar glyph colour, set with its background */

/* Draw a small envelope in the fixed status bar, just right of the clock, when
 * there are unread messages: a single-colour line drawing in the clock's
 * colour, centred on the bar like the digits. The font has no envelope glyph. */
static void draw_sms_icon(void)
{
    if (!g_sms_unread_now) return;
    const float ew = 16.f, eh = 12.f, th = 1.5f, ey = 13.f - eh / 2.f;
    float ex = (float)(SBAR_TIME_X + html_view_text_width_px(g_stat_time, 16) + 7);
    html_view_round_rect_aa(ex, ey, ew, eh, 2.f, th, RGB3(g_sbar_fg), 255);
    /* flap: from just inside the top corners down to the middle */
    float fy = ey + th * .5f + .5f, my = ey + eh * .55f;
    html_view_line(ex + 2.f, fy, ex + ew / 2.f, my, th, RGB3(g_sbar_fg), 255);
    html_view_line(ex + ew - 2.f, fy, ex + ew / 2.f, my, th, RGB3(g_sbar_fg), 255);
}

/* ---- band lock (锁频): comma-list band sets ---- */
/* Status bar text vertically centered on the bar by its digits. */
static int sbar_text_y(int size)
{
    int x0, y0, x1, y1;
    html_view_text_bounds_px("0", size, &x0, &y0, &x1, &y1);
    return 13 - (y0 + y1) / 2;
}

/* The colour a battery level asks for off the charger: 0 none, 1 yellow (30 % and less), 2 red (15 % and less) */
static int bat_tone(int pct) { return pct <= 15 ? 2 : pct <= 30 ? 1 : 0; }

/* Right to left: battery, its percentage, the signal bars and the network
 * generation. Time (and the SMS envelope) on the left. The battery is an outline with a fill in the state color and the
 * percentage stays outside it, so it reads on any charge level. */
static void draw_native_statusbar(void)
{
    const unsigned low = g_stat_lowbat == 2 ? C_BAD : C_WARN, ok = C_OK;

    if (html_view_wallpaper_rect(0, 0, 320, 26)) {                     /* over the wallpaper a glass capsule, or */
        html_view_glass_rect(2, 2, 316, 22, 11);
        g_sbar_fg = html_view_glass_ink(C_TXT);                         /* dark on a light pane */
    } else {
        html_view_fill_rect(0, 0, 320, 26, RGB3(C_BAR), 255);
        html_view_fill_rect(0, 25, 320, 1, RGB3(C_TXT), 14);          /* bar + hairline */
        g_sbar_fg = html_view_adapt_color(0, 0, 320, 26, C_TXT);
    }
    html_view_draw_text_px(SBAR_TIME_X, sbar_text_y(16), g_stat_time, 16, 0, RGB3(g_sbar_fg), 255);

    /* battery: 23x12 outline + tip */
    const float bw = 23.f, bh = 12.f, bx = 320.f - 9.f - bw, by = 7.f;
    int pct = clampi(g_stat_bat, 0, 100);
    unsigned fill = g_charging ? ok : g_stat_lowbat ? low : g_sbar_fg;
    html_view_round_rect_aa(bx, by, bw, bh, 3.5f, 1.4f, RGB3(g_sbar_fg), 170);
    html_view_round_rect_aa(bx + bw + 1.f, by + 3.5f, 2.f, 5.f, 1.f, 0.f, RGB3(g_sbar_fg), 170);
    if (pct > 0)
        html_view_round_rect_aa(bx + 2.5f, by + 2.5f, (bw - 5.f) * (float)pct / 100.f, bh - 5.f, 1.5f, 0.f,
                                RGB3(fill), 255);
    int right = (int)bx - 5;

    if (g_show_batpct) {
        char bp[8];
        snprintf(bp, sizeof bp, "%d%%", pct);
        int w = html_view_text_width_px(bp, 15);
        html_view_draw_text_px(right - w, sbar_text_y(15), bp, 15, 0,
                               RGB3(g_stat_lowbat && !g_charging ? low : g_sbar_fg), 255);
        right -= w + 3;
    }
    if (g_charging) {                                                   /* bolt */
        int x = right - 7, y = 7;
        int xs[6] = { x + 5, x, x + 3, x + 2, x + 7, x + 4 };
        int ys[6] = { y, y + 7, y + 7, y + 12, y + 5, y + 5 };
        html_view_fill_poly(xs, ys, 6, RGB3(ok), 255);
        right -= 10;
    }

    /* signal: four bars, lit up to the level (signal_level) */
    right -= 8;
    int lit = g_stat_sig;
    for (int i = 0; i < 4; i++) {
        float h = 4.f + 2.7f * (float)i, x = (float)right - 18.f + 5.f * (float)i;
        html_view_round_rect_aa(x, 19.f - h, 3.f, h, 1.f, 0.f, RGB3(g_sbar_fg), i < lit ? 255 : 55);
    }
    right -= 18 + 4;
    int gw = html_view_text_width_px(g_stat_gen, 14);
    html_view_draw_text_px(right - gw, sbar_text_y(14), g_stat_gen, 14, 0, RGB3(g_sbar_fg), 255);

    if (g_show_sbspeed) {   /* down and up on one line, between the clock (and envelope) and the network */
        static const int sizes[] = { 13, 12, 11 };
        char dn[24], up[24], t[56];
        int x = SBAR_TIME_X + html_view_text_width_px(g_stat_time, 16) + 9 + (g_sms_unread_now ? 23 : 0);
        int room = right - gw - 8 - x, size = 0;
        fmt_speed_u(dn, sizeof dn, g_stat_rx, g_speed_bits);
        fmt_speed_u(up, sizeof up, g_stat_tx, g_speed_bits);
        /* the largest size that fits: with units, else units cut to the prefix
         * ("28 Mbps" -> "28M", "3.5 MB/s" -> "3.5MB") */
        for (int compact = 0; compact < 2 && !size; compact++) {
            if (compact) {
                char *u;
                for (char *v = dn; v; v = v == dn ? up : NULL)
                    if ((u = strchr(v, ' '))) {
                        if (strchr(u, '/')) { memmove(u, u + 1, strlen(u)); *strchr(u, '/') = 0; }
                        else { u[0] = (u[1] == 'G' || u[1] == 'M' || u[1] == 'K' || u[1] == 'b') ? u[1] : 0; u[1] = 0; }
                    }
            }
            snprintf(t, sizeof t, "↓ %s  ↑ %s", dn, up);
            for (int k = 0; k < (int)(sizeof sizes / sizeof sizes[0]) && !size; k++)
                if (html_view_text_width_px(t, sizes[k]) <= room) size = sizes[k];
        }
        if (!size) size = 11;
        html_view_draw_text_px(x, sbar_text_y(size), t, size, 0, RGB3(g_sbar_fg), 220);
    }
}

static void draw_center_text_px(int cx, int y, const char *text, int size, int bold,
                                int r, int g, int b, int a)
{
    int x0, y0, x1, y1;
    html_view_text_bounds_px(text, size, &x0, &y0, &x1, &y1);
    html_view_draw_text_px(cx - (x1 - x0) / 2 - x0, y - y0, text, size, bold, r, g, b, a);
}

/* ---- U30-style dials, drawn into placeholder boxes after the page renders ----
 * #gauge-{lte,nr}-{rsrp,sinr}: a 270 degree arc open at the bottom, the value
 * in the middle and its name in the opening (#gauge-rsrp / #gauge-sinr: the
 * serving cell, for custom templates); #home-ring: battery ring around the home
 * clock; #home-bars / #home-wifi / #home-bolt: small home-page icons.
 * build_kv() fills g_dial from the snapshot it renders. */
typedef struct { int rsrp_ok, sinr_ok; float rsrp, sinr; } dial_cell_t;
static struct {
    dial_cell_t lte, nr;       /* a leg that is not up has no readings: "--" */
    int nr_serving;            /* the NR leg is up: it is the serving cell */
    int bat, charging, sig, wifi_on, nfc_on, dps_on, pb_on, pb_dis;
    int agg_on, fan_on, liq_on;  /* TopFlow control-center toggles */
} g_dial;

static float dial_clamp(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }

static void dial_gauge(const char *sel, int ok, float lv, unsigned col, const char *val, const char *name)
{
    int x, y, w, h, x0, y0, x1, y1;
    float cx, cy, rad;

    if (!html_view_rect(sel, &x, &y, &w, &h)) return;
    rad = (float)(w < h ? w : h) / 2.f - 7.f;
    cx = (float)x + (float)w / 2.f;
    cy = (float)y + (float)h / 2.f + 4.f;
    {
        int big = rad >= 50.f, vs = big ? 30 : 24;
        float th = big ? 8.f : 7.f;
        html_view_arc(cx, cy, rad, th, -135.f, 135.f, RGB3(C_TXT), 26);
        if (ok && lv > .01f)
            html_view_arc(cx, cy, rad, th, -135.f, -135.f + 270.f * lv, RGB3(col), 255);
        html_view_text_bounds_px(ok ? val : "--", vs, &x0, &y0, &x1, &y1);
        draw_center_text_px((int)cx, (int)cy - (y1 - y0) / 2 - 4, ok ? val : "--", vs, 1,
                            RGB3(ok ? C_TXT : C_FAINT), 255);
        draw_center_text_px((int)cx, (int)(cy + rad * .62f), name, big ? 13 : 12, 0, RGB3(C_DIM), 255);
    }
}

/* RSRP and SINR gauges of one cell; coloured by the steps of car_grade */
static void dial_cell(const char *rsrp_sel, const char *sinr_sel, const dial_cell_t *c, const char *rat)
{
    char v[16], name[16];
    float lv = dial_clamp((c->rsrp + 125.f) / 55.f);

    snprintf(v, sizeof v, "%.0f", c->rsrp);
    snprintf(name, sizeof name, "%s RSRP", rat);
    dial_gauge(rsrp_sel, c->rsrp_ok, lv, c->rsrp >= -85.f ? C_OK : c->rsrp >= -105.f ? C_WARN : C_BAD, v, name);
    snprintf(v, sizeof v, "%.1f", c->sinr);
    snprintf(name, sizeof name, "%s SINR", rat);
    dial_gauge(sinr_sel, c->sinr_ok, dial_clamp((c->sinr + 5.f) / 30.f),
               c->sinr >= 13.f ? C_OK : c->sinr >= 0.f ? C_WARN : C_BAD, v, name);
}

static void draw_dials(void)
{
    int x, y, w, h;

    dial_cell("#gauge-nr-rsrp", "#gauge-nr-sinr", &g_dial.nr, "NR");
    dial_cell("#gauge-lte-rsrp", "#gauge-lte-sinr", &g_dial.lte, "LTE");
    dial_cell("#gauge-rsrp", "#gauge-sinr", g_dial.nr_serving ? &g_dial.nr : &g_dial.lte,
              g_dial.nr_serving ? "NR" : "LTE");

    if (html_view_rect("#home-ring", &x, &y, &w, &h)) {
        float cx = (float)x + (float)w / 2.f, cy = (float)y + (float)h / 2.f;
        float rad = (float)(w < h ? w : h) / 2.f - 4.f;
        int tone = g_dial.charging ? 0 : bat_tone(g_dial.bat);
        unsigned col = tone == 2 ? C_BAD : tone ? C_WARN : C_OK;
        html_view_arc(cx, cy, rad, 6.f, 0.f, 360.f, RGB3(C_TXT), 20);
        if (g_dial.bat > 0)
            html_view_arc(cx, cy, rad, 6.f, 0.f, 360.f * (float)g_dial.bat / 100.f, RGB3(col), 255);
        season_ring((int)cx, (int)cy);      /* holiday decoration, if it is on */
    }
    if (html_view_rect("#home-bars", &x, &y, &w, &h)) {
        for (int i = 0; i < 4; i++) {
            int bh = 5 + i * 4, bx = x + i * 5;
            unsigned c = i < g_dial.sig ? theme_a() : C_FAINT;
            html_view_fill_round_rect(bx, y + h - bh, 3, bh, 1, RGB3(c), 255);
        }
    }
    if (html_view_rect("#home-wifi", &x, &y, &w, &h)) {
        /* off: faint, or over a wallpaper the ink of its glass pill, as its text */
        unsigned c = g_dial.wifi_on ? theme_a() : html_view_wallpaper_on() ? html_view_glass_ink(C_DIM) : C_FAINT;
        float cx = (float)x + (float)w / 2.f, cy = (float)y + (float)h - 2.f;
        html_view_fill_circle(cx, cy, 1.8f, RGB3(c), 255);
        html_view_arc(cx, cy, 5.5f, 2.f, -45.f, 45.f, RGB3(c), 255);
        html_view_arc(cx, cy, 10.f, 2.f, -45.f, 45.f, RGB3(c), 255);
    }
    if (g_dial.charging && html_view_rect("#home-bolt", &x, &y, &w, &h)) {
        int xs[6] = { x + w * 6 / 10, x + w / 6, x + w / 2, x + w * 4 / 10, x + w * 5 / 6, x + w / 2 };
        int ys[6] = { y, y + h * 6 / 10, y + h * 6 / 10, y + h, y + h * 4 / 10, y + h * 4 / 10 };
        html_view_fill_poly(xs, ys, 6, RGB3(C_OK), 255);
    }
}

/* Function-list icons, drawn in the primary accent into the empty .func-ic
 * circles: #fic-wifi, #fic-sms, #fic-cell, #fic-lock, #fic-tf, #fic-speed and a generic
 * app grid for each #fic-custom-N. */
/* a QR code over the box: black on white whatever the theme, whole pixels, a quiet zone of four modules at least */
static void draw_qr(const char *sel, const char *text)
{
    static qr_t q;
    static char of[700];
    int x, y, w, h;
    if (!html_view_rect(sel, &x, &y, &w, &h)) return;
    if (strcmp(of, text)) { qr_encode(&q, text); snprintf(of, sizeof of, "%s", text); }
    html_view_fill_rect(x, y, w, h, 255, 255, 255, 255);
    if (q.size) {
        int px = (w < h ? w : h) / (q.size + 8), x0 = x + (w - q.size * px) / 2, y0 = y + (h - q.size * px) / 2;
        for (int r = 0; r < q.size; r++)
            for (int k = 0, e; k < q.size; k = e + 1) {
                for (e = k; e < q.size && q.m[r][e]; e++) { }
                if (e > k) html_view_fill_rect(x0 + k * px, y0 + r * px, (e - k) * px, px, 0, 0, 0, 255);
            }
    }
}

static void draw_func_icons(void)
{
    unsigned c = theme_a();
    int x, y, w, h;
    float cx, cy;
    const float t = 2.2f;

#ifdef DEVUI_PLAIN_OPENWRT
    if (g_qr_text[0]) draw_qr("#wifi-qr", g_qr_text);
#endif
    draw_qr("#st-qr", "https://" SPEEDTEST_REPO);

#define FIC(sel) (html_view_rect(sel, &x, &y, &w, &h) && \
                  ((cx = (float)x + (float)w / 2.f), (cy = (float)y + (float)h / 2.f), 1))
    if (FIC("#fic-wifi")) {                     /* dot + three arcs */
        float by = cy + 7.f;
        html_view_fill_circle(cx, by, 2.f, RGB3(c), 255);
        html_view_arc(cx, by, 6.f, t, -45.f, 45.f, RGB3(c), 255);
        html_view_arc(cx, by, 11.f, t, -45.f, 45.f, RGB3(c), 255);
        html_view_arc(cx, by, 16.f, t, -45.f, 45.f, RGB3(c), 255);
    }
    if (FIC("#fic-sms")) {                      /* envelope */
        float l = cx - 10.f, r = cx + 10.f, tp = cy - 7.f, bt = cy + 7.f;
        html_view_line(l, tp, r, tp, t, RGB3(c), 255);
        html_view_line(l, bt, r, bt, t, RGB3(c), 255);
        html_view_line(l, tp, l, bt, t, RGB3(c), 255);
        html_view_line(r, tp, r, bt, t, RGB3(c), 255);
        html_view_line(l, tp, cx, cy + 1.f, t, RGB3(c), 255);
        html_view_line(r, tp, cx, cy + 1.f, t, RGB3(c), 255);
    }
    if (FIC("#fic-cell")) {                     /* antenna with radio waves */
        float ty = cy - 4.f;
        html_view_fill_circle(cx, ty, 2.4f, RGB3(c), 255);
        html_view_line(cx, ty, cx - 5.f, cy + 10.f, t, RGB3(c), 255);
        html_view_line(cx, ty, cx + 5.f, cy + 10.f, t, RGB3(c), 255);
        html_view_arc(cx, ty, 6.f, t, 50.f, 130.f, RGB3(c), 255);
        html_view_arc(cx, ty, 6.f, t, 230.f, 310.f, RGB3(c), 255);
        html_view_arc(cx, ty, 11.f, t, 50.f, 130.f, RGB3(c), 255);
        html_view_arc(cx, ty, 11.f, t, 230.f, 310.f, RGB3(c), 255);
    }
    if (FIC("#fic-lock")) {                     /* padlock, shackle top to body bottom centred */
        html_view_arc(cx, cy - 5.f, 5.5f, t, -90.f, 90.f, RGB3(c), 255);
        html_view_line(cx - 5.5f, cy - 5.f, cx - 5.5f, cy - 1.f, t, RGB3(c), 255);
        html_view_line(cx + 5.5f, cy - 5.f, cx + 5.5f, cy - 1.f, t, RGB3(c), 255);
        html_view_fill_round_rect((int)(cx - 9.f), (int)(cy - 1.f), 18, 12, 3, RGB3(c), 255);
    }
    if (FIC("#fic-tf")) {                       /* TOPFLOW's MU5252 page: a SIM card (corner cut) with its chip */
        float l = cx - 7.f, r = cx + 7.f, tp = cy - 10.f, bt = cy + 10.f;
        html_view_line(l, tp, r - 5.f, tp, t, RGB3(c), 255);
        html_view_line(r - 5.f, tp, r, tp + 5.f, t, RGB3(c), 255);
        html_view_line(r, tp + 5.f, r, bt, t, RGB3(c), 255);
        html_view_line(l, bt, r, bt, t, RGB3(c), 255);
        html_view_line(l, tp, l, bt, t, RGB3(c), 255);
        html_view_fill_round_rect((int)(cx - 4.f), (int)(cy - 1.f), 8, 7, 2, RGB3(c), 255);
    }
    if (FIC("#fic-speed")) {                    /* speedometer */
        html_view_arc(cx, cy + 3.f, 11.f, t, -120.f, 120.f, RGB3(c), 255);
        html_view_line(cx, cy + 3.f, cx + 6.f, cy - 4.f, t, RGB3(c), 255);
        html_view_fill_circle(cx, cy + 3.f, 2.4f, RGB3(c), 255);
    }
    /* control center toggles: dark glyph on the lit accent disc; off, the
     * glass disc's own ink (dark on a light pane) */
    unsigned cc_off = html_view_glass_ink(C_TXT);
    if (FIC("#cc-wifi")) {
        unsigned k = g_dial.wifi_on ? 0x0B1220u : cc_off;
        float by = cy + 9.f;                     /* outer arc top to dot bottom centred */
        html_view_fill_circle(cx, by, 2.2f, RGB3(k), 255);
        html_view_arc(cx, by, 7.f, 2.6f, -45.f, 45.f, RGB3(k), 255);
        html_view_arc(cx, by, 13.f, 2.6f, -45.f, 45.f, RGB3(k), 255);
        html_view_arc(cx, by, 19.f, 2.6f, -45.f, 45.f, RGB3(k), 255);
    }
    if (FIC("#cc-nfc")) {                        /* phone tapping waves */
        unsigned k = g_dial.nfc_on ? 0x0B1220u : cc_off;
        html_view_arc(cx - 8.f, cy, 6.f, 2.6f, 50.f, 130.f, RGB3(k), 255);
        html_view_arc(cx - 8.f, cy, 12.f, 2.6f, 50.f, 130.f, RGB3(k), 255);
        html_view_arc(cx - 8.f, cy, 18.f, 2.6f, 55.f, 125.f, RGB3(k), 255);
        html_view_fill_circle(cx - 8.f, cy, 2.2f, RGB3(k), 255);
    }
    if (FIC("#cc-pb")) {                         /* reverse charging: a battery with an arrow leaving it (faint: can't be switched on) */
        unsigned k = g_dial.pb_on ? 0x0B1220u : cc_off;
        int a = g_dial.pb_dis ? 80 : 255;
        html_view_line(cx - 14.f, cy - 7.f, cx + 2.f, cy - 7.f, 2.4f, RGB3(k), a);
        html_view_line(cx - 14.f, cy + 7.f, cx + 2.f, cy + 7.f, 2.4f, RGB3(k), a);
        html_view_line(cx - 14.f, cy - 7.f, cx - 14.f, cy + 7.f, 2.4f, RGB3(k), a);
        html_view_line(cx + 2.f, cy - 7.f, cx + 2.f, cy - 3.f, 2.4f, RGB3(k), a);
        html_view_line(cx + 2.f, cy + 3.f, cx + 2.f, cy + 7.f, 2.4f, RGB3(k), a);
        html_view_line(cx - 7.f, cy, cx + 12.f, cy, 2.6f, RGB3(k), a);
        html_view_line(cx + 7.f, cy - 5.f, cx + 13.f, cy, 2.6f, RGB3(k), a);
        html_view_line(cx + 7.f, cy + 5.f, cx + 13.f, cy, 2.6f, RGB3(k), a);
    }
    if (FIC("#cc-dps")) {                        /* lightning bolt */
        unsigned k = g_dial.dps_on ? 0x0B1220u : cc_off;
        int xs[6] = { (int)cx + 3, (int)cx - 8, (int)cx - 1, (int)cx - 4, (int)cx + 8, (int)cx + 1 };
        int ys[6] = { (int)cy - 13, (int)cy + 2, (int)cy + 2, (int)cy + 13, (int)cy - 3, (int)cy - 3 };
        html_view_fill_poly(xs, ys, 6, RGB3(k), 255);
    }
    if (FIC("#cc-agg")) {                        /* three links merging into one */
        unsigned k = g_dial.agg_on ? 0x0B1220u : cc_off;
        float lx = cx - 12.f, mx = cx + 2.f, rx = cx + 13.f;
        html_view_line(lx, cy - 9.f, mx, cy, 2.6f, RGB3(k), 255);
        html_view_line(lx, cy, mx, cy, 2.6f, RGB3(k), 255);
        html_view_line(lx, cy + 9.f, mx, cy, 2.6f, RGB3(k), 255);
        html_view_line(mx, cy, rx, cy, 3.4f, RGB3(k), 255);
        html_view_fill_circle(mx, cy, 3.2f, RGB3(k), 255);
    }
    if (FIC("#cc-fan")) {                        /* three blades around a hub */
        unsigned k = g_dial.fan_on ? 0x0B1220u : cc_off;
        cx -= 1.75f;                             /* blades reach cx+12 but cx-8.5 */
        for (int b = 0; b < 3; b++) {
            float a = (float)(b * 120) * 3.14159265f / 180.f;
            html_view_fill_circle(cx + 7.f * cosf(a), cy + 7.f * sinf(a), 5.f, RGB3(k), 255);
        }
        html_view_fill_circle(cx, cy, 3.f, RGB3(k), 255);
    }
    if (FIC("#cc-liq")) {                        /* drop */
        unsigned k = g_dial.liq_on ? 0x0B1220u : cc_off;
        int xs[3] = { (int)cx, (int)cx - 8, (int)cx + 8 };
        int ys[3] = { (int)cy - 13, (int)cy + 2, (int)cy + 2 };
        html_view_fill_poly(xs, ys, 3, RGB3(k), 255);
        html_view_fill_circle(cx, cy + 4.f, 8.f, RGB3(k), 255);
    }
    if (FIC("#cc-qr")) {                         /* a QR code: three finders and a few modules (TOPFLOW's second row) */
        static const signed char f[3][2] = { { -12, -12 }, { 2, -12 }, { -12, 2 } }, m[5][2] = { { 2, 2 }, { 9, 2 }, { 5, 5 }, { 2, 9 }, { 9, 9 } };
        for (int i = 0; i < 3; i++) {
            float l = cx + f[i][0] + 1.f, tp = cy + f[i][1] + 1.f, r = l + 8.f, b = tp + 8.f;
            html_view_line(l, tp, r, tp, t, RGB3(cc_off), 255); html_view_line(l, b, r, b, t, RGB3(cc_off), 255);
            html_view_line(l, tp, l, b, t, RGB3(cc_off), 255);  html_view_line(r, tp, r, b, t, RGB3(cc_off), 255);
            html_view_fill_rect((int)l + 3, (int)tp + 3, 3, 3, RGB3(cc_off), 255);
        }
        for (int i = 0; i < 5; i++) html_view_fill_rect((int)cx + m[i][0], (int)cy + m[i][1], 3, 3, RGB3(cc_off), 255);
    }
    if (FIC("#cc-theme")) {                      /* the palette's two accents and green */
        html_view_fill_circle(cx - 8.f, cy - 6.f, 5.f, RGB3(theme_a()), 255);
        html_view_fill_circle(cx + 8.f, cy - 6.f, 5.f, RGB3(theme_b()), 255);
        html_view_fill_circle(cx, cy + 6.f, 5.f, RGB3(C_OK), 255);
    }
    for (int i = 0; i < 32; i++) {              /* custom pages: app grid */
        char sel[24];
        snprintf(sel, sizeof sel, "#fic-custom-%d", i);
        if (!FIC(sel)) break;
        for (int k = 0; k < 4; k++)
            html_view_fill_round_rect((int)cx - 9 + (k % 2) * 10, (int)cy - 9 + (k / 2) * 10, 8, 8, 2, RGB3(c), 255);
    }
#undef FIC
}

struct charge_boot_state {
    int pct;
    int charger;
    int charging;
    int full;
    long chg_uv;
    long chg_ua;
};

static void charge_boot_refresh(struct charge_boot_state *s)
{
    static devui_data_t d;
    char st[32], pp[256];
    long v;
    memset(s, 0, sizeof *s);
    s->pct = -1;

    if (data_refresh(&d)) {
        s->pct = d.bat_percent;
        s->charger = d.charger_connect ? 1 : 0;
        s->charging = (d.charger_connect || d.charging == 1) ? 1 : 0;   /* charge_status 1 = charging */
        s->chg_uv = d.chg_uv;
        s->chg_ua = d.chg_ua;
    }
    if (s->pct < 0 && read_long_path(psy_path(pp, sizeof pp, "battery", "capacity"), &v))
        s->pct = (int)v;
    if (read_line_path(psy_path(pp, sizeof pp, "battery", "status"), st, sizeof st)) {
        if (!strcmp(st, "Full")) s->full = 1;
        if (!strcmp(st, "Charging")) s->charging = 1;
    }
    if (!s->charger && read_long_path(psy_path(pp, sizeof pp, "usb", "online"), &v))
        s->charger = v != 0;
    if (!s->charger && read_long_path(psy_path(pp, sizeof pp, "usb", "present"), &v))
        s->charger = v != 0;
    if (!s->charger && (s->charging || s->full)) s->charger = 1;
    if (s->chg_uv <= 0 && read_long_path(psy_path(pp, sizeof pp, "usb", "voltage_now"), &v) && v > 0)
        s->chg_uv = v;
    if (s->chg_ua <= 0 && read_long_path(psy_path(pp, sizeof pp, "usb", "current_now"), &v))
        s->chg_ua = v < 0 ? -v : v;
    if (s->pct < 0) s->pct = 0;
    if (s->pct > 100) s->pct = 100;
}

static void render_charge_boot(drm_disp_t *disp)
{
    struct charge_boot_state s;
    const int W = disp->width, H = disp->height;
    const int bx = 54, by = 130, bw = 208, bh = 104;
    const int ix = bx + 7, iy = by + 7, iw = bw - 14, ih = bh - 14;
    const int tipw = 10, tiph = 32;
    int fill_w, pulse, fr, fg, fb;
    char pct[8], line1[32], line2[64];

    charge_boot_refresh(&s);
    g_phase++;

    html_view_fill_rect(0, 0, W, H, 0x09, 0x0d, 0x14, 255);
    html_view_fill_round_rect(-28, 36, 154, 154, 72, 0x18, 0x24, 0x38, 88);
    html_view_fill_round_rect(184, 282, 156, 156, 78, 0x0f, 0x2a, 0x22, 72);
    draw_center_text_px(W / 2, 50, "关机充电", 20, 0, 0xd9, 0xdf, 0xea, 255);

    html_view_fill_round_rect(bx, by, bw, bh, 26, 0xd9, 0xdf, 0xea, 255);
    html_view_fill_round_rect(bx + 3, by + 3, bw - 6, bh - 6, 23, 0x0f, 0x14, 0x1d, 255);
    html_view_fill_round_rect(bx + bw, by + (bh - tiph) / 2, tipw, tiph, 4, 0xd9, 0xdf, 0xea, 255);

    pulse = (int)(g_phase % 24);
    if (pulse > 12) pulse = 24 - pulse;
    fr = 0x5e; fg = 0xc8; fb = 0x5e;
    if (s.full) { fr = 0x58; fg = 0xb7; fb = 0xff; }
    else if (!s.charger && bat_tone(s.pct) == 2) { fr = 0xe8; fg = 0x53; fb = 0x3a; }
    else if (!s.charger && bat_tone(s.pct)) { fr = C_WARN >> 16; fg = C_WARN >> 8 & 255; fb = C_WARN & 255; }
    if (s.charger && !s.full) {
        fr = clampi(fr + pulse * 3, 0, 255);
        fg = clampi(fg + pulse * 2, 0, 255);
        fb = clampi(fb + pulse * 3 / 2, 0, 255);
    }
    fill_w = iw * s.pct / 100;
    if (fill_w <= 0 && s.charger) fill_w = 8;
    if (fill_w > 0) {
        html_view_fill_round_rect(ix, iy, fill_w, ih, 18, fr, fg, fb, 255);
        if (s.charger && !s.full && fill_w > 20) {
            int sheen = ix + ((int)(g_phase * 11) % (fill_w + 28)) - 28;
            if (sheen < ix) sheen = ix;
            if (sheen < ix + fill_w)
                html_view_fill_rect(sheen, iy + 6, 18, ih - 12, 0xff, 0xff, 0xff, 42);
        }
    }

    if (s.charger) {
        int cx = W / 2, cy = by + bh / 2;
        int xs[7] = { cx - 12, cx + 2, cx - 3, cx + 11, cx - 8, cx - 2, cx - 11 };
        int ys[7] = { cy - 30, cy - 30, cy - 6, cy - 6, cy + 30, cy + 5, cy + 5 };
        int shx[7], shy[7];
        int br = s.full ? 0xf5 : 0xff;
        int bg = s.full ? 0xfb : 0xf4;
        int bb = s.full ? 0xff : 0xa7;
        for (int i = 0; i < 7; i++) { shx[i] = xs[i] + 1; shy[i] = ys[i] + 2; }
        html_view_fill_poly(shx, shy, 7, 0x05, 0x08, 0x0c, 120);
        html_view_fill_poly(xs, ys, 7, br, bg, bb, 245);
    }

    snprintf(pct, sizeof pct, "%d%%", s.pct);
    draw_center_text_px(W / 2, 274, pct, 46, 1, 0xf5, 0xf7, 0xfa, 255);

    if (s.full) snprintf(line1, sizeof line1, "已充满");
    else if (s.charging) snprintf(line1, sizeof line1, "充电中");
    else if (s.charger) snprintf(line1, sizeof line1, "已接入电源");
    else snprintf(line1, sizeof line1, "等待充电");
    draw_center_text_px(W / 2, 330, line1, 20, 0, 0x9f, 0xd6, 0xb5, 255);

    if (s.chg_uv > 0 && s.chg_ua > 0)
        snprintf(line2, sizeof line2, "输入 %.1fV · %ldmA", s.chg_uv / 1000000.0, s.chg_ua / 1000);
    else
        snprintf(line2, sizeof line2, "按电源键可熄屏/亮屏");
    draw_center_text_px(W / 2, 364, line2, 14, 0, 0x8e, 0x98, 0xa6, 255);
    draw_center_text_px(W / 2, 436, "短按亮/熄屏 · 长按电源键开机", 13, 0, 0x68, 0x74, 0x84, 255);

    drm_disp_dirty(disp, 0, 0, W - 1, H - 1);
    maybe_dump_fb(disp);
}

#ifdef DEVUI_PLAIN_OPENWRT
static const char *factory_html(const devui_data_t *d);
#endif
static int  g_modal;           /* 0 none, 1 SA, 2 NSA, 3 LTE, 4 signal settings */
static int  g_segdrag;         /* dragging the segmented control (suppress cell highlight) */
static char g_toast[48];       /* toast message ("" = hidden) */
static uint32_t g_toast_until; /* millis the toast hides at */
static int  g_pwr_confirm;     /* power menu: 0 none, 1 poweroff armed, 2 reboot armed */
static uint32_t g_pwr_until;   /* millis the armed state auto-resets at */
#ifndef DEVUI_PLAIN_OPENWRT
static char g_net_pending[16]; /* optimistic net mode until net_select catches up */
#endif
static char g_uni_sa[256], g_uni_nsa[256], g_uni_lte[256];   /* available bands (max seen) */
static char g_sel_sa[256], g_sel_nsa[256], g_sel_lte[256];   /* selected (to lock) */

static int band_count(const char *s) { if (!s[0]) return 0; int n = 1; for (; *s; s++) if (*s == ',') n++; return n; }

static int band_in(const char *list, const char *b)
{
    size_t bl = strlen(b);
    for (const char *p = list; *p; ) {
        const char *c = p; while (*c && *c != ',') c++;
        if ((size_t)(c - p) == bl && !strncmp(p, b, bl)) return 1;
        p = *c ? c + 1 : c;
    }
    return 0;
}
static void band_toggle(char *list, size_t cap, const char *b)
{
    if (band_in(list, b)) {
        char out[256]; int o = 0; size_t bl = strlen(b);
        for (const char *p = list; *p; ) {
            const char *c = p; while (*c && *c != ',') c++;
            if (!((size_t)(c - p) == bl && !strncmp(p, b, bl))) {
                if (o) out[o++] = ',';
                int n = (int)(c - p); if (o + n < (int)sizeof out) { memcpy(out + o, p, n); o += n; }
            }
            p = *c ? c + 1 : c;
        }
        out[o] = 0; snprintf(list, cap, "%s", out);
    } else {
        size_t l = strlen(list);
        snprintf(list + l, cap - l, "%s%s", l ? "," : "", b);
    }
}
/* Render bands as pill chips (selected = highlighted) with the given classes. */
static void build_chips_cls(char *buf, size_t cap, const char *uni, const char *sel,
                            const char *act, const char *pfx, const char *on, const char *off)
{
    char u[256]; snprintf(u, sizeof u, "%s", uni);
    size_t o = 0;
    if (cap == 0) return;
    buf[0] = 0;
    for (char *tk = strtok(u, ","); tk; tk = strtok(NULL, ",")) {
        if (o >= cap) break;   /* full: cap - o must never wrap */
        int n = snprintf(buf + o, cap - o, "<a href='act:%s:%s' class='%s'>%s%s</a>",
                         act, tk, band_in(sel, tk) ? on : off, pfx, tk);
        if (n < 0) break;
        o += (size_t)n;
        if (o >= cap) { o = cap - 1; break; }   /* truncated */
    }
    if (o == 0) snprintf(buf, cap, "<span class='muted'>暂无可选频段</span>");
}

/* One-line summary of a card's current band selection. */
static void band_summary(char *buf, size_t cap, const char *uni, const char *sel, const char *pfx)
{
    if (!sel[0]) { snprintf(buf, cap, "未选择频段"); return; }
    if (!strcmp(uni, sel)) { snprintf(buf, cap, "全部频段（未锁定）"); return; }
    char s[256]; snprintf(s, sizeof s, "%s", sel);
    size_t o = 0;
    for (char *tk = strtok(s, ","); tk && o < cap; tk = strtok(NULL, ",")) {
        int n = snprintf(buf + o, cap - o, "%s%s%s", o ? " " : "已锁 ", pfx, tk);
        if (n < 0) break;
        o += (size_t)n;
    }
}

/* segmented-control cells (shared with the touch handler). */
#ifdef DEVUI_PLAIN_OPENWRT
/* The choices the modem supports (u60pro.cell net_rats_all), at most one cell each; a service that does not say has the
 * three it always had (rats 0: sent by name).  NSA needs its 4G anchor.  "5G" is both kinds of 5G with that anchor, shown
 * only beside 3G (without 3G it is the automatic one).  The cell lit is what the modem is set to (net_rats); a
 * mix made in the web interface lights none. */
typedef struct { const char *id, *lab; int rats; } netmode_t;
enum { NNETMODES_MAX = 6 };
static netmode_t g_nm[NNETMODES_MAX];
static int       g_nm_n;
static int       g_nm_cur = -1;       /* the cell the modem is set to, -1: none of them */
static char      g_nm_pend[8];        /* the id asked for and not yet read back, "" for none */
static uint32_t  g_nm_until;

static int netmode_list(int all, netmode_t *m)
{
    enum { G3 = DEVUI_RAT_3G, G4 = DEVUI_RAT_4G, SA = DEVUI_RAT_SA, NSA = DEVUI_RAT_NSA };
    static const netmode_t k[] = { { "5g", "5G", G4 | SA | NSA }, { "sa", "SA", SA }, { "nsa", "NSA", G4 | NSA },
                                   { "lte", "4G", G4 }, { "3g", "3G", G3 } };
    int n = 0;
    if (!all) {
        m[n++] = (netmode_t){ "auto", "自动", 0 };
        m[n++] = (netmode_t){ "nr", "5G", 0 };
        m[n++] = (netmode_t){ "lte", "4G", 0 };
        return n;
    }
    m[n++] = (netmode_t){ "auto", "自动", all };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
        if ((k[i].rats & all) == k[i].rats && k[i].rats != all) m[n++] = k[i];
    return n;
}

static int netmode_find(const char *id)
{
    for (int k = 0; k < g_nm_n; k++) if (!strcmp(g_nm[k].id, id)) return k;
    return -1;
}

static void netmode_sync(const devui_data_t *d)
{
    if (!d->net_rats_all && !d->net_select[0]) return;      /* no word from the modem service: as it was */
    g_nm_n = netmode_list(d->net_rats_all, g_nm);
    g_nm_cur = -1;
    if (d->net_rats_all) {
        for (int k = 0; k < g_nm_n; k++) if (g_nm[k].rats == d->net_rats) g_nm_cur = k;
    } else {
        g_nm_cur = !strcmp(d->net_select, "WL_AND_5G") ? 0 : !strcmp(d->net_select, "Only_5G") ? 1 :
                   !strcmp(d->net_select, "Only_LTE") ? 2 : -1;
    }
    if (g_nm_pend[0] && g_nm_cur >= 0 && !strcmp(g_nm[g_nm_cur].id, g_nm_pend)) g_nm_pend[0] = 0;
}

/* Ask for a mode: one at a time, and not the one that is set. */
static void netmode_pick(const char *id, uint32_t now)
{
    char params[48] = "";
    int k = netmode_find(id), o = 0;
    if (k < 0 || g_nm_pend[0] || k == g_nm_cur) return;
    if (!g_nm[k].rats || !strcmp(id, "auto")) snprintf(params, sizeof params, "{\"mode\":\"%s\"}", id);
    else {
        static const struct { int bit; const char *n; } r[] = {
            { DEVUI_RAT_3G, "3g" }, { DEVUI_RAT_4G, "4g" }, { DEVUI_RAT_SA, "sa" }, { DEVUI_RAT_NSA, "nsa" } };
        o = snprintf(params, sizeof params, "{\"rats\":\"");
        for (int i = 0, first = 1; i < 4; i++)
            if (g_nm[k].rats & r[i].bit) { o += snprintf(params + o, sizeof params - o, "%s%s", first ? "" : ",", r[i].n); first = 0; }
        snprintf(params + o, sizeof params - o, "\"}");
    }
    datad_control_async("network.set_mode", params, NULL);
    snprintf(g_nm_pend, sizeof g_nm_pend, "%s", id);
    g_nm_until = now + 25000;
}

/* A choice the modem has not taken over in time: the page goes back to what it is set to.  1 when that happened. */
static int netmode_expired(uint32_t now)
{
    if (!g_nm_pend[0] || (int32_t)(now - g_nm_until) < 0) return 0;
    g_nm_pend[0] = 0;
    return 1;
}
static int netmode_count(void) { return g_nm_n; }
#else
static void net_mode_apply(const char *mode)
{
    char params[64], cmd[160];

    snprintf(params, sizeof params, "{\"mode\":\"%s\"}", mode);
    snprintf(cmd, sizeof cmd,
             "ubus call zte_nwinfo_api nwinfo_set_netselect '{\"net_select\":\"%s\"}' >/dev/null 2>&1", mode);
    datad_control_async("network.set_mode", params, cmd);
}
#define NNETMODES 4
static const struct { const char *v, *lab; } g_netmodes[NNETMODES] = {
    { "WL_AND_5G", "自动" }, { "Only_5G", "5G SA" },
    { "LTE_AND_5G", "5G NSA" }, { "Only_LTE", "4G" } };
/* The TopFlow firmware names its automatic mode 4G_AND_5G. */
static const char *netmode_value(int k)
{
    return k == 0 && dev_is_tf() ? "4G_AND_5G" : g_netmodes[k].v;
}
static int netmode_count(void) { return NNETMODES; }
#endif
static const struct { int ms; const char *lab; } g_autooffs[6] = {
    { 0, "关" }, { 30000, "30秒" }, { 60000, "1分" },
    { 120000, "2分" }, { 300000, "5分" }, { 600000, "10分" } };
static const struct { int ms; const char *lab; } g_refresh_rates[5] = {
    { 0, "停止" }, { 500, "0.5s" }, { 1000, "1s" }, { 2000, "2s" }, { 5000, "5s" } };
static int normalize_refresh_ms(int ms)
{
    switch (ms) {
    case 0:
    case 500:
    case 1000:
    case 2000:
    case 5000:
        return ms;
    default:
        return 1000;
    }
}

/* The /modem/... signaling API only exists in the private datad build; the public
 * datad serves neighbors through /state and its own control actions instead.
 * Probe once datad answers and re-check rarely, so a public datad costs no
 * per-refresh requests. -1 = not known yet. */
static int g_modem_api = -1;
static uint32_t g_modem_api_probe_at;

static int modem_api_available(void)
{
    uint32_t now = millis();
    int status;

    if (g_modem_api >= 0 && (uint32_t)(now - g_modem_api_probe_at) < 300000)
        return g_modem_api;
    if (g_modem_api < 0 && g_modem_api_probe_at &&
        (uint32_t)(now - g_modem_api_probe_at) < 5000)
        return 0;
    g_modem_api_probe_at = now;
    status = datad_request("GET", "/modem/signal-metrics", NULL, NULL, 0,
                           DATAD_HTTP_TIMEOUT_MS);
    if (status > 0) g_modem_api = status != 404;
    return g_modem_api > 0;
}

static void datad_modem_control(const char *query)
{
    char path[160];

    if (snprintf(path, sizeof path, "/modem/control?%s", query) >= (int)sizeof path)
        return;
    (void)datad_request("POST", path, "", NULL, 0, DATAD_HTTP_TIMEOUT_MS);
}

static int datad_set_refresh_ms(int ms)
{
    char params[48];

    ms = normalize_refresh_ms(ms);
    if (modem_api_available()) {
        char q[32];
        snprintf(q, sizeof q, "poll_ms=%d", ms);
        datad_modem_control(q);
    }
    /* 0 only pauses the screen; datad keeps sampling at its own period.  The own sampler of plain OpenWrt slows down
     * to half a minute instead (nothing shows the data then; the Wi-Fi worker still counts stations from it). */
#ifdef DEVUI_PLAIN_OPENWRT
    if (ms <= 0) ms = 30000;
#endif
    if (ms <= 0) return 0;
    snprintf(params, sizeof params, "{\"milliseconds\":%d}", ms);
    datad_control_async("state.set_interval", params, NULL);
    return 0;
}

static int datad_set_signal_read(int on)
{
    if (modem_api_available()) {
        char q[48];
        snprintf(q, sizeof q, "ml1_raw=%d&active=%d", on ? 1 : 0, (on || g_sig_parse) ? 1 : 0);
        datad_modem_control(q);
        return 0;
    }
    if (!SIG_SETTINGS) return 0;   /* the modem service has no neighbor.set ("not supported") */
    /* Public datad: "read signaling" drives the DIAG neighbor collector. */
    datad_control_async("neighbor.set", on ? "{\"enabled\":true}" : "{\"enabled\":false}", NULL);
    return 0;
}

static int datad_set_signal_parse(int on)
{
    if (modem_api_available()) {
        char q[48];
        snprintf(q, sizeof q, "lte=%d&nr=%d&active=%d", on ? 1 : 0, on ? 1 : 0,
                 (g_sig_read || on) ? 1 : 0);
        datad_modem_control(q);
    }
    /* Public datad has no decoder switch; parse only gates the UI pages. */
    return 0;
}

#define SIGNAL_CACHE_PATH g_signal_cache_file

static int signal_cache_get(const char *key, char *dst, size_t cap)
{
    FILE *fp;
    char line[192];
    size_t key_len;
    int found = 0;

    if (!key || !dst || cap == 0)
        return 0;
    key_len = strlen(key);
    fp = fopen(SIGNAL_CACHE_PATH, "r");
    if (!fp)
        return 0;
    while (fgets(line, sizeof line, fp)) {
        char *v;
        char *e;

        if (strncmp(line, key, key_len) || line[key_len] != '=')
            continue;
        v = line + key_len + 1;
        e = v + strlen(v);
        while (e > v && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' '))
            *--e = '\0';
        if (*v) {
            snprintf(dst, cap, "%s", v);
            found = 1;
        }
    }
    fclose(fp);
    return found;
}

static void signal_cache_put(const char *key, const char *value)
{
    FILE *in;
    FILE *out;
    char line[256];
    char old[128];
    char tmp_path[sizeof(SIGNAL_CACHE_PATH) + 8];
    size_t key_len;

    if (!key || !value || !value[0] || !strcmp(value, "-") ||
        !strcmp(value, "已关闭"))
        return;
    if (strchr(key, '=') || strchr(key, '\n') || strchr(value, '\n') ||
        strchr(value, '\r'))
        return;
    if (signal_cache_get(key, old, sizeof old) && !strcmp(old, value))
        return;
    snprintf(tmp_path, sizeof tmp_path, "%s.tmp", SIGNAL_CACHE_PATH);
    out = fopen(tmp_path, "w");
    if (!out)
        return;
    key_len = strlen(key);
    in = fopen(SIGNAL_CACHE_PATH, "r");
    if (in) {
        while (fgets(line, sizeof line, in)) {
            if (!strncmp(line, key, key_len) && line[key_len] == '=')
                continue;
            fputs(line, out);
        }
        fclose(in);
    }
    fprintf(out, "%s=%s\n", key, value);
    if (fclose(out) != 0 || rename(tmp_path, SIGNAL_CACHE_PATH) != 0)
        unlink(tmp_path);
}

struct signal_bundle {
    char cell_key[64];
    char ta[32];
    char lte_ta[32];
    char lte_rrc[128];
    char lte_nas[128];
    char lte_mcs[32];
    char lte_modulation[32];
    char lte_rb[32];
    char lte_grants[32];
    char lte_bler[32];
    char lte_pusch[96];
    char lte_pucch[96];
    char nr_ta[32];
    char nr_rrc[128];
    char nr_nas[128];
    char nr_mcs[32];
    char nr_modulation[32];
    char nr_mimo[64];
    char nr_layers[32];
    char nr_dl_rb[32];
    char nr_dl_grants[32];
    char nr_ul_rb[32];
    char nr_ul_grants[32];
    char nr_bler[32];
    char nr_pusch[96];
    char nr_pucch[96];
    char nr_ports[64];
    char nr_beam[128];
    char nr_serving_ssb[32];
    char nr_vendor[64];
    int lte_carrier_n;
    int nr_carrier_n;
    int lte_neighbor_n;
    int nr_neighbor_n;
    struct signal_carrier_metric lte_carriers[SIGNAL_MAX_CARRIERS];
    struct signal_carrier_metric nr_carriers[SIGNAL_MAX_CARRIERS];
    struct signal_neighbor_metric lte_neighbors[SIGNAL_MAX_NEIGHBORS];
    struct signal_neighbor_metric nr_neighbors[SIGNAL_MAX_NEIGHBORS];
};

static void signal_bundle_reset(struct signal_bundle *b)
{
    if (!b) return;
    snprintf(b->cell_key, sizeof b->cell_key, "-");
    snprintf(b->ta, sizeof b->ta, "-");
    snprintf(b->lte_ta, sizeof b->lte_ta, "-");
    snprintf(b->lte_rrc, sizeof b->lte_rrc, "-");
    snprintf(b->lte_nas, sizeof b->lte_nas, "-");
    snprintf(b->lte_mcs, sizeof b->lte_mcs, "-");
    snprintf(b->lte_modulation, sizeof b->lte_modulation, "-");
    snprintf(b->lte_rb, sizeof b->lte_rb, "-");
    snprintf(b->lte_grants, sizeof b->lte_grants, "-");
    snprintf(b->lte_bler, sizeof b->lte_bler, "-");
    snprintf(b->lte_pusch, sizeof b->lte_pusch, "-");
    snprintf(b->lte_pucch, sizeof b->lte_pucch, "-");
    snprintf(b->nr_ta, sizeof b->nr_ta, "-");
    snprintf(b->nr_rrc, sizeof b->nr_rrc, "-");
    snprintf(b->nr_nas, sizeof b->nr_nas, "-");
    snprintf(b->nr_mcs, sizeof b->nr_mcs, "-");
    snprintf(b->nr_modulation, sizeof b->nr_modulation, "-");
    snprintf(b->nr_mimo, sizeof b->nr_mimo, "-");
    snprintf(b->nr_layers, sizeof b->nr_layers, "-");
    snprintf(b->nr_dl_rb, sizeof b->nr_dl_rb, "-");
    snprintf(b->nr_dl_grants, sizeof b->nr_dl_grants, "-");
    snprintf(b->nr_ul_rb, sizeof b->nr_ul_rb, "-");
    snprintf(b->nr_ul_grants, sizeof b->nr_ul_grants, "-");
    snprintf(b->nr_bler, sizeof b->nr_bler, "-");
    snprintf(b->nr_pusch, sizeof b->nr_pusch, "-");
    snprintf(b->nr_pucch, sizeof b->nr_pucch, "-");
    snprintf(b->nr_ports, sizeof b->nr_ports, "-");
    snprintf(b->nr_beam, sizeof b->nr_beam, "-");
    snprintf(b->nr_serving_ssb, sizeof b->nr_serving_ssb, "-");
    snprintf(b->nr_vendor, sizeof b->nr_vendor, "-");
    b->lte_carrier_n = 0;
    b->nr_carrier_n = 0;
    b->lte_neighbor_n = 0;
    b->nr_neighbor_n = 0;
    for (int i = 0; i < SIGNAL_MAX_CARRIERS; i++) {
        signal_carrier_metric_reset(&b->lte_carriers[i]);
        signal_carrier_metric_reset(&b->nr_carriers[i]);
    }
    for (int i = 0; i < SIGNAL_MAX_NEIGHBORS; i++) {
        signal_neighbor_metric_reset(&b->lte_neighbors[i]);
        signal_neighbor_metric_reset(&b->nr_neighbors[i]);
    }
}

static int signal_value_present(const char *s)
{
    return s && s[0] && strcmp(s, "-") != 0 && strcmp(s, "已关闭") != 0;
}

static void signal_value_keep_last(char *cur, size_t cur_cap, char *sticky, size_t sticky_cap)
{
    if (!cur || cur_cap == 0 || !sticky || sticky_cap == 0)
        return;
    if (signal_value_present(cur)) {
        snprintf(sticky, sticky_cap, "%s", cur);
        return;
    }
    if (signal_value_present(sticky))
        snprintf(cur, cur_cap, "%s", sticky);
}

static void signal_metric_get(const char *obj, const char *key, char *dst, size_t cap)
{
    char tmp[128];

    if (!obj || !key || !dst || cap == 0)
        return;
    if (json_get(obj, key, tmp, sizeof tmp) && signal_value_present(tmp))
        snprintf(dst, cap, "%s", tmp);
}

static void signal_copy_value(char *dst, size_t cap, const char *src)
{
    size_t n;

    if (!dst || cap == 0)
        return;
    if (!src)
        src = "";
    n = strlen(src);
    if (n >= cap)
        n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

static int signal_json_next_object(const char **pp, char *dst, size_t cap)
{
    const char *p;
    size_t n = 0;
    int depth = 0;
    int in_str = 0;

    if (!pp || !*pp || !dst || cap == 0)
        return 0;
    p = *pp;
    while (*p && *p != '{')
        p++;
    if (*p != '{')
        return 0;
    while (*p && n < cap - 1) {
        char ch = *p;
        if (in_str) {
            if (ch == '\\' && p[1]) {
                dst[n++] = *p++;
                if (n < cap - 1)
                    dst[n++] = *p++;
                continue;
            }
            if (ch == '"')
                in_str = 0;
        } else {
            if (ch == '"')
                in_str = 1;
            else if (ch == '{')
                depth++;
            else if (ch == '}') {
                depth--;
                dst[n++] = *p++;
                if (depth == 0)
                    break;
                continue;
            }
        }
        dst[n++] = *p++;
    }
    dst[n] = 0;
    *pp = p;
    return depth == 0 && n > 0;
}

static void signal_carrier_metric_get(const char *obj, const char *key,
                                      char *dst, size_t cap)
{
    char tmp[96];

    if (!obj || !key || !dst || cap == 0)
        return;
    if (json_get(obj, key, tmp, sizeof tmp) && signal_value_present(tmp))
        signal_copy_value(dst, cap, tmp);
}

static int signal_parse_carriers(const char *parent, int is_nr,
                                 struct signal_carrier_metric *out, int max)
{
    char arr[16384];
    char obj[1536];
    const char *p;
    int n = 0;

    if (!parent || !out || max <= 0)
        return 0;
    if (!json_get(parent, "carriers", arr, sizeof arr))
        return 0;
    p = arr;
    while (n < max && signal_json_next_object(&p, obj, sizeof obj)) {
        struct signal_carrier_metric *m = &out[n];
        signal_carrier_metric_reset(m);
        m->valid = 1;
        signal_carrier_metric_get(obj, "name", m->name, sizeof m->name);
        signal_carrier_metric_get(obj, "type", m->type, sizeof m->type);
        signal_carrier_metric_get(obj, "pci", m->pci, sizeof m->pci);
        signal_carrier_metric_get(obj, is_nr ? "nrarfcn" : "earfcn", m->arfcn, sizeof m->arfcn);
        signal_carrier_metric_get(obj, "rb", m->rb, sizeof m->rb);
        signal_carrier_metric_get(obj, "grants", m->grants, sizeof m->grants);
        signal_carrier_metric_get(obj, "dl_rb", m->dl_rb, sizeof m->dl_rb);
        signal_carrier_metric_get(obj, "dl_grants", m->dl_grants, sizeof m->dl_grants);
        signal_carrier_metric_get(obj, "ul_rb", m->ul_rb, sizeof m->ul_rb);
        signal_carrier_metric_get(obj, "ul_grants", m->ul_grants, sizeof m->ul_grants);
        signal_carrier_metric_get(obj, "mcs", m->mcs, sizeof m->mcs);
        signal_carrier_metric_get(obj, "modulation", m->modulation, sizeof m->modulation);
        signal_carrier_metric_get(obj, "mimo", m->mimo, sizeof m->mimo);
        signal_carrier_metric_get(obj, "layers", m->layers, sizeof m->layers);
        signal_carrier_metric_get(obj, "bler_pct", m->bler, sizeof m->bler);
        signal_carrier_metric_get(obj, "ssb", m->ssb, sizeof m->ssb);
        signal_carrier_metric_get(obj, "serving_ssb", m->serving_ssb, sizeof m->serving_ssb);
        signal_carrier_metric_get(obj, "ml1_rsrp", m->ml1_rsrp, sizeof m->ml1_rsrp);
        signal_carrier_metric_get(obj, "ml1_rsrq", m->ml1_rsrq, sizeof m->ml1_rsrq);
        signal_carrier_metric_get(obj, "ml1_sinr", m->ml1_sinr, sizeof m->ml1_sinr);
        n++;
    }
    return n;
}

static void signal_lte_band_from_earfcn(const char *earfcn, char *dst, size_t cap)
{
    struct range { long lo, hi; const char *band; };
    static const struct range ranges[] = {
        { 0, 599, "B1" }, { 600, 1199, "B2" }, { 1200, 1949, "B3" },
        { 1950, 2399, "B4" }, { 2400, 2649, "B5" }, { 2750, 3449, "B7" },
        { 3450, 3799, "B8" }, { 5010, 5179, "B12" }, { 5180, 5279, "B13" },
        { 5730, 5849, "B17" }, { 5850, 5999, "B18" }, { 6000, 6149, "B19" },
        { 6150, 6449, "B20" }, { 8690, 9039, "B26" }, { 9210, 9659, "B28" },
        { 36200, 36349, "B34" }, { 37750, 38249, "B38" },
        { 38250, 38649, "B39" }, { 38650, 39649, "B40" },
        { 39650, 41589, "B41" },
    };
    char *end = NULL;
    long v;

    if (!dst || cap == 0) return;
    if (!signal_value_present(earfcn)) { snprintf(dst, cap, "-"); return; }
    v = strtol(earfcn, &end, 10);
    if (end == earfcn || v <= 0) { snprintf(dst, cap, "-"); return; }
    for (size_t i = 0; i < sizeof(ranges) / sizeof(ranges[0]); i++)
        if (v >= ranges[i].lo && v <= ranges[i].hi) {
            snprintf(dst, cap, "%s", ranges[i].band);
            return;
        }
    snprintf(dst, cap, "E%.20s", earfcn);
}

static void signal_nr_band_from_nrarfcn(const char *nrarfcn, char *dst, size_t cap)
{
    struct range { long lo, hi; const char *band; };
    static const struct range ranges[] = {
        { 151600, 160600, "n28" }, { 173800, 178800, "n5" },
        { 185000, 192000, "n8" }, { 361000, 376000, "n3" },
        { 422000, 434000, "n1" }, { 460000, 480000, "n40" },
        { 499200, 537999, "n41" }, { 514000, 524000, "n38" },
        { 620000, 653333, "n78" }, { 653334, 680000, "n77" },
        { 636667, 646666, "n48" }, { 693334, 733333, "n79" },
    };
    char *end = NULL;
    long v;

    if (!dst || cap == 0) return;
    if (!signal_value_present(nrarfcn)) { snprintf(dst, cap, "-"); return; }
    v = strtol(nrarfcn, &end, 10);
    if (end == nrarfcn || v <= 0) { snprintf(dst, cap, "-"); return; }
    for (size_t i = 0; i < sizeof(ranges) / sizeof(ranges[0]); i++)
        if (v >= ranges[i].lo && v <= ranges[i].hi) {
            snprintf(dst, cap, "%s", ranges[i].band);
            return;
        }
    snprintf(dst, cap, "N%.20s", nrarfcn);
}

static int signal_parse_neighbors(const char *parent, int is_nr,
                                  struct signal_neighbor_metric *out, int max)
{
    char arr[8192];
    char obj[1024];
    const char *p;
    int n = 0;

    if (!parent || !out || max <= 0)
        return 0;
    if (!json_get(parent, "neighbors", arr, sizeof arr))
        return 0;
    p = arr;
    while (n < max && signal_json_next_object(&p, obj, sizeof obj)) {
        struct signal_neighbor_metric *m = &out[n];
        signal_neighbor_metric_reset(m);
        signal_carrier_metric_get(obj, "pci", m->pci, sizeof m->pci);
        signal_carrier_metric_get(obj, "band", m->band, sizeof m->band);
        signal_carrier_metric_get(obj, is_nr ? "nrarfcn" : "earfcn", m->arfcn, sizeof m->arfcn);
        if (!signal_value_present(m->arfcn))
            signal_carrier_metric_get(obj, "arfcn", m->arfcn, sizeof m->arfcn);
        signal_carrier_metric_get(obj, "rsrp", m->rsrp, sizeof m->rsrp);
        signal_carrier_metric_get(obj, "rsrq", m->rsrq, sizeof m->rsrq);
        if (!signal_value_present(m->band)) {
            if (is_nr)
                signal_nr_band_from_nrarfcn(m->arfcn, m->band, sizeof m->band);
            else
                signal_lte_band_from_earfcn(m->arfcn, m->band, sizeof m->band);
        }
        if (signal_value_present(m->pci) ||
            signal_value_present(m->rsrp) ||
            signal_value_present(m->rsrq)) {
            m->valid = 1;
            n++;
        }
    }
    return n;
}

static int signal_carrier_is_pcell(const struct signal_carrier_metric *m)
{
    if (!m || !m->valid)
        return 0;
    return !strcasecmp(m->type, "PCell") || !strcasecmp(m->name, "PCell");
}

static int signal_carrier_same_text(const char *a, const char *b)
{
    return signal_value_present(a) && signal_value_present(b) && !strcmp(a, b);
}

static struct signal_carrier_metric *signal_pick_carrier_metric(struct signal_carrier_metric *list,
                                                               int n,
                                                               const char *pci,
                                                               const char *arfcn,
                                                               int prefer_pcell)
{
    struct signal_carrier_metric *pcell_fallback = NULL;

    if (!list || n <= 0)
        return NULL;

    for (int i = 0; i < n; i++) {
        struct signal_carrier_metric *m = &list[i];
        if (!m->valid || m->used)
            continue;
        if (prefer_pcell && !signal_carrier_is_pcell(m))
            continue;
        if (!prefer_pcell && signal_carrier_is_pcell(m))
            continue;
        if (signal_carrier_same_text(m->arfcn, arfcn)) {
            if (signal_value_present(m->pci) && signal_value_present(pci) &&
                !signal_carrier_same_text(m->pci, pci))
                continue;
            m->used = 1;
            return m;
        }
        if (prefer_pcell && signal_carrier_same_text(m->pci, pci)) {
            m->used = 1;
            return m;
        }
        if (prefer_pcell && !pcell_fallback)
            pcell_fallback = m;
    }

    if (pcell_fallback)
        pcell_fallback->used = 1;
    return prefer_pcell ? pcell_fallback : NULL;
}

static void signal_bundle_apply_metrics(struct signal_bundle *b)
{
    static char json[32768];
    static char lte[8192];
    static char nr[24576];
    FILE *fp;
    size_t n;
    int rc;

    if (!b || !g_sig_read || !modem_api_available())
        return;
    fp = popen("/usr/bin/wget -T 1 -qO- 'http://127.0.0.1:9460/modem/signal-metrics' 2>/dev/null", "r");
    if (!fp)
        return;
    n = fread(json, 1, sizeof(json) - 1, fp);
    rc = pclose(fp);
    if (rc != 0 || n == 0)
        return;
    json[n] = 0;

    signal_metric_get(json, "cell_vendor", b->nr_vendor, sizeof b->nr_vendor);
    signal_metric_get(json, "cell_key", b->cell_key, sizeof b->cell_key);
    signal_metric_get(json, "ta", b->ta, sizeof b->ta);
    if (json_get(json, "lte", lte, sizeof lte)) {
        signal_metric_get(lte, "ta", b->lte_ta, sizeof b->lte_ta);
        signal_metric_get(lte, "mcs", b->lte_mcs, sizeof b->lte_mcs);
        signal_metric_get(lte, "modulation", b->lte_modulation, sizeof b->lte_modulation);
        signal_metric_get(lte, "rb", b->lte_rb, sizeof b->lte_rb);
        signal_metric_get(lte, "grants", b->lte_grants, sizeof b->lte_grants);
        signal_metric_get(lte, "bler_pct", b->lte_bler, sizeof b->lte_bler);
        signal_metric_get(lte, "pusch", b->lte_pusch, sizeof b->lte_pusch);
        signal_metric_get(lte, "pucch", b->lte_pucch, sizeof b->lte_pucch);
        b->lte_carrier_n = signal_parse_carriers(lte, 0, b->lte_carriers,
                                                 SIGNAL_MAX_CARRIERS);
        b->lte_neighbor_n = signal_parse_neighbors(lte, 0, b->lte_neighbors,
                                                   SIGNAL_MAX_NEIGHBORS);
    }
    if (json_get(json, "nr", nr, sizeof nr)) {
        signal_metric_get(nr, "ta", b->nr_ta, sizeof b->nr_ta);
        signal_metric_get(nr, "mcs", b->nr_mcs, sizeof b->nr_mcs);
        signal_metric_get(nr, "modulation", b->nr_modulation, sizeof b->nr_modulation);
        signal_metric_get(nr, "mimo", b->nr_mimo, sizeof b->nr_mimo);
        signal_metric_get(nr, "layers", b->nr_layers, sizeof b->nr_layers);
        signal_metric_get(nr, "dl_rb", b->nr_dl_rb, sizeof b->nr_dl_rb);
        signal_metric_get(nr, "dl_grants", b->nr_dl_grants, sizeof b->nr_dl_grants);
        signal_metric_get(nr, "ul_rb", b->nr_ul_rb, sizeof b->nr_ul_rb);
        signal_metric_get(nr, "ul_grants", b->nr_ul_grants, sizeof b->nr_ul_grants);
        signal_metric_get(nr, "bler_pct", b->nr_bler, sizeof b->nr_bler);
        signal_metric_get(nr, "pusch", b->nr_pusch, sizeof b->nr_pusch);
        signal_metric_get(nr, "pucch", b->nr_pucch, sizeof b->nr_pucch);
        signal_metric_get(nr, "ports", b->nr_ports, sizeof b->nr_ports);
        signal_metric_get(nr, "ssb", b->nr_beam, sizeof b->nr_beam);
        signal_metric_get(nr, "serving_ssb", b->nr_serving_ssb, sizeof b->nr_serving_ssb);
        b->nr_carrier_n = signal_parse_carriers(nr, 1, b->nr_carriers,
                                                SIGNAL_MAX_CARRIERS);
        b->nr_neighbor_n = signal_parse_neighbors(nr, 1, b->nr_neighbors,
                                                  SIGNAL_MAX_NEIGHBORS);
    }
    if (!signal_value_present(b->ta)) {
        if (signal_value_present(b->nr_ta))
            snprintf(b->ta, sizeof b->ta, "%s", b->nr_ta);
        else if (signal_value_present(b->lte_ta))
            snprintf(b->ta, sizeof b->ta, "%s", b->lte_ta);
    }
}

static void signal_slot_label(const char *slot_json, char *dst, size_t cap)
{
    char data[8192];
    char decoded[8192];
    char message[1024];
    char name[256];
    char scope[256];
    char summary[256];

    if (!dst || cap == 0) return;
    if (!slot_json || !slot_json[0] || !strncmp(slot_json, "null", 4)) {
        snprintf(dst, cap, "-");
        return;
    }
    if (json_get(slot_json, "data", data, sizeof data)) {
        if (json_get(data, "decoded", decoded, sizeof decoded)) {
            if (json_get(decoded, "message", message, sizeof message) && message[0]) {
                if (message[0] == '{') {
                    if (json_get(message, "name", name, sizeof name) && name[0]) {
                        snprintf(dst, cap, "%s", name);
                        return;
                    }
                } else {
                    snprintf(dst, cap, "%s", message);
                    return;
                }
            }
            if (json_get(decoded, "scope", scope, sizeof scope) && scope[0]) {
                snprintf(dst, cap, "%s", scope);
                return;
            }
        }
        if (json_get(data, "summary", summary, sizeof summary) && summary[0]) {
            snprintf(dst, cap, "%s", summary);
            return;
        }
    }
    snprintf(dst, cap, "-");
}

static int json_pick_scalar_string(const char *obj, const char *const *keys, size_t nkeys,
                                   char *dst, size_t cap);
static int fetch_signal_raw_field(const char *kind, const char *const *keys, size_t nkeys,
                                  char *dst, size_t cap);
static int fetch_signal_raw_vendor(const char *kind, char *dst, size_t cap);

static int fetch_signal_raw_int_field(const char *kind, const char *const *keys, size_t nkeys,
                                      char *dst, size_t cap)
{
    char json[4096];
    char data[3600];
    char cmd[256];
    FILE *fp;
    size_t n;
    int rc;

    if (!dst || cap == 0 || !kind || !keys || nkeys == 0 || !g_sig_read ||
        !modem_api_available())
        return 0;
    if (snprintf(cmd, sizeof cmd,
                 "/usr/bin/wget -T 1 -qO- 'http://127.0.0.1:9460/modem/latest?kind=%s' 2>/dev/null",
                 kind) >= (int)sizeof cmd)
        return 0;

    fp = popen(cmd, "r");
    if (!fp) return 0;
    n = fread(json, 1, sizeof json - 1, fp);
    rc = pclose(fp);
    if (rc != 0 || n == 0) return 0;
    json[n] = 0;
    if (!json_get(json, "data", data, sizeof data))
        return 0;

    for (size_t i = 0; i < nkeys; i++) {
        long v = json_get_int(data, keys[i], -2147483647L);
        if (v != -2147483647L) {
            snprintf(dst, cap, "%ld", v);
            return 1;
        }
    }
    return 0;
}

static int signal_key_tail_is_boundary(char c)
{
    return !((c >= 'A' && c <= 'Z') ||
             (c >= 'a' && c <= 'z') ||
             (c >= '0' && c <= '9') ||
             c == '_' || c == '-');
}

static int signal_parse_deltaf_number(const char *p, int *out)
{
    int sign = 1;
    int v = 0;
    int any = 0;

    if (!p || !out)
        return 0;
    if (*p == '-') {
        sign = -1;
        p++;
    }
    while (*p >= '0' && *p <= '9') {
        any = 1;
        v = v * 10 + (*p - '0');
        p++;
    }
    if (!any)
        return 0;
    *out = sign * v;
    return 1;
}

static int signal_extract_deltaf_value(const char *text, const char *key, int *out)
{
    const size_t key_len = strlen(key);
    const char *p;

    if (!text || !key || !out)
        return 0;
    for (p = strstr(text, key); p; p = strstr(p + 1, key)) {
        const char *q;
        const char *limit;
        const char *v;
        const char *colon;

        if (!signal_key_tail_is_boundary(p[key_len]))
            continue;
        q = p + key_len;
        limit = q + 160;
        v = strstr(q, "deltaF");
        if (v && v < limit && signal_parse_deltaf_number(v + 6, out))
            return 1;
        colon = strchr(q, ':');
        if (!colon || colon >= limit)
            continue;
        colon++;
        while (*colon == ' ' || *colon == '\t' || *colon == '"' || *colon == '\\')
            colon++;
        if (signal_parse_deltaf_number(colon, out))
            return 1;
    }
    return 0;
}

static int signal_detect_vendor_from_text(const char *text, char *dst, size_t cap)
{
    static const char *const keys[5] = {
        "deltaF-PUCCH-Format1",
        "deltaF-PUCCH-Format1b",
        "deltaF-PUCCH-Format2",
        "deltaF-PUCCH-Format2a",
        "deltaF-PUCCH-Format2b"
    };
    int v[5];

    if (!text || !dst || cap == 0)
        return 0;
    if (signal_extract_deltaf_value(text, keys[0], &v[0]) &&
        signal_extract_deltaf_value(text, keys[1], &v[1]) &&
        signal_extract_deltaf_value(text, keys[2], &v[2]) &&
        signal_extract_deltaf_value(text, keys[3], &v[3]) &&
        signal_extract_deltaf_value(text, keys[4], &v[4])) {
        if (v[0] == 0 && v[1] == 3 && v[2] == 0 && v[3] == 0 && v[4] == 0)
            snprintf(dst, cap, "Ericsson");
        else if (v[0] == 0 && v[1] == 3 && v[2] == 1 && v[3] == 2 && v[4] == 2)
            snprintf(dst, cap, "Huawei");
        else if (v[0] == 0 && v[1] == 1 && v[2] == 0 && v[3] == 0 && v[4] == 0)
            snprintf(dst, cap, "Nokia");
        else if (v[0] == 2 && v[1] == 3 && v[2] == 1 && v[3] == 2 && v[4] == 2)
            snprintf(dst, cap, "ZTE");
        else
            return 0;
        return 1;
    }
    if (strstr(text, "maxCarriersRequestedDL") &&
        strstr(text, "maxCarriersRequestedUL")) {
        snprintf(dst, cap, "Huawei");
        return 1;
    }
    return 0;
}

static int fetch_signal_bundle(struct signal_bundle *out)
{
    static uint32_t cached_at;
    static int cached_valid;
    static struct signal_bundle cached;
    char json[16384];
    char slot[8192];
    char data[8192];
    char decoded[8192];
    uint32_t now = millis();
    FILE *fp;
    size_t n;
    int rc;
    static const char *const nr_port_keys[] = {
        "csi_rs_ports", "csi_rs_nrof_ports", "nrofPorts", "ports", "num_ports"
    };
    static const char *const nr_ssb_keys[] = {
        "ssb_positions_in_burst_active", "ssb_positions_in_burst", "ssb_index",
        "csi_ssb_resource_set", "ssb_positions_in_burst_short_bitmap",
        "ssb_positions_in_burst_medium_bitmap", "ssb_positions_in_burst_long_bitmap"
    };

    if (out) signal_bundle_reset(out);
    if (cached_at && (uint32_t)(now - cached_at) < 50) {
        if (out) *out = cached;
        return cached_valid;
    }

    cached_at = now;
    cached_valid = 0;
    signal_bundle_reset(&cached);
    if (!modem_api_available()) {
        if (out) *out = cached;
        return 0;
    }
    fp = popen("/usr/bin/wget -T 1 -qO- 'http://127.0.0.1:9460/modem/latest-signals' 2>/dev/null", "r");
    if (!fp) {
        if (out) *out = cached;
        return 0;
    }
    n = fread(json, 1, sizeof(json) - 1, fp);
    rc = pclose(fp);
    if (rc == 0 && n > 0) {
        json[n] = 0;
        if (json_get(json, "lte_rrc", slot, sizeof slot)) {
            signal_slot_label(slot, cached.lte_rrc, sizeof cached.lte_rrc);
            if (json_get(slot, "data", data, sizeof data)) {
                if (json_get(data, "decoded", decoded, sizeof decoded))
                    (void)signal_detect_vendor_from_text(decoded, cached.nr_vendor, sizeof cached.nr_vendor);
                if (!signal_value_present(cached.nr_vendor))
                    (void)signal_detect_vendor_from_text(data, cached.nr_vendor, sizeof cached.nr_vendor);
            }
        }
        if (json_get(json, "lte_nas", slot, sizeof slot)) signal_slot_label(slot, cached.lte_nas, sizeof cached.lte_nas);
        if (json_get(json, "nr_rrc", slot, sizeof slot)) {
            signal_slot_label(slot, cached.nr_rrc, sizeof cached.nr_rrc);
            if (json_get(slot, "data", data, sizeof data)) {
                if (json_get(data, "decoded", decoded, sizeof decoded)) {
                    (void)json_pick_scalar_string(decoded, nr_port_keys,
                                                  sizeof nr_port_keys / sizeof nr_port_keys[0],
                                                  cached.nr_ports, sizeof cached.nr_ports);
                    (void)json_pick_scalar_string(decoded, nr_ssb_keys,
                                                  sizeof nr_ssb_keys / sizeof nr_ssb_keys[0],
                                                  cached.nr_beam, sizeof cached.nr_beam);
                    (void)signal_detect_vendor_from_text(decoded, cached.nr_vendor, sizeof cached.nr_vendor);
                }
                if (!strcmp(cached.nr_ports, "-")) {
                    (void)json_pick_scalar_string(data, nr_port_keys,
                                                  sizeof nr_port_keys / sizeof nr_port_keys[0],
                                                  cached.nr_ports, sizeof cached.nr_ports);
                }
                if (!strcmp(cached.nr_beam, "-")) {
                    (void)json_pick_scalar_string(data, nr_ssb_keys,
                                                  sizeof nr_ssb_keys / sizeof nr_ssb_keys[0],
                                                  cached.nr_beam, sizeof cached.nr_beam);
                }
                if (!strcmp(cached.nr_ports, "-")) {
                    fetch_signal_raw_field("nr_rrc_full&scope=rrc_reconfiguration",
                                           nr_port_keys,
                                           sizeof nr_port_keys / sizeof nr_port_keys[0],
                                           cached.nr_ports, sizeof cached.nr_ports);
                }
                if (!strcmp(cached.nr_beam, "-")) {
                    fetch_signal_raw_field("nr_rrc_full&scope=rrc_reconfiguration",
                                           nr_ssb_keys,
                                           sizeof nr_ssb_keys / sizeof nr_ssb_keys[0],
                                           cached.nr_beam, sizeof cached.nr_beam);
                }
                if (!signal_value_present(cached.nr_vendor))
                    (void)signal_detect_vendor_from_text(data, cached.nr_vendor, sizeof cached.nr_vendor);
            }
        }
        if (json_get(json, "nr_nas", slot, sizeof slot)) signal_slot_label(slot, cached.nr_nas, sizeof cached.nr_nas);
        signal_bundle_apply_metrics(&cached);
        if (!signal_value_present(cached.nr_vendor)) {
            if (!fetch_signal_raw_vendor("lte_rrc_full&scope=rrc_system_information",
                                         cached.nr_vendor, sizeof cached.nr_vendor) &&
                !fetch_signal_raw_vendor("lte_rrc_full&scope=rrc_capability_enquiry",
                                         cached.nr_vendor, sizeof cached.nr_vendor))
                (void)fetch_signal_raw_vendor("nr_rrc_full&scope=rrc_capability_enquiry",
                                              cached.nr_vendor, sizeof cached.nr_vendor);
        }
        cached_valid = 1;
    }
    if (out) *out = cached;
    return cached_valid;
}

static pthread_mutex_t g_signal_async_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_signal_async_thread;
static int g_signal_async_started;
static int g_signal_async_valid;
static uint32_t g_signal_async_at;
static struct signal_bundle g_signal_async_bundle;

static int signal_async_snapshot(struct signal_bundle *out)
{
    int ok;
    uint32_t max_age;

    if (!out)
        return 0;
    pthread_mutex_lock(&g_signal_async_lock);
    ok = g_signal_async_valid;
    max_age = (uint32_t)((g_refresh_ms > 0 ? g_refresh_ms : 1000) * 2 + 250);
    if (ok && g_signal_async_at &&
        (uint32_t)(millis() - g_signal_async_at) > max_age)
        ok = 0;
    if (ok)
        *out = g_signal_async_bundle;
    pthread_mutex_unlock(&g_signal_async_lock);
    return ok;
}

static void signal_async_publish(const struct signal_bundle *src, int valid)
{
    pthread_mutex_lock(&g_signal_async_lock);
    if (src && valid) {
        g_signal_async_bundle = *src;
        g_signal_async_valid = 1;
        g_signal_async_at = millis();
    } else {
        signal_bundle_reset(&g_signal_async_bundle);
        g_signal_async_valid = 0;
        g_signal_async_at = 0;
    }
    pthread_mutex_unlock(&g_signal_async_lock);
}

static void *signal_async_worker(void *arg)
{
    uint32_t next_at = 0;
    int was_enabled = 0;
    int last_wait_ms = 0;

    (void)arg;
    signal_async_publish(NULL, 0);
    while (g_run) {
        int enabled = signal_live_enabled();
        int wait_ms = g_refresh_ms > 0 ? g_refresh_ms : 1000;
        uint32_t now = millis();

        if (!enabled) {
            if (was_enabled)
                signal_async_publish(NULL, 0);
            was_enabled = 0;
            next_at = 0;
            usleep(100000);
            continue;
        }
        if (g_refresh_ms <= 0) {
            next_at = 0;
            usleep(100000);
            continue;
        }
        if (wait_ms != last_wait_ms) {
            next_at = 0;
            last_wait_ms = wait_ms;
        }

        was_enabled = 1;
        if (next_at == 0 || (int32_t)(now - next_at) >= 0) {
            struct signal_bundle tmp;
            int ok;

            signal_bundle_reset(&tmp);
            ok = fetch_signal_bundle(&tmp);
            if (ok)
                signal_async_publish(&tmp, 1);
            next_at = millis() + (uint32_t)wait_ms;
        }
        usleep(50000);
    }
    return NULL;
}

static void signal_async_start(void)
{
    if (g_signal_async_started)
        return;
    signal_bundle_reset(&g_signal_async_bundle);
    if (pthread_create(&g_signal_async_thread, NULL, signal_async_worker, NULL) == 0)
        g_signal_async_started = 1;
}

static void signal_async_stop(void)
{
    if (!g_signal_async_started)
        return;
    (void)pthread_join(g_signal_async_thread, NULL);
    g_signal_async_started = 0;
}

static int json_pick_int_string(const char *obj, const char *const *keys, size_t nkeys,
                                char *dst, size_t cap)
{
    const long miss = -2147483647L;

    if (!dst || cap == 0) return 0;
    for (size_t i = 0; i < nkeys; i++) {
        long v = json_get_int(obj, keys[i], miss);
        if (v != miss) {
            snprintf(dst, cap, "%ld", v);
            return 1;
        }
    }
    snprintf(dst, cap, "-");
    return 0;
}

static int json_pick_scalar_string(const char *obj, const char *const *keys, size_t nkeys,
                                   char *dst, size_t cap)
{
    char tmp[512];

    if (!dst || cap == 0) return 0;
    for (size_t i = 0; i < nkeys; i++) {
        if (json_get(obj, keys[i], tmp, sizeof tmp) && tmp[0]) {
            snprintf(dst, cap, "%s", tmp);
            return 1;
        }
    }
    return json_pick_int_string(obj, keys, nkeys, dst, cap);
}

static int fetch_signal_raw_field(const char *kind, const char *const *keys, size_t nkeys,
                                  char *dst, size_t cap)
{
    char cmd[256];
    char json[4096];
    char data[3600];
    char decoded[3200];
    FILE *fp;
    size_t n;
    int rc;

    if (!dst || cap == 0) return 0;
    snprintf(dst, cap, "-");
    if (!g_sig_read || !modem_api_available()) return 0;
    if (snprintf(cmd, sizeof cmd,
                 "/usr/bin/wget -T 1 -qO- 'http://127.0.0.1:9460/modem/latest?kind=%s' 2>/dev/null",
                 kind) >= (int)sizeof cmd)
        return 0;
    fp = popen(cmd, "r");
    if (!fp) return 0;
    n = fread(json, 1, sizeof(json) - 1, fp);
    rc = pclose(fp);
    if (rc != 0 || n == 0) return 0;
    json[n] = 0;
    if (!strncmp(json, "null", 4)) return 0;
    if (!json_get(json, "data", data, sizeof data)) return 0;
    if (json_get(data, "decoded", decoded, sizeof decoded) &&
        json_pick_scalar_string(decoded, keys, nkeys, dst, cap))
        return 1;
    return json_pick_scalar_string(data, keys, nkeys, dst, cap);
}

static int json_scan_last_scalar_string(const char *json, const char *const *keys, size_t nkeys,
                                        char *dst, size_t cap)
{
    char needle[128];

    if (!json || !dst || cap == 0) return 0;
    for (size_t i = 0; i < nkeys; i++) {
        const char *p = json;
        char last[256] = "";
        int found = 0;

        if (snprintf(needle, sizeof needle, "\"%s\":", keys[i]) >= (int)sizeof needle)
            continue;
        while ((p = strstr(p, needle)) != NULL) {
            const char *v = p + strlen(needle);
            char tmp[256];
            size_t o = 0;

            while (*v == ' ' || *v == '\t' || *v == '\r' || *v == '\n')
                v++;
            if (*v == '"') {
                v++;
                while (*v && o + 1 < sizeof tmp) {
                    if (*v == '\\' && v[1]) {
                        v++;
                        tmp[o++] = *v++;
                        continue;
                    }
                    if (*v == '"')
                        break;
                    tmp[o++] = *v++;
                }
            } else {
                while (*v && *v != ',' && *v != '}' && *v != ']' &&
                       *v != ' ' && *v != '\t' && *v != '\r' && *v != '\n' &&
                       o + 1 < sizeof tmp)
                    tmp[o++] = *v++;
            }
            tmp[o] = 0;
            if (tmp[0] && strcmp(tmp, "null") != 0) {
                snprintf(last, sizeof last, "%s", tmp);
                found = 1;
            }
            p += strlen(needle);
        }
        if (found) {
            snprintf(dst, cap, "%s", last);
            return 1;
        }
    }
    return 0;
}

static int fetch_signal_recent_raw_field(const char *kind, const char *const *keys, size_t nkeys,
                                         char *dst, size_t cap)
{
    char cmd[256];
    static char json[65536];
    FILE *fp;
    size_t n;
    int rc;

    if (!dst || cap == 0) return 0;
    if (!g_sig_read || !modem_api_available()) return 0;
    if (snprintf(cmd, sizeof cmd,
                 "/usr/bin/wget -T 1 -qO- 'http://127.0.0.1:9460/modem/recent?kind=%s&limit=96' 2>/dev/null",
                 kind) >= (int)sizeof cmd)
        return 0;
    fp = popen(cmd, "r");
    if (!fp) return 0;
    n = fread(json, 1, sizeof(json) - 1, fp);
    rc = pclose(fp);
    if (rc != 0 || n == 0) return 0;
    json[n] = 0;
    return json_scan_last_scalar_string(json, keys, nkeys, dst, cap);
}

static int fetch_signal_raw_vendor(const char *kind, char *dst, size_t cap)
{
    char cmd[256];
    char json[4096];
    char data[3600];
    char decoded[3200];
    FILE *fp;
    size_t n;
    int rc;

    if (!dst || cap == 0 || !g_sig_read || !modem_api_available())
        return 0;
    if (snprintf(cmd, sizeof cmd,
                 "/usr/bin/wget -T 1 -qO- 'http://127.0.0.1:9460/modem/latest?kind=%s' 2>/dev/null",
                 kind) >= (int)sizeof cmd)
        return 0;
    fp = popen(cmd, "r");
    if (!fp)
        return 0;
    n = fread(json, 1, sizeof(json) - 1, fp);
    rc = pclose(fp);
    if (rc != 0 || n == 0)
        return 0;
    json[n] = 0;
    if (!strncmp(json, "null", 4))
        return 0;
    if (!json_get(json, "data", data, sizeof data))
        return 0;
    if (json_get(data, "decoded", decoded, sizeof decoded) &&
        signal_detect_vendor_from_text(decoded, dst, cap))
        return 1;
    return signal_detect_vendor_from_text(data, dst, cap);
}

/* 06-system.html: the 高级设置 card (opens the signal settings dialog) and 02-functions.html: the 信令读取 tile (the
 * decoded signalling cache, cell.html); neither on plain OpenWrt (SIG_SETTINGS) */
static const char *sig_settings_card_html(const char *state)
{
    static char buf[256];
    if (!SIG_SETTINGS) return "";
    snprintf(buf, sizeof buf, "<a href=\"act:openmodal:sig\" class=\"card lockcard\">"
             "<div class=\"title\">高级设置</div><div class=\"sec\">%s</div></a>", state);
    return buf;
}

static const char *sig_function_tile_html(void)
{
    if (!SIG_SETTINGS) return "";
    return "<a href=\"act:sub:cell.html\" class=\"func-tile ft-signal\">"
           "<span class=\"func-ic\" id=\"fic-cell\"></span><span class=\"func-go\">&gt;</span>"
           "<span class=\"func-name\">信令读取</span><span class=\"func-desc\">查看机内解析缓存</span></a>";
}

static void signal_settings_summary(char *dst, size_t cap)
{
    if (!dst || cap == 0) return;
    snprintf(dst, cap, "读取 %s · 解析 %s",
             g_sig_read ? "已开启" : "已关闭",
             g_sig_parse ? "已开启" : "已关闭");
}
/* escape &,<,> for safe litehtml parsing of arbitrary SMS text */
static void html_esc(char *dst, size_t cap, const char *src)
{
    size_t o = 0;
    for (const char *s = src; *s && o + 7 < cap; s++) {
        const char *r = NULL;
        if      (*s == '&') r = "&amp;";
        else if (*s == '<') r = "&lt;";
        else if (*s == '>') r = "&gt;";
        if (r) { size_t L = strlen(r); memcpy(dst + o, r, L); o += L; }
        else dst[o++] = *s;
    }
    dst[o] = 0;
}

/* One character of UTF-8 text as a string of its own; the bytes it took (never past the end of s).  A byte that is no
 * UTF-8 (a network's name can hold any) is a "?". */
static int utf8_char(const char *s, char one[5])
{
    const unsigned char *u = (const unsigned char *)s;
    int len = *u >= 0xF0 ? 4 : *u >= 0xE0 ? 3 : *u >= 0xC0 ? 2 : 1;
    if (*u >= 0x80 && *u < 0xC0) len = 0;
    for (int k = 1; k < len; k++) if ((u[k] & 0xC0) != 0x80) { len = 0; break; }
    if (!len) { one[0] = '?'; one[1] = 0; return 1; }
    memcpy(one, s, (size_t)len);
    one[len] = 0;
    return len;
}

/* src as page text in lines cut by their width in px, since a name, a password or a line of Chinese gives litehtml no
 * space to break at: w1 px for the first line, w2 for the others, `lines` at most, joined with <br>.  What does not fit
 * goes from the end, or with WRAP_TAIL from the start (a field shows where one types), and a "…" stands for it.
 * WRAP_FLAT: line ends, tabs and runs of spaces are one space (the line of a message in the list).  A long text is read
 * only as far as it is shown.  (WRAP_* and the declaration are with the speed test's page above.) */
static void html_wrap(char *dst, size_t cap, const char *src, int px, int w1, int w2, int lines, int how)
{
    static struct { char c[5]; short w; } g[260];
    const int most = (int)(sizeof g / sizeof g[0]), room = w1 + (lines - 1) * w2, dots = html_view_text_width_px("…", px);
    int n = 0, from = 0, total = 0, line = 1, w = 0;
    size_t o = 0;

    while (*src && n < most && ((how & WRAP_TAIL) || total <= room)) {
        if ((how & WRAP_FLAT) && strchr(" \t\r\n", *src)) {
            src++;
            if (!n || g[n - 1].c[0] == ' ') continue;
            g[n].c[0] = ' '; g[n].c[1] = 0;
        } else src += utf8_char(src, g[n].c);
        g[n].w = (short)html_view_text_width_px(g[n].c, px);
        total += g[n++].w;
    }
    dst[0] = 0;
    if (how & WRAP_TAIL)
        for (;; from++) {                          /* the longest end of it that fits */
            int l = 1;
            w = from ? dots : 0;
            for (int i = from; i < n; i++) {
                if (w && w + g[i].w > (l == 1 ? w1 : w2)) { l++; w = 0; }
                w += g[i].w;
            }
            if (l <= lines || from >= n) break;
        }
    w = 0;
    if (from) { o += (size_t)snprintf(dst, cap, "…"); w = dots; }
    for (int i = from; i < n && o + 16 < cap; i++) {
        int lim = line == 1 ? w1 : w2, cut = 0;
        if (line == lines && !(how & WRAP_TAIL)) {   /* the last line: the "…" has to fit where the rest does not */
            int rest = *src ? lim + 1 : 0;
            for (int k = i; k < n && w + rest <= lim; k++) rest += g[k].w;
            cut = w + rest > lim && w + g[i].w + dots > lim;
        }
        if (cut) { snprintf(dst + o, cap - o, "…"); return; }
        if (w && w + g[i].w > lim) { o += (size_t)snprintf(dst + o, cap - o, "<br>"); line++; w = 0; }
        html_esc(dst + o, cap - o, g[i].c);
        o += strlen(dst + o);
        w += g[i].w;
    }
}

/* SMS bodies are text nodes too, but keep their line breaks: each line end (CR LF, LF or a bare CR, as messages
 * come) is one <br>, so no CR reaches the page; a run of more than 20 characters without a space (a link, a code)
 * gets a break chance (<wbr>) every 20, so the view wraps it instead of cutting it at its right edge. */
static void html_esc_breaks(char *dst, size_t cap, const char *src)
{
    size_t o = 0;
    int run = 0;
    for (const char *s = src; *s && o + 12 < cap; s++) {
        const char *r = NULL;
        unsigned char c = (unsigned char)*s;
        if (c == '\r' && s[1] == '\n') s++;   /* CR LF: one line end */
        if      (c == '&')  r = "&amp;";
        else if (c == '<')  r = "&lt;";
        else if (c == '>')  r = "&gt;";
        else if (c == '\n' || c == '\r') r = "<br>";
        if (c == '\n' || c == '\r' || c == ' ' || c == '\t' || c >= 0x80) run = 0;   /* CJK wraps anywhere already */
        else if (++run > 20) { memcpy(dst + o, "<wbr>", 5); o += 5; run = 1; }
        if (r) { size_t L = strlen(r); memcpy(dst + o, r, L); o += L; }
        else dst[o++] = *s;
    }
    dst[o] = 0;
}

/* Copy at most maxb bytes of UTF-8 without splitting a multibyte char; stop at
 * a newline. Sets *cut if the source was longer, so the caller can add ellipsis. */
static void utf8_trunc(char *dst, size_t cap, const char *src, int maxb, int *cut)
{
    int o = 0; *cut = 0;
    const unsigned char *s = (const unsigned char *)src;
    while (*s) {
        if (*s == '\n' || *s == '\r') { *cut = 1; break; }
        int len = (*s >= 0xF0) ? 4 : (*s >= 0xE0) ? 3 : (*s >= 0xC0) ? 2 : 1;
        if (o + len > maxb || (size_t)(o + len) >= cap) { *cut = 1; break; }
        for (int k = 0; k < len && *s; k++) dst[o++] = (char)*s++;
    }
    dst[o] = 0;
}

static void signal_ui_compact(char *dst, size_t cap, const char *src)
{
    int cut = 0;

    if (!dst || cap == 0) return;
    if (!src || !src[0]) {
        snprintf(dst, cap, "-");
        return;
    }

    if (strstr(src, "rrc_reconfiguration_complete") || strstr(src, "RRCReconfigurationComplete"))
        snprintf(dst, cap, "RRC重配完成");
    else if (strstr(src, "rrc_reconfiguration") || strstr(src, "RRCReconfiguration"))
        snprintf(dst, cap, "RRC重配");
    else if (strstr(src, "rrc_setup_complete") || strstr(src, "RRCSetupComplete"))
        snprintf(dst, cap, "RRC建立完成");
    else if (strstr(src, "rrc_setup") || strstr(src, "RRCSetup"))
        snprintf(dst, cap, "RRC建立");
    else if (strstr(src, "ueCapabilityEnquiry") || strstr(src, "rrc_capability_enquiry"))
        snprintf(dst, cap, "UE能力查询");
    else if (strstr(src, "ueCapabilityInformation") || strstr(src, "rrc_capability_information"))
        snprintf(dst, cap, "UE能力上报");
    else if (strstr(src, "SystemInformation") || strstr(src, "rrc_system_information"))
        snprintf(dst, cap, "系统信息");
    else if (strstr(src, "MasterInformationBlock") || strstr(src, "rrc_mib"))
        snprintf(dst, cap, "MIB");
    else if (strstr(src, "securityModeCommand"))
        snprintf(dst, cap, "安全模式命令");
    else if (strstr(src, "securityModeComplete"))
        snprintf(dst, cap, "安全模式完成");
    else if (strstr(src, "registration_accept"))
        snprintf(dst, cap, "注册接受");
    else if (strstr(src, "registration_request"))
        snprintf(dst, cap, "注册请求");
    else if (strstr(src, "service_request"))
        snprintf(dst, cap, "业务请求");
    else {
        utf8_trunc(dst, cap, src, 18, &cut);
        if (cut && strlen(dst) + 3 < cap)
            strcat(dst, "...");
    }
}

static void signal_bler_compact(char *dst, size_t cap, const char *src)
{
    char *endp = NULL;
    double v;

    if (!dst || cap == 0) return;
    if (!src || !src[0]) {
        snprintf(dst, cap, "-");
        return;
    }
    v = strtod(src, &endp);
    if (endp && endp != src && *endp == '\0') {
        snprintf(dst, cap, "%.1f%%", v);
        return;
    }
    signal_ui_compact(dst, cap, src);
}

/* Second-level SMS detail dialog (number + date + full text), overlaid dimmed. */
static const char *sms_modal_html(void)
{
    static char out[DEVUI_SMS_TEXT_MAX * 6 + 1536];
    static char esc[DEVUI_SMS_TEXT_MAX * 6];
    html_esc_breaks(esc, sizeof esc, g_sms_text);
    snprintf(out, sizeof out,
        "<!DOCTYPE html><html><head><meta charset='UTF-8'><link rel='stylesheet' href='style.css'></head>"
        "<body class='mo'><div class='modal %s'>"
        "<div class='mtitle'>%s</div>"
        "<div class='smsmdate'>%s</div>"
        "<div id='smsview' class='smsmview'><div id='smsbody' class='smsmbody' style='top:-%dpx'>%s</div></div>"
        "<div class='mbtns'>%s</div>"
        "</div></body></html>",
        theme_body_class(), g_sms_num, g_sms_date, g_sms_scroll, esc,
#ifdef DEVUI_PLAIN_OPENWRT
        g_sms_del_armed == g_sms_open
            ? "<a href='act:smsreply' class='mbtn2 sec'>回复</a><a href='act:smsdel' class='mbtn2 warn'>确认</a><a href='act:smsclose' class='mbtn2 prim'>关闭</a>"
            : "<a href='act:smsreply' class='mbtn2 sec'>回复</a><a href='act:smsdel' class='mbtn2 sec'>删除</a><a href='act:smsclose' class='mbtn2 prim'>关闭</a>"
#else
        "<a href='act:smsclose' class='mbtn2 prim mfull'>关闭</a>"
#endif
        );
    return out;
}

/* Build the second-level band-lock dialog (overlaid on the dimmed page). */
/* act:openmodal:<r> -> the dialog: sa 1, nsa 2, lte (anything else) 3, sig 4 (none on plain OpenWrt) */
static int modal_for(const char *r)
{
    if (!strcmp(r, "sig")) return SIG_SETTINGS ? 4 : 0;
    return !strcmp(r, "sa") ? 1 : !strcmp(r, "nsa") ? 2 : 3;
}

static const char *modal_html(void)
{
    static char out[3200];
    const char *uni, *sel, *pfx, *title, *act;
    if (g_modal == 4) {
        snprintf(out, sizeof out,
            "<!DOCTYPE html><html><head><meta charset='UTF-8'><link rel='stylesheet' href='style.css'></head>"
            "<body class='mo'><div class='modal %s'>"
            "<div class='mtitle'>高级设置</div>"
            "<a href='act:sigread' class='row'><span class='lab'>读取信令<span class='st'>控制 ML1 / 原始信令读取，影响 TA / Ports / Beam</span></span>"
            "<span class='ctrl'><span class='sw %s'><span class='kn'></span></span></span></a>"
            "<a href='act:sigparse' class='row'><span class='lab'>解析信令<span class='st'>控制 LTE / NR RRC / NAS 解析，并决定第二页是否显示</span></span>"
            "<span class='ctrl'><span class='sw %s'><span class='kn'></span></span></span></a>"
            "<div class='sec'>开启解析后才显示第二页。读取关闭时，TA / Ports / SSB Index 会显示为空。</div>"
            "<div class='mbtns'><a href='act:closemodal' class='mbtn2 prim mfull'>关闭</a></div>"
            "</div></body></html>",
            theme_body_class(),
            g_sig_read ? "on" : "off",
            g_sig_parse ? "on" : "off");
        return out;
    }
    if (g_modal == 1)      { uni = g_uni_sa;  sel = g_sel_sa;  pfx = "n"; act = "bsa";  title = "5G SA 锁频"; }
    else if (g_modal == 2) { uni = g_uni_nsa; sel = g_sel_nsa; pfx = "n"; act = "bnsa"; title = "5G NSA 锁频"; }
    else                   { uni = g_uni_lte; sel = g_sel_lte; pfx = "B"; act = "blte"; title = "4G 锁频"; }
    char chips[2200];
    build_chips_cls(chips, sizeof chips, uni, sel, act, pfx, "bchip-on", "bchip");
    snprintf(out, sizeof out,
        "<!DOCTYPE html><html><head><meta charset='UTF-8'><link rel='stylesheet' href='style.css'></head>"
        "<body class='mo'><div class='modal %s'>"
        "<div class='mtitle'>%s</div><div class='mbands'>%s</div>"
        "<div class='mbtns'>"
        "<a href='act:mall' class='mbtn2'>全选/全不选</a>"
        "<a href='act:minv' class='mbtn2'>反选</a>"
        "<a href='act:mapply' class='mbtn2 prim'>应用</a></div>"
        "</div></body></html>",
        theme_body_class(), title, chips);
    return out;
}

static int fetch_lte_ta(int *ta_out)
{
    static uint32_t cached_at;
    static uint32_t enable_req_at;
    static int cached_valid;
    static int cached_ta = -1;
    char json[2048];
    char data[1800];
    char cmd[192];
    uint32_t now = millis();
    FILE *fp;
    size_t n;
    int rc;
    int fresh_ta = -1;

    if (ta_out) *ta_out = -1;
    if (!g_sig_read || !modem_api_available()) return 0;
    if (cached_ta < 0) {
        char cached_text[24];
        if (signal_cache_get("ta", cached_text, sizeof cached_text)) {
            char *endp = NULL;
            long v = strtol(cached_text, &endp, 10);

            if (endp && *endp == '\0' && v >= 0 && v <= 4096) {
                cached_ta = (int)v;
                cached_valid = 1;
            }
        }
    }
    if (cached_at && (uint32_t)(now - cached_at) < 900) {
        if (cached_valid && ta_out) *ta_out = cached_ta;
        return cached_valid;
    }

    cached_at = now;
    cached_valid = cached_ta >= 0;
    fp = popen("/usr/bin/wget -T 1 -qO- 'http://127.0.0.1:9460/modem/latest?kind=lte_ml1_raw' 2>/dev/null", "r");
    if (fp) {
        n = fread(json, 1, sizeof(json) - 1, fp);
        rc = pclose(fp);
        if (rc == 0 && n > 0) {
            json[n] = 0;
            if (!strncmp(json, "null", 4)) {
                if ((uint32_t)(now - enable_req_at) >= 5000 &&
                    snprintf(cmd, sizeof cmd,
                            "/usr/bin/wget -qO- --post-data='' 'http://127.0.0.1:9460/modem/control?ml1_raw=1&active=1' >/dev/null 2>&1")
                        < (int)sizeof cmd) {
                    (void)system(cmd);
                    enable_req_at = now;
                }
            } else if (json_get(json, "data", data, sizeof data)) {
                fresh_ta = (int)json_get_int(data, "ta", -1);
            }
        }
    }
    if (fresh_ta < 0) {
        fp = popen("/usr/bin/wget -T 1 -qO- 'http://127.0.0.1:9460/modem/recent?kind=lte_ml1_raw&log_origin=direct&limit=64' 2>/dev/null", "r");
        if (fp) {
            n = fread(json, 1, sizeof(json) - 1, fp);
            rc = pclose(fp);
            if (rc == 0 && n > 0) {
                const char *p;
                json[n] = 0;
                p = json;
                while ((p = strstr(p, "\"ta\":")) != NULL) {
                    char *endp = NULL;
                    long v = strtol(p + 5, &endp, 10);

                    if (endp && endp != p + 5 && v >= 0 && v <= 4096)
                        fresh_ta = (int)v;
                    p = endp && endp > p ? endp : p + 5;
                }
            }
        }
    }
    if (fresh_ta >= 0) {
        char ta_text[24];

        cached_ta = fresh_ta;
        cached_valid = 1;
        snprintf(ta_text, sizeof ta_text, "%d", fresh_ta);
        signal_cache_put("ta", ta_text);
    }
    if (cached_ta < 0) return 0;

    cached_valid = 1;
    if (ta_out) *ta_out = cached_ta;
    return 1;
}

static double nr_ta_unit_m(const devui_data_t *d, const struct signal_bundle *sig)
{
    long arfcn = d ? d->nr_channel : 0;

    if (sig && signal_value_present(sig->cell_key)) {
        const char *p = strrchr(sig->cell_key, ':');
        if (p && p[1]) {
            char *endp = NULL;
            long v = strtol(p + 1, &endp, 10);
            if (endp && endp != p + 1 && v > 0) arfcn = v;
        }
    }
    if (arfcn >= 499200 && arfcn <= 537999) return 39.06; /* n41, 30 kHz */
    if (arfcn >= 620000 && arfcn <= 653333) return 39.06; /* n78, 30 kHz */
    if (arfcn >= 693334 && arfcn <= 733333) return 39.06; /* n79, 30 kHz */
    if (d && (strstr(d->nr_band, "n41") || strstr(d->nr_band, "n77") ||
              strstr(d->nr_band, "n78") || strstr(d->nr_band, "n79")))
        return 39.06;
    return 78.12;
}

static double ta_unit_m_for_signal(const devui_data_t *d, const struct signal_bundle *sig, int ta)
{
    if (sig && signal_value_present(sig->nr_ta)) {
        char *endp = NULL;
        long nr_ta = strtol(sig->nr_ta, &endp, 10);
        if (endp && endp != sig->nr_ta && nr_ta == ta)
            return nr_ta_unit_m(d, sig);
    }
    return 78.12; /* LTE / 15 kHz */
}

static void fmt_ta_distance(char *dst, size_t cap, int ta, double unit_m)
{
    double meters;

    if (!dst || cap == 0) return;
    if (ta < 0) { snprintf(dst, cap, "-"); return; }
    if (unit_m <= 0.0) unit_m = 78.12;
    meters = (double)ta * unit_m;
    if (meters >= 1000.0) snprintf(dst, cap, "约 %.1f km", meters / 1000.0);
    else                  snprintf(dst, cap, "约 %.0f m", meters);
}

static int signal_neighbor_count(const struct signal_neighbor_metric *list, int n)
{
    int count = 0;

    if (!list || n <= 0) return 0;
    for (int i = 0; i < n; i++)
        if (list[i].valid)
            count++;
    return count;
}

static const char *signal_rsrp_class(const char *rsrp)
{
    double v;

    if (!signal_value_present(rsrp)) return "q-off";
    v = atof(rsrp);
    if (v >= -85.0) return "q-good";
    if (v >= -105.0) return "q-mid";
    return "q-bad";
}

static const char *signal_rsrq_class(const char *rsrq)
{
    double v;

    if (!signal_value_present(rsrq)) return "q-off";
    v = atof(rsrq);
    if (v >= -10.0) return "q-good";
    if (v >= -15.0) return "q-mid";
    return "q-bad";
}

static int signal_neighbor_row(char *buf, int o, int cap,
                               const struct signal_neighbor_metric *n)
{
    char pci[32], band[48], rsrp[32], rsrq[32];

    if (!buf || cap <= 0 || o >= cap || !n || !n->valid)
        return o;
    html_esc(pci, sizeof pci, signal_carrier_val(n->pci));
    html_esc(band, sizeof band, signal_carrier_val(n->band));
    html_esc(rsrp, sizeof rsrp, signal_carrier_val(n->rsrp));
    html_esc(rsrq, sizeof rsrq, signal_carrier_val(n->rsrq));
    return o + snprintf(buf + o, cap - o,
                        "<div class='nrow'><span>%s</span><span>%s</span>"
                        "<span class='%s'>%s</span><span class='%s'>%s</span></div>",
                        pci, band, signal_rsrp_class(n->rsrp), rsrp,
                        signal_rsrq_class(n->rsrq), rsrq);
}

static int signal_neighbor_section(char *buf, int o, int cap, const char *title,
                                   const struct signal_neighbor_metric *list, int n)
{
    int count = signal_neighbor_count(list, n);

    if (!count || !buf || cap <= 0 || o >= cap)
        return o;
    o += snprintf(buf + o, cap - o,
                  "<div class='nsec'>%s <span>%d</span></div>"
                  "<div class='nhead'><span>PCI</span><span>频段</span><span>RSRP</span><span>RSRQ</span></div>",
                  title, count);
    for (int i = 0; i < n; i++)
        o = signal_neighbor_row(buf, o, cap, &list[i]);
    return o;
}

/* Set when neighbors come from /state.neighbor (public datad) instead of the
 * private /modem/signal-metrics feed. */
static const char *g_neighbor_src;
static char g_neighbor_wait[96];

static const char *neighbor_status_text(const char *status)
{
    static const struct { const char *k, *v; } map[] = {
        { "disabled", "未开启" }, { "starting", "启动中" }, { "stopping", "停止中" },
        { "collecting", "采集中" }, { "ready", "就绪" }, { "empty", "暂无邻区" },
        { "stale", "数据过期" }, { "blocked", "诊断口被占用" },
        { "dependency_missing", "采集器缺失" }, { "error", "出错" },
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (!strcmp(status, map[i].k)) return map[i].v;
    return status[0] ? status : "-";
}

static void signal_bundle_neighbors_from_state(struct signal_bundle *b, const devui_data_t *d)
{
    b->lte_neighbor_n = b->nr_neighbor_n = 0;
    for (int i = 0; i < d->neighbor_n; i++) {
        const devui_neighbor_t *c = &d->neighbor[i];
        int is_nr = !strcmp(c->rat, "NR");
        struct signal_neighbor_metric *m;

        if (is_nr ? b->nr_neighbor_n >= SIGNAL_MAX_NEIGHBORS
                  : b->lte_neighbor_n >= SIGNAL_MAX_NEIGHBORS)
            continue;
        m = is_nr ? &b->nr_neighbors[b->nr_neighbor_n++] : &b->lte_neighbors[b->lte_neighbor_n++];
        signal_neighbor_metric_reset(m);
        snprintf(m->pci, sizeof m->pci, "%d", c->pci);
        if (c->has_arfcn) snprintf(m->arfcn, sizeof m->arfcn, "%ld", c->arfcn);
        if (c->has_band) snprintf(m->band, sizeof m->band, "%s%d", is_nr ? "n" : "B", c->band);
        else if (is_nr) signal_nr_band_from_nrarfcn(m->arfcn, m->band, sizeof m->band);
        else signal_lte_band_from_earfcn(m->arfcn, m->band, sizeof m->band);
        if (c->has_rsrp) snprintf(m->rsrp, sizeof m->rsrp, "%d", c->rsrp);
        if (c->has_rsrq) snprintf(m->rsrq, sizeof m->rsrq, "%d", c->rsrq);
        m->valid = 1;
    }
    g_neighbor_src = d->neighbor_enabled == 1 ? "诊断采集" : "厂商扫描";
    if (d->neighbor_enabled == 1)
        snprintf(g_neighbor_wait, sizeof g_neighbor_wait, "邻区采集：%s。",
                 neighbor_status_text(d->neighbor_status));
    else
        snprintf(g_neighbor_wait, sizeof g_neighbor_wait,
                 "暂无 4G 邻区；开启“读取信令”可采集 5G 邻区。");
}

static const char *signal_neighbor_empty_text(void)
{
    if (g_neighbor_src) return g_neighbor_wait;
    return "等待 LTE / NR ML1 邻区测量。";
}

static const char *signal_neighbors_html(const struct signal_bundle *sig)
{
    static char buf[7000];
    int nr_count = sig ? signal_neighbor_count(sig->nr_neighbors, sig->nr_neighbor_n) : 0;
    int lte_count = sig ? signal_neighbor_count(sig->lte_neighbors, sig->lte_neighbor_n) : 0;
    int total = nr_count + lte_count;
    const char *source = !g_sig_parse ? "" : g_neighbor_src ? g_neighbor_src : "信令解析";
    int o = 0;

#ifndef DEVUI_PLAIN_OPENWRT   /* there the list comes from the modem service whenever it has one */
    if (!g_sig_parse) {
        buf[0] = 0;
        return buf;
    }
#endif

    if (!g_neighbor_open) {
        if (source[0])
            snprintf(buf, sizeof buf,
                     "<a href='act:neighbors' class='card neigh-toggle'>"
                     "<span class='title'>邻小区</span><span class='r muted'>%s · %d 个 · 点击展开</span>"
                     "</a>",
                     source, total);
        else
            snprintf(buf, sizeof buf,
                     "<a href='act:neighbors' class='card neigh-toggle'>"
                     "<span class='title'>邻小区</span><span class='r muted'>%d 个 · 点击展开</span>"
                     "</a>",
                     total);
        return buf;
    }

    if (source[0])
        o += snprintf(buf + o, sizeof buf - o,
                      "<div class='card neigh-card'>"
                      "<div class='title'>邻小区 <span class='muted nsrc'>%s</span>"
                      "<a href='act:neighbors' class='rev r'>收起</a></div>",
                      source);
    else
        o += snprintf(buf + o, sizeof buf - o,
                      "<div class='card neigh-card'>"
                      "<div class='title'>邻小区 <a href='act:neighbors' class='rev r'>收起</a></div>");
    if (total <= 0) {
        o += snprintf(buf + o, sizeof buf - o,
                      "<div class='sec'>%s</div>",
                      signal_neighbor_empty_text());
    } else {
        o = signal_neighbor_section(buf, o, sizeof buf, "NR", sig->nr_neighbors, sig->nr_neighbor_n);
        o = signal_neighbor_section(buf, o, sizeof buf, "LTE", sig->lte_neighbors, sig->lte_neighbor_n);
    }
    snprintf(buf + o, sizeof buf - o, "</div>");
    return buf;
}

/* Fill a kv table from the current device state. Buffers are static. */
#ifdef DEVUI_PLAIN_OPENWRT
/* Days until the traffic count starts again: the next date (after today) with that day of the month, as u60pro-celld
 * counts it - a month without that day has none.  0: unknown (no such day, or the clock is not set yet). */
static int days_to_reset(time_t now, int day)
{
    struct tm b;
    localtime_r(&now, &b);
    if (day < 1 || day > 31 || b.tm_year < 125) return 0;
    for (int n = 1; n <= 62; n++) {
        struct tm t = b;
        t.tm_mday += n; t.tm_hour = 12; t.tm_isdst = -1;
        if (mktime(&t) != (time_t)-1 && t.tm_mday == day) return n;
    }
    return 0;
}

/* wifiqr.html: the code, the network's name, and a button per network where there are several (a guest network has
 * its own as soon as the backend hands it over: share_add in data_ubus.c) */
static void wifi_qr_page(char *dst, size_t cap, const devui_data_t *d)
{
    int n = d->wifi_share_n, sel = g_qr_sel >= 0 && g_qr_sel < n ? g_qr_sel : 0, open, owe, small, two, o;
    const struct wifi_share *w = &d->wifi_share[sel];
    static qr_t q;
    char name[400];
    const char *says;

    g_qr_text[0] = 0;
    if (strcmp(g_subpage, "wifiqr.html")) return;
    if (!n || !d->wifi_on) {
        snprintf(dst, cap, "<div class='card qrmsg'>%s</div>", d->wifi_waking ? "Wi-Fi 正在恢复" : n ? "Wi-Fi 已关闭" : "没有可分享的 Wi-Fi");
        return;
    }
    owe = !strcmp(w->enc, "owe");
    open = wifi_enc_keyless(wifi_enc_norm(w->enc));
    if (!open && !w->key[0]) { snprintf(dst, cap, "<div class='card qrmsg'>还没有设置密码</div>"); return; }
    if (open || strlen(w->key) < sizeof w->key - 1) qr_wifi_text(g_qr_text, sizeof g_qr_text, w->ssid, w->key, open, w->hidden);
    if (!qr_encode(&q, g_qr_text)) {
        g_qr_text[0] = 0;
        o = snprintf(dst, cap, "<div class='card qrmsg'>密码太长，无法生成二维码</div>");
    } else o = snprintf(dst, cap, "<div id='wifi-qr' class='qrbox'></div>");
    small = html_view_text_width_px(w->ssid, 17) > 272;
    if (small) html_wrap(name, sizeof name, w->ssid, 14, 272, 272, 2, 0);
    else       html_esc(name, sizeof name, w->ssid);
    two = n > 1 && strstr(name, "<br>");      /* a name of two lines and the buttons */
    if (d->wifi_waking) says = "Wi-Fi 正在恢复";
    else if (!d->wifi_enabled) says = "Wi-Fi 正在启动";
    else if (open && !owe) says = "未加密，任何人都能连接";
    else if (two) says = "";        /* no room, and nothing to warn of */
    else if (owe) says = w->hidden ? "隐藏网络 · 免密码，已加密" : "免密码，已加密 · 相机扫码连接";
    else says = w->hidden ? "隐藏网络 · 相机扫码连接" : "相机扫码连接";
    /* what has to be said under a name of two lines is set closer: the page stays one screen */
    o += snprintf(dst + o, cap - (size_t)o, "<div class='card qrcap%s'><div class='qrname%s'>%s</div>",
                  two && says[0] ? " tight" : "", small ? " ln" : "", name);
    if (says[0]) o += snprintf(dst + o, cap - (size_t)o, "<div class='qrsub%s'>%s</div>", open && !owe ? " open" : "", says);
    if (n > 1) {
        o += snprintf(dst + o, cap - (size_t)o, "<div class='seg seg%d'>", n);
        for (int k = 0; k < n; k++)
            o += snprintf(dst + o, cap - (size_t)o, "<a href='act:wifiqr:%d' class='segc%s'>%s</a>", k, k == sel ? " seg-on" : "", d->wifi_share[k].band);
        o += snprintf(dst + o, cap - (size_t)o, "</div>");
    }
    snprintf(dst + o, cap - (size_t)o, "</div>");
}
#endif

static int build_kv(struct kv *t, const char *path)
{
    int is_cellinfo = path_is_signal_detail(path);
    int is_signalhome = path_is_signal_home(path);
    int is_charts = path && strstr(path, "charts.html") != NULL;
    g_phase++;

    static char s_time[8], s_bat[8], s_rsrp[12], s_rsrq[12], s_sinr[12], s_bw[12], s_date[40];
    static char s_siggauges[400];
    static char s_cellid[20], s_pci[12], s_clients[8], s_up[24], s_rxs[20], s_txs[20];
    static char s_rxb[16], s_txb[16], s_totb[16], s_cpu[8], s_mem[8], w_rsrp[6], w_rsrq[6], w_sinr[6], w_bw[6];
    static char s_oper[48], s_ssid[192], s_key[192], s_page[8], s_np[8], s_model[64], s_fw[80];
    static char s_qci[8], s_ambr[32], s_sbar[640], s_dots[320], s_ta[16], s_tadist[24];
    static char s_nrports[64], s_nrbeam[128], s_nrvendor[64], s_sigadvstate[64], s_sigrefresh[16], s_signalcards[10000], s_neighborcards[7000];
    static char s_last_lte_nas[128] = "-";
        static char s_last_nr_nas[128] = "-";
        static char s_last_nrports[64] = "-";
        static char s_last_nrbeam[128] = "-";
        static char s_last_nrvendor[64] = "-";
        static char s_carriers[9000], s_sigcards[9800], s_gen[8];

    static devui_data_t d;
    static struct signal_bundle sig;
    int ta = -1;
    if (!data_refresh(&d)) memset(&d, 0, sizeof d);
    if (dev_is_tf() && d.modem_n > 0) {
        /* traffic covers the 5G modem only; the WAN rate is all modems together */
        d.rx_speed = d.tx_speed = 0;
        for (int k = 0; k < d.modem_n; k++) {
            d.rx_speed += d.modem[k].rx_speed;
            d.tx_speed += d.modem[k].tx_speed;
        }
    }
    g_charging = d.charger_connect;
    snprintf(s_page, sizeof s_page, "%d", g_cur + 1);
    snprintf(s_np, sizeof s_np, "%d", g_npages);

    time_t now = time(NULL); struct tm tmv;
    local_tz_refresh(now);
    localtime_r(&now, &tmv);
    if (now != h_last) { hist_push(&d); h_last = now; }   /* sample once per second */
    snprintf(s_time, sizeof s_time, "%02d:%02d", tmv.tm_hour, tmv.tm_min);
    {
        static const char *const wd[7] = { "周日", "周一", "周二", "周三", "周四", "周五", "周六" };
        snprintf(s_date, sizeof s_date, "%d月%d日 %s", tmv.tm_mon + 1, tmv.tm_mday, wd[tmv.tm_wday % 7]);
    }
    {
        int nr = d.nr_rsrp != 0;
        g_dial.nr.rsrp = (float)d.nr_rsrp;
        g_dial.nr.rsrp_ok = d.nr_rsrp != 0;
        g_dial.nr.sinr_ok = signal_value_present(d.nr_snr);
        g_dial.nr.sinr = g_dial.nr.sinr_ok ? (float)atof(d.nr_snr) : 0.f;
        g_dial.lte.rsrp = (float)d.lte_rsrp;
        g_dial.lte.rsrp_ok = d.lte_rsrp != 0;
        g_dial.lte.sinr_ok = signal_value_present(d.lte_snr);
        g_dial.lte.sinr = g_dial.lte.sinr_ok ? (float)atof(d.lte_snr) : 0.f;
        g_dial.nr_serving = nr;
        g_dial.bat = clampi(d.bat_percent, 0, 100);
        g_dial.charging = d.charging == 1;   /* charge_status: 1 charging, 2 discharging, 3 idle, 4 full */
        g_dial.sig = signal_level(nr ? d.nr_rsrp : d.lte_rsrp);
        g_dial.wifi_on = g_w24 == 1 || g_w5 == 1 || g_w6 == 1;
        g_dial.nfc_on = d.nfc_switch != 0;
    }
    snprintf(s_sigrefresh, sizeof s_sigrefresh, "%02d:%02d:%02d",
             tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    snprintf(s_bat, sizeof s_bat, "%d", d.bat_percent);
    snprintf(s_rsrp, sizeof s_rsrp, "%d", d.nr_rsrp);
    snprintf(s_rsrq, sizeof s_rsrq, "%d", d.nr_rsrq);
    snprintf(s_sinr, sizeof s_sinr, "%s", d.nr_snr[0] ? d.nr_snr : "-");
    snprintf(s_bw, sizeof s_bw, "%s", d.nr_bw[0] ? d.nr_bw : "-");
    if (g_show_cellid) snprintf(s_cellid, sizeof s_cellid, "%ld", d.nr_cell_id);
    else               strcpy(s_cellid, "********");
    snprintf(s_pci, sizeof s_pci, "%d", d.nr_pci);
    snprintf(s_clients, sizeof s_clients, "%d", d.clients_total);
    fmt_uptime(s_up, sizeof s_up, d.uptime);
    fmt_speed_u(s_rxs, sizeof s_rxs, d.rx_speed, g_speed_bits);
    fmt_speed_u(s_txs, sizeof s_txs, d.tx_speed, g_speed_bits);
    fmt_bytes(s_rxb, sizeof s_rxb, d.rx_bytes);
    fmt_bytes(s_txb, sizeof s_txb, d.tx_bytes);
    fmt_bytes(s_totb, sizeof s_totb, d.rx_bytes + d.tx_bytes);   /* the home page: down and up together */
    snprintf(s_cpu, sizeof s_cpu, "%ld", d.cpu_temp);
    snprintf(s_mem, sizeof s_mem, "%ld", d.mem_used_pct);
    snprintf(s_oper, sizeof s_oper, "%s", d.operator_name[0] ? d.operator_name : "--");
    html_esc(s_ssid, sizeof s_ssid, d.wifi_ssid[0] ? d.wifi_ssid : "-");
    if (!d.wifi_key[0])
        snprintf(d.wifi_key, sizeof d.wifi_key, "%s", wifi_key_for(d.wifi_ssid));
    if (d.dps >= 0 && (int32_t)(millis() - g_dps_hold_until) >= 0) g_dps = d.dps;
    g_dial.dps_on = g_dps == 1;
    static char s_ssidw[700], s_keyw[900];   /* the same two for a cell of 176 px at 13 px, broken into lines */
    int keyless = wifi_enc_keyless(d.wifi_enc);
    html_wrap(s_ssidw, sizeof s_ssidw, d.wifi_ssid[0] ? d.wifi_ssid : "-", 13, 176, 176, 12, 0);
    s_keyw[0] = 0;
    if (keyless) strcpy(s_key, "无密码");
    else if (!d.wifi_key[0]) strcpy(s_key, "-");
    else if (g_show_key) {
        html_esc(s_key, sizeof s_key, d.wifi_key);
        html_wrap(s_keyw, sizeof s_keyw, d.wifi_key, 13, 176, 176, 12, 0);
    }
    else { int kn = (int)strlen(d.wifi_key); if (kn > 16) kn = 16; memset(s_key, '*', kn); s_key[kn] = 0; }
    if (!s_keyw[0]) snprintf(s_keyw, sizeof s_keyw, "%s", s_key);
    snprintf(s_model, sizeof s_model, "%s", d.model[0] ? d.model : "-");
    snprintf(s_fw, sizeof s_fw, "%s", d.fw[0] ? d.fw : "-");
    if (is_cellinfo && !g_sig_read) {
        snprintf(s_ta, sizeof s_ta, "已关闭");
        snprintf(s_tadist, sizeof s_tadist, "已关闭");
    } else if (is_cellinfo && fetch_lte_ta(&ta)) {
        snprintf(s_ta, sizeof s_ta, "%d", ta);
        fmt_ta_distance(s_tadist, sizeof s_tadist, ta, 78.12);
    } else if (is_cellinfo) {
        snprintf(s_ta, sizeof s_ta, "-");
        snprintf(s_tadist, sizeof s_tadist, "-");
    } else {
        snprintf(s_ta, sizeof s_ta, "-");
        snprintf(s_tadist, sizeof s_tadist, "-");
    }
    signal_settings_summary(s_sigadvstate, sizeof s_sigadvstate);
    snprintf(w_rsrp, sizeof w_rsrp, "%d", clampi((d.nr_rsrp + 120) * 2, 3, 100));
    snprintf(w_rsrq, sizeof w_rsrq, "%d", clampi((d.nr_rsrq + 20) * 100 / 17, 3, 100));
    snprintf(w_sinr, sizeof w_sinr, "%d", clampi((int)((atof(d.nr_snr) + 10) * 100 / 40), 3, 100));
    snprintf(w_bw, sizeof w_bw, "%d", clampi(atoi(d.nr_bw), 3, 100));

    /* qci / ambr (from modem qos): unified Mbps, e.g. 3000/200 Mbps */
    if (d.qci > 0) snprintf(s_qci, sizeof s_qci, "%d", d.qci);
    else           snprintf(s_qci, sizeof s_qci, "-");
    if (d.ambr_dl > 0.0 || d.ambr_ul > 0.0) {
        char dl[12], ul[12];
        if (d.ambr_dl > 0.0) snprintf(dl, sizeof dl, "%.0f", d.ambr_dl);
        else                 snprintf(dl, sizeof dl, "-");
        if (d.ambr_ul > 0.0) snprintf(ul, sizeof ul, "%.0f", d.ambr_ul);
        else                 snprintf(ul, sizeof ul, "-");
        snprintf(s_ambr, sizeof s_ambr, "%s/%s Mbps", dl, ul);
    } else {
        snprintf(s_ambr, sizeof s_ambr, "-");
    }

    /* ---- per-carrier display + generation badge ----
     * nrca group: idx,pci,?,band,arfcn,bw,?,rsrp,rsrq,sinr,rssi
     * lteca is seen in both legacy 5-field and newer 11-field variants.
     * Some firmwares expose LTE SCC signal details separately via ltecasig. */
    int is_endc = strstr(d.net_type, "ENDC") || strstr(d.net_type, "EN-DC");
    int is_nsa  = strstr(d.net_type, "NSA") != NULL;
    int is_sa   = strstr(d.net_type, "SA") && !is_nsa;
    int is_lte  = !is_nsa && !is_sa && (strstr(d.net_type, "LTE") || strstr(d.net_type, "4G"));
    int show_nr  = is_sa || is_nsa || is_endc;
    int show_lte = is_nsa || is_endc || is_lte;
    {
        /* gauges per leg on the air interface: SA -> NR, LTE -> LTE, NSA / EN-DC -> both */
        int g_nr = show_nr, g_lte = show_lte || !show_nr;
        const char *cls = g_nr && g_lte ? "gauge sm" : "gauge";
        int go = snprintf(s_siggauges, sizeof s_siggauges, "<div class='card gauges'>");
        if (g_nr)
            go += snprintf(s_siggauges + go, sizeof s_siggauges - go,
                           "<div id='gauge-nr-rsrp' class='%s'></div><div id='gauge-nr-sinr' class='%s'></div>", cls, cls);
        if (g_lte)
            go += snprintf(s_siggauges + go, sizeof s_siggauges - go,
                           "<div id='gauge-lte-rsrp' class='%s'></div><div id='gauge-lte-sinr' class='%s'></div>", cls, cls);
        snprintf(s_siggauges + go, sizeof s_siggauges - go, "</div>");
    }
    int show_nr_nas = is_sa;
    int lte_cc = 0, nr_show_cc = 0, nr_show_bw = 0, lte_show_cc = 0;   /* (the badge counts those standing by too) */
    char rp[12] = "-", pc[12] = "-", ac[16] = "-";
    const char *nr_band = d.nr_band[0] ? d.nr_band : d.band;

    signal_bundle_reset(&sig);
    if (signal_live_enabled() && (is_cellinfo || is_signalhome)) {
        if (!signal_async_snapshot(&sig)) {
            if (fetch_signal_bundle(&sig))
                signal_async_publish(&sig, 1);
        }
    }
    g_neighbor_src = NULL;
#ifdef DEVUI_PLAIN_OPENWRT
    /* the modem service's own neighbour list: shown when it has cells, with no collector to switch on */
    if (is_signalhome && d.neighbor_n > 0) {
        signal_bundle_neighbors_from_state(&sig, &d);
        g_neighbor_src = "";
    }
    snprintf(s_neighborcards, sizeof s_neighborcards, "%s",
             is_signalhome && d.neighbor_n > 0 ? signal_neighbors_html(&sig) : "");
#else
    if (signal_live_enabled() && is_signalhome && !modem_api_available())
        signal_bundle_neighbors_from_state(&sig, &d);
    snprintf(s_neighborcards, sizeof s_neighborcards, "%s",
             is_signalhome ? signal_neighbors_html(&sig) : "");
#endif

    if (is_cellinfo) {
        char c_lte_rrc[96], c_lte_nas[96], c_nr_rrc[96], c_nr_nas[96];
        char c_lteta[96], c_nrta[96];
        char c_nrports[96], c_nrbeam[96], c_nrservssb[96], c_nrbler[96], c_ltebler[96];
        char c_nrmcs[96], c_nrmod[96], c_nrmimo[96], c_nrlayers[96], c_nrdlgrant[96], c_nrdlrb[96], c_nrulgrant[96], c_nrulrb[96], c_nrpusch[128], c_nrpucch[128];
        char c_ltemcs[96], c_ltemod[96], c_ltegrant[96], c_lterb[96], c_ltepusch[128], c_ltepucch[128];
        char e_lte_rrc[256], e_lte_nas[256], e_nr_rrc[256], e_nr_nas[256];
        char e_lteta[128], e_nrta[128];
        char e_nrports[160], e_nrbeam[256], e_nrservssb[128], e_nrbler[128], e_ltebler[128], e_nrvendor[128];
        char e_nrmcs[128], e_nrmod[128], e_nrmimo[128], e_nrlayers[128], e_nrdlgrant[128], e_nrdlrb[128], e_nrulgrant[128], e_nrulrb[128], e_nrpusch[192], e_nrpucch[192];
        char e_ltemcs[128], e_ltemod[128], e_ltegrant[128], e_lterb[128], e_ltepusch[192], e_ltepucch[192];
        char s_lteta[64], s_nrta[64], s_nrservssb[64], s_nrbler[64], s_ltebler[64];
        char s_nrmcs[64], s_nrmod[64], s_nrmimo[64], s_nrlayers[64], s_nrdlgrant[64], s_nrdlrb[64], s_nrulgrant[64], s_nrulrb[64], s_nrpusch[96], s_nrpucch[96];
        char s_ltemcs[64], s_ltemod[64], s_ltegrant[64], s_lterb[64], s_ltepusch[96], s_ltepucch[96];
        static char s_last_signal_cell_key[64] = "";
        static char s_last_nrservssb[64] = "-";
        static char s_last_nrbler[64] = "-";
        static char s_last_ltebler[64] = "-";
        int so = 0;

        if (signal_value_present(sig.cell_key) &&
            strcmp(sig.cell_key, s_last_signal_cell_key) != 0) {
            snprintf(s_last_signal_cell_key, sizeof s_last_signal_cell_key, "%s", sig.cell_key);
            snprintf(s_last_nrports, sizeof s_last_nrports, "-");
            snprintf(s_last_nrbeam, sizeof s_last_nrbeam, "-");
            snprintf(s_last_nrservssb, sizeof s_last_nrservssb, "-");
            snprintf(s_last_nrbler, sizeof s_last_nrbler, "-");
            snprintf(s_last_ltebler, sizeof s_last_ltebler, "-");
            snprintf(s_last_nrvendor, sizeof s_last_nrvendor, "-");
        }
        signal_value_keep_last(sig.lte_nas, sizeof sig.lte_nas, s_last_lte_nas, sizeof s_last_lte_nas);
        signal_value_keep_last(sig.nr_nas, sizeof sig.nr_nas, s_last_nr_nas, sizeof s_last_nr_nas);
        if (!signal_live_enabled()) {
            snprintf(s_lteta, sizeof s_lteta, "已关闭");
            snprintf(s_nrta, sizeof s_nrta, "已关闭");
            snprintf(s_nrports, sizeof s_nrports, "已关闭");
            snprintf(s_nrbeam, sizeof s_nrbeam, "已关闭");
            snprintf(s_nrservssb, sizeof s_nrservssb, "已关闭");
            snprintf(s_nrbler, sizeof s_nrbler, "已关闭");
            snprintf(s_ltebler, sizeof s_ltebler, "已关闭");
            snprintf(s_nrmcs, sizeof s_nrmcs, "已关闭");
            snprintf(s_nrmod, sizeof s_nrmod, "已关闭");
            snprintf(s_nrmimo, sizeof s_nrmimo, "已关闭");
            snprintf(s_nrlayers, sizeof s_nrlayers, "已关闭");
            snprintf(s_nrdlgrant, sizeof s_nrdlgrant, "已关闭");
            snprintf(s_nrdlrb, sizeof s_nrdlrb, "已关闭");
            snprintf(s_nrulgrant, sizeof s_nrulgrant, "已关闭");
            snprintf(s_nrulrb, sizeof s_nrulrb, "已关闭");
            snprintf(s_nrpusch, sizeof s_nrpusch, "已关闭");
            snprintf(s_nrpucch, sizeof s_nrpucch, "已关闭");
            snprintf(s_ltemcs, sizeof s_ltemcs, "已关闭");
            snprintf(s_ltemod, sizeof s_ltemod, "已关闭");
            snprintf(s_ltegrant, sizeof s_ltegrant, "已关闭");
            snprintf(s_lterb, sizeof s_lterb, "已关闭");
            snprintf(s_ltepusch, sizeof s_ltepusch, "已关闭");
            snprintf(s_ltepucch, sizeof s_ltepucch, "已关闭");
            snprintf(s_nrvendor, sizeof s_nrvendor, "-");
        } else {
            snprintf(s_lteta, sizeof s_lteta, "%s", sig.lte_ta);
            snprintf(s_nrta, sizeof s_nrta, "%s", sig.nr_ta);
            snprintf(s_nrports, sizeof s_nrports, "%s", sig.nr_ports);
            snprintf(s_nrbeam, sizeof s_nrbeam, "%s", sig.nr_beam);
            snprintf(s_nrservssb, sizeof s_nrservssb, "-");
            snprintf(s_nrbler, sizeof s_nrbler, "-");
            snprintf(s_ltebler, sizeof s_ltebler, "-");
            snprintf(s_nrmcs, sizeof s_nrmcs, "%s", sig.nr_mcs);
            snprintf(s_nrmod, sizeof s_nrmod, "%s", sig.nr_modulation);
            snprintf(s_nrmimo, sizeof s_nrmimo, "%s", sig.nr_mimo);
            snprintf(s_nrlayers, sizeof s_nrlayers, "%s", sig.nr_layers);
            snprintf(s_nrdlgrant, sizeof s_nrdlgrant, "%s", sig.nr_dl_grants);
            snprintf(s_nrdlrb, sizeof s_nrdlrb, "%s", sig.nr_dl_rb);
            snprintf(s_nrulgrant, sizeof s_nrulgrant, "%s", sig.nr_ul_grants);
            snprintf(s_nrulrb, sizeof s_nrulrb, "%s", sig.nr_ul_rb);
            snprintf(s_nrpusch, sizeof s_nrpusch, "%s", sig.nr_pusch);
            snprintf(s_nrpucch, sizeof s_nrpucch, "%s", sig.nr_pucch);
            snprintf(s_ltemcs, sizeof s_ltemcs, "%s", sig.lte_mcs);
            snprintf(s_ltemod, sizeof s_ltemod, "%s", sig.lte_modulation);
            snprintf(s_ltegrant, sizeof s_ltegrant, "%s", sig.lte_grants);
            snprintf(s_lterb, sizeof s_lterb, "%s", sig.lte_rb);
            snprintf(s_ltepusch, sizeof s_ltepusch, "%s", sig.lte_pusch);
            snprintf(s_ltepucch, sizeof s_ltepucch, "%s", sig.lte_pucch);
            snprintf(s_nrservssb, sizeof s_nrservssb, "%s", sig.nr_serving_ssb);
            snprintf(s_nrbler, sizeof s_nrbler, "%s", sig.nr_bler);
            snprintf(s_ltebler, sizeof s_ltebler, "%s", sig.lte_bler);
            snprintf(s_nrvendor, sizeof s_nrvendor, "%s", sig.nr_vendor);
            if (!signal_value_present(sig.nr_ta))
                snprintf(s_nrta, sizeof s_nrta, "等待ML1");
            if (!signal_value_present(sig.lte_ta))
                snprintf(s_lteta, sizeof s_lteta, "等待ML1");
            signal_value_keep_last(s_nrports, sizeof s_nrports, s_last_nrports, sizeof s_last_nrports);
            signal_value_keep_last(s_nrbeam, sizeof s_nrbeam, s_last_nrbeam, sizeof s_last_nrbeam);
            signal_value_keep_last(s_nrservssb, sizeof s_nrservssb,
                                   s_last_nrservssb, sizeof s_last_nrservssb);
            signal_value_keep_last(s_nrbler, sizeof s_nrbler,
                                   s_last_nrbler, sizeof s_last_nrbler);
            signal_value_keep_last(s_ltebler, sizeof s_ltebler,
                                   s_last_ltebler, sizeof s_last_ltebler);
            signal_value_keep_last(s_nrvendor, sizeof s_nrvendor,
                                   s_last_nrvendor, sizeof s_last_nrvendor);
            if (!strcmp(s_nrports, "-"))
                snprintf(s_nrports, sizeof s_nrports, "等待RRC CSI-RS");
            if (!strcmp(s_nrservssb, "-"))
                snprintf(s_nrservssb, sizeof s_nrservssb, "等待ML1");
            if (!strcmp(s_nrbeam, "-"))
                snprintf(s_nrbeam, sizeof s_nrbeam, "等待RRC配置");
            if (!strcmp(s_nrbler, "-"))
                snprintf(s_nrbler, sizeof s_nrbler, "等待PDSCH");
            if (!strcmp(s_ltebler, "-"))
                snprintf(s_ltebler, sizeof s_ltebler, "等待PDSCH");
            if (!strcmp(s_nrmcs, "-"))
                snprintf(s_nrmcs, sizeof s_nrmcs, "等待PDSCH");
            if (!strcmp(s_nrmod, "-"))
                snprintf(s_nrmod, sizeof s_nrmod, "等待PDSCH");
            if (!strcmp(s_nrmimo, "-"))
                snprintf(s_nrmimo, sizeof s_nrmimo, "等待PDSCH");
            if (!strcmp(s_nrlayers, "-"))
                snprintf(s_nrlayers, sizeof s_nrlayers, "等待PDSCH");
            if (!signal_value_present(sig.nr_dl_grants))
                snprintf(s_nrdlgrant, sizeof s_nrdlgrant, "等待PDSCH");
            if (!signal_value_present(sig.nr_dl_rb))
                snprintf(s_nrdlrb, sizeof s_nrdlrb, "等待PDSCH");
            if (!signal_value_present(sig.nr_ul_grants))
                snprintf(s_nrulgrant, sizeof s_nrulgrant, "等待UL调度");
            if (!signal_value_present(sig.nr_ul_rb))
                snprintf(s_nrulrb, sizeof s_nrulrb, "等待UL调度");
            if (!strcmp(s_nrpusch, "-"))
                snprintf(s_nrpusch, sizeof s_nrpusch, "等待UL功控");
            if (!strcmp(s_nrpucch, "-"))
                snprintf(s_nrpucch, sizeof s_nrpucch, "等待UL功控");
            if (!strcmp(s_ltemcs, "-"))
                snprintf(s_ltemcs, sizeof s_ltemcs, "等待PDSCH");
            if (!strcmp(s_ltemod, "-"))
                snprintf(s_ltemod, sizeof s_ltemod, "等待PDSCH");
            if (!signal_value_present(sig.lte_grants))
                snprintf(s_ltegrant, sizeof s_ltegrant, "等待PDSCH");
            if (!signal_value_present(sig.lte_rb))
                snprintf(s_lterb, sizeof s_lterb, "等待PDSCH");
            if (!strcmp(s_ltepusch, "-"))
                snprintf(s_ltepusch, sizeof s_ltepusch, "等待PUSCH");
            if (!strcmp(s_ltepucch, "-"))
                snprintf(s_ltepucch, sizeof s_ltepucch, "等待PUCCH");
            if (signal_value_present(sig.ta)) {
                char *endp = NULL;
                long ta_val = strtol(sig.ta, &endp, 10);
                if (endp && endp != sig.ta && ta_val >= 0 && ta_val <= 65535) {
                    snprintf(s_ta, sizeof s_ta, "%ld", ta_val);
                    fmt_ta_distance(s_tadist, sizeof s_tadist, (int)ta_val,
                                    ta_unit_m_for_signal(&d, &sig, (int)ta_val));
                } else {
                    snprintf(s_ta, sizeof s_ta, "%.15s", sig.ta);
                    snprintf(s_tadist, sizeof s_tadist, "-");
                }
            }
        }
        signal_ui_compact(c_lte_rrc, sizeof c_lte_rrc, sig.lte_rrc);
        signal_ui_compact(c_lte_nas, sizeof c_lte_nas, sig.lte_nas);
        signal_ui_compact(c_nr_rrc, sizeof c_nr_rrc, sig.nr_rrc);
        signal_ui_compact(c_nr_nas, sizeof c_nr_nas, sig.nr_nas);
        signal_ui_compact(c_lteta, sizeof c_lteta, s_lteta);
        signal_ui_compact(c_nrta, sizeof c_nrta, s_nrta);
        signal_ui_compact(c_nrports, sizeof c_nrports, s_nrports);
        signal_ui_compact(c_nrbeam, sizeof c_nrbeam, s_nrbeam);
        signal_ui_compact(c_nrservssb, sizeof c_nrservssb, s_nrservssb);
        signal_bler_compact(c_nrbler, sizeof c_nrbler, s_nrbler);
        signal_bler_compact(c_ltebler, sizeof c_ltebler, s_ltebler);
        signal_ui_compact(c_nrmcs, sizeof c_nrmcs, s_nrmcs);
        signal_ui_compact(c_nrmod, sizeof c_nrmod, s_nrmod);
        signal_ui_compact(c_nrmimo, sizeof c_nrmimo, s_nrmimo);
        signal_ui_compact(c_nrlayers, sizeof c_nrlayers, s_nrlayers);
        signal_ui_compact(c_nrdlgrant, sizeof c_nrdlgrant, s_nrdlgrant);
        signal_ui_compact(c_nrdlrb, sizeof c_nrdlrb, s_nrdlrb);
        signal_ui_compact(c_nrulgrant, sizeof c_nrulgrant, s_nrulgrant);
        signal_ui_compact(c_nrulrb, sizeof c_nrulrb, s_nrulrb);
        signal_ui_compact(c_nrpusch, sizeof c_nrpusch, s_nrpusch);
        signal_ui_compact(c_nrpucch, sizeof c_nrpucch, s_nrpucch);
        signal_ui_compact(c_ltemcs, sizeof c_ltemcs, s_ltemcs);
        signal_ui_compact(c_ltemod, sizeof c_ltemod, s_ltemod);
        signal_ui_compact(c_ltegrant, sizeof c_ltegrant, s_ltegrant);
        signal_ui_compact(c_lterb, sizeof c_lterb, s_lterb);
        signal_ui_compact(c_ltepusch, sizeof c_ltepusch, s_ltepusch);
        signal_ui_compact(c_ltepucch, sizeof c_ltepucch, s_ltepucch);
        html_esc(e_lte_rrc, sizeof e_lte_rrc, c_lte_rrc);
        html_esc(e_lte_nas, sizeof e_lte_nas, c_lte_nas);
        html_esc(e_nr_rrc, sizeof e_nr_rrc, c_nr_rrc);
        html_esc(e_nr_nas, sizeof e_nr_nas, c_nr_nas);
        html_esc(e_lteta, sizeof e_lteta, c_lteta);
        html_esc(e_nrta, sizeof e_nrta, c_nrta);
        html_esc(e_nrports, sizeof e_nrports, c_nrports);
        html_esc(e_nrbeam, sizeof e_nrbeam, c_nrbeam);
        html_esc(e_nrservssb, sizeof e_nrservssb, c_nrservssb);
        html_esc(e_nrbler, sizeof e_nrbler, c_nrbler);
        html_esc(e_ltebler, sizeof e_ltebler, c_ltebler);
        html_esc(e_nrmcs, sizeof e_nrmcs, c_nrmcs);
        html_esc(e_nrmod, sizeof e_nrmod, c_nrmod);
        html_esc(e_nrmimo, sizeof e_nrmimo, c_nrmimo);
        html_esc(e_nrlayers, sizeof e_nrlayers, c_nrlayers);
        html_esc(e_nrdlgrant, sizeof e_nrdlgrant, c_nrdlgrant);
        html_esc(e_nrdlrb, sizeof e_nrdlrb, c_nrdlrb);
        html_esc(e_nrulgrant, sizeof e_nrulgrant, c_nrulgrant);
        html_esc(e_nrulrb, sizeof e_nrulrb, c_nrulrb);
        html_esc(e_nrpusch, sizeof e_nrpusch, c_nrpusch);
        html_esc(e_nrpucch, sizeof e_nrpucch, c_nrpucch);
        html_esc(e_ltemcs, sizeof e_ltemcs, c_ltemcs);
        html_esc(e_ltemod, sizeof e_ltemod, c_ltemod);
        html_esc(e_ltegrant, sizeof e_ltegrant, c_ltegrant);
        html_esc(e_lterb, sizeof e_lterb, c_lterb);
        html_esc(e_ltepusch, sizeof e_ltepusch, c_ltepusch);
        html_esc(e_ltepucch, sizeof e_ltepucch, c_ltepucch);
        html_esc(e_nrvendor, sizeof e_nrvendor, s_nrvendor);
        s_signalcards[0] = 0;
        so += snprintf(s_signalcards + so, sizeof s_signalcards - so,
                       "<div class='card'><div class='title'>基站品牌识别</div><table class='sigtab'>"
                       "<tr><td class='kv-l'>刷新时间</td><td class='val'>%s</td></tr>"
                       "<tr><td class='kv-l'>识别结果</td><td class='val sm'>%s</td></tr>"
                       "<tr><td class='kv-l'>TA</td><td class='val'>%s</td></tr>"
                       "<tr><td class='kv-l'>估算距离</td><td class='val'>%s</td></tr>"
                       "</table></div>",
                       s_sigrefresh, e_nrvendor, s_ta, s_tadist);
        if (show_nr) {
            if (show_nr_nas) {
                so += snprintf(s_signalcards + so, sizeof s_signalcards - so,
                               "<div class='card'><div class='title'>NR 信令 <span class='r muted'>5G</span></div><table class='sigtab'>"
                               "<tr><td class='kv-l'>最近 RRC</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>最近 NAS</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>TA</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>MCS</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>调制</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>MIMO</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>layers</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>DL/UL Grant</td><td class='val sm'>%s/%s</td></tr>"
                               "<tr><td class='kv-l'>DL/UL RB</td><td class='val sm'>%s/%s</td></tr>"
                               "<tr><td class='kv-l'>BLER</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>PUSCH</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>PUCCH</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>Ports</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>SSB Index</td><td class='val sm'>%s</td></tr>"
                               "</table></div>",
                               e_nr_rrc, e_nr_nas, e_nrta, e_nrmcs, e_nrmod, e_nrmimo, e_nrlayers,
                               e_nrdlgrant, e_nrulgrant, e_nrdlrb, e_nrulrb, e_nrbler,
                               e_nrpusch, e_nrpucch, e_nrports, e_nrservssb);
            } else {
                so += snprintf(s_signalcards + so, sizeof s_signalcards - so,
                               "<div class='card'><div class='title'>NR 信令 <span class='r muted'>5G</span></div><table class='sigtab'>"
                               "<tr><td class='kv-l'>最近 RRC</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>TA</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>MCS</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>调制</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>MIMO</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>layers</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>DL/UL Grant</td><td class='val sm'>%s/%s</td></tr>"
                               "<tr><td class='kv-l'>DL/UL RB</td><td class='val sm'>%s/%s</td></tr>"
                               "<tr><td class='kv-l'>BLER</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>PUSCH</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>PUCCH</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>Ports</td><td class='val sm'>%s</td></tr>"
                               "<tr><td class='kv-l'>SSB Index</td><td class='val sm'>%s</td></tr>"
                               "</table></div>",
                               e_nr_rrc, e_nrta, e_nrmcs, e_nrmod, e_nrmimo, e_nrlayers,
                               e_nrdlgrant, e_nrulgrant, e_nrdlrb, e_nrulrb, e_nrbler, e_nrpusch,
                               e_nrpucch, e_nrports, e_nrservssb);
            }
        }
        if (show_lte) {
            so += snprintf(s_signalcards + so, sizeof s_signalcards - so,
                           "<div class='card'><div class='title'>LTE 信令 <span class='r muted'>4G</span></div><table class='sigtab'>"
                           "<tr><td class='kv-l'>最近 RRC</td><td class='val sm'>%s</td></tr>"
                           "<tr><td class='kv-l'>最近 NAS</td><td class='val sm'>%s</td></tr>"
                           "<tr><td class='kv-l'>TA</td><td class='val sm'>%s</td></tr>"
                           "<tr><td class='kv-l'>MCS</td><td class='val sm'>%s</td></tr>"
                           "<tr><td class='kv-l'>调制</td><td class='val sm'>%s</td></tr>"
                           "<tr><td class='kv-l'>Grant</td><td class='val sm'>%s</td></tr>"
                           "<tr><td class='kv-l'>RB</td><td class='val sm'>%s</td></tr>"
                           "<tr><td class='kv-l'>BLER</td><td class='val sm'>%s</td></tr>"
                           "<tr><td class='kv-l'>PUSCH</td><td class='val sm'>%s</td></tr>"
                           "<tr><td class='kv-l'>PUCCH</td><td class='val sm'>%s</td></tr>"
                           "</table></div>",
                           e_lte_rrc, e_lte_nas, e_lteta, e_ltemcs, e_ltemod,
                           e_ltegrant, e_lterb, e_ltebler, e_ltepusch, e_ltepucch);
        }
        /* both signalling switches off: nothing is read, one line instead of cards full of "已关闭"; it opens the switches */
        if (!g_sig_read && (!SIG_SETTINGS || !g_sig_parse))
            so = snprintf(s_signalcards, sizeof s_signalcards, "%s",
                          SIG_SETTINGS ? "<a href='act:openmodal:sig' class='card lockcard'><div class='lc-t'>信令未开启</div></a>"
                                       : "<div class='card lockcard'><div class='lc-t'>信令未开启</div></div>");
        if (so == 0) {
            snprintf(s_signalcards, sizeof s_signalcards,
                     "<div class='card'><div class='title'>信令信息</div><div class='sec'>当前网络没有可展示的 LTE / NR 信令卡片。</div></div>");
            so = (int)strlen(s_signalcards);
        }
    } else {
        snprintf(s_nrports, sizeof s_nrports, "-");
        snprintf(s_nrbeam, sizeof s_nrbeam, "-");
        snprintf(s_nrvendor, sizeof s_nrvendor, "-");
        s_signalcards[0] = 0;
    }

    /* NR carriers: PCell from main fields + nrca SCells */
    g_cars_n = 0;
    if (show_nr && nr_band[0]) {   /* also without a bandwidth (SA: QMI may give none): "-" then */
        struct signal_carrier_metric *metric;
        int pbw = atoi(d.nr_bw) > 0 ? atoi(d.nr_bw) : 0;
        snprintf(rp, sizeof rp, "%d", d.nr_rsrp); snprintf(pc, sizeof pc, "%d", d.nr_pci);
        snprintf(ac, sizeof ac, "%ld", d.nr_channel);
        metric = signal_pick_carrier_metric(sig.nr_carriers, sig.nr_carrier_n, pc, ac, 1);
        car_add(nr_band, d.nr_bw, rp, d.nr_snr, 1, carrier_is_inactive(rp), hsr_freq_hint(d.mcc, ac), metric);
        nr_show_cc = 1; nr_show_bw = pbw;
    }
    if (show_nr) {
        char nrca[256]; strncpy(nrca, d.nrca, sizeof nrca - 1); nrca[sizeof nrca - 1] = 0;
        for (char *grp = strtok(nrca, ";"); grp; grp = strtok(NULL, ";")) {
            char g[96]; strncpy(g, grp, sizeof g - 1); g[sizeof g - 1] = 0;
            char *f[12]; int nf = ca_split(g, f, 12);
            /* every SCell with a band, active or not, with or without a bandwidth ("-") */
            if (nf > 5 && f[3] && f[3][0] && strcmp(f[3], "-")) {
                int sbw = atoi(f[5]) > 0 ? atoi(f[5]) : 0;
                double rpv = (nf > 7 && f[7] && f[7][0] && strcmp(f[7], "-")) ? atof(f[7]) : 0.0;
                char bn[12]; snprintf(bn, sizeof bn, "n%s", f[3]);
                const char *nr_ac = nf > 4 ? f[4] : "-";
                const char *nr_pci = nf > 1 ? f[1] : "-";
                struct signal_carrier_metric *metric =
                    signal_pick_carrier_metric(sig.nr_carriers, sig.nr_carrier_n,
                                               nr_pci, nr_ac, 0);
                car_add(bn, f[5], nf > 7 ? f[7] : "-", nf > 9 ? f[9] : "-", 0,
                        rpv <= -140.0 || (nf > 6 && !strcmp(f[6], "off")), hsr_freq_hint(d.mcc, nr_ac), metric);
                nr_show_cc++;
                nr_show_bw += sbw;
            }
        }
    }
    /* LTE carriers: support both legacy 5-field and newer 11-field groups. */
    if (show_lte) {
        char lteca[256]; strncpy(lteca, d.lteca, sizeof lteca - 1); lteca[sizeof lteca - 1] = 0;
        char ltecasig[256]; strncpy(ltecasig, d.ltecasig, sizeof ltecasig - 1); ltecasig[sizeof ltecasig - 1] = 0;
        char *lgrps[8], *sgrps[8];
        int lgn = ca_groups(lteca, lgrps, 8);
        int sgn = ca_groups(ltecasig, sgrps, 8);
        int sig_off = (sgn > 0 && lgn == sgn + 1);   /* ltecasig often contains SCC only */
        for (int gi = 0; gi < lgn; gi++) {
            char *grp = lgrps[gi];
            const char *siggrp = NULL;
            char g[96]; strncpy(g, grp, sizeof g - 1); g[sizeof g - 1] = 0;
            char *f[12]; int nf = ca_split(g, f, 12);
            const char *f_band = NULL, *f_bw = NULL, *f_arfcn = NULL, *f_pci = NULL, *f_rp = NULL, *f_sn = NULL;
            const char *sig_rp = NULL, *sig_sn = NULL;
            char sig_rp_buf[16] = "", sig_sn_buf[16] = "";
            if (nf >= 11) {
                f_band = f[3]; f_arfcn = f[4]; f_bw = f[5]; f_pci = f[1]; f_rp = f[7]; f_sn = f[9];
            } else if (nf >= 5) {
                f_band = f[1]; f_arfcn = f[3]; f_bw = f[4]; f_pci = f[0];
            }
            if (sgn == lgn && gi < sgn) siggrp = sgrps[gi];
            else if (sig_off && gi > 0 && gi - 1 < sgn) siggrp = sgrps[gi - 1];
            else if (gi < sgn) siggrp = sgrps[gi];
            if (siggrp && siggrp[0]) {
                char sg[96]; strncpy(sg, siggrp, sizeof sg - 1); sg[sizeof sg - 1] = 0;
                if (ca_sig_pick(sg, &sig_rp, &sig_sn)) {
                    if (sig_rp && sig_rp[0]) snprintf(sig_rp_buf, sizeof sig_rp_buf, "%s", sig_rp);
                    if (sig_sn && sig_sn[0]) snprintf(sig_sn_buf, sizeof sig_sn_buf, "%s", sig_sn);
                }
            }
            if ((!f_rp || !f_rp[0]) && sig_rp_buf[0]) f_rp = sig_rp_buf;
            if ((!f_sn || !f_sn[0]) && sig_sn_buf[0]) f_sn = sig_sn_buf;
            /* with a band; the bandwidth may be "-" (the serving cell without one from the service) */
            if (f_band && f_band[0] && strcmp(f_band, "-") && f_bw && (atoi(f_bw) > 0 || !strcmp(f_bw, "-"))) {
                char bn[12];
                if (f_band && (f_band[0] == 'B' || f_band[0] == 'b')) snprintf(bn, sizeof bn, "%s", f_band);
                else snprintf(bn, sizeof bn, "B%s", (f_band && f_band[0]) ? f_band : "-");
                char lr[12] = "-", ls[12] = "-";
                if (f_rp && f_rp[0]) snprintf(lr, sizeof lr, "%s", f_rp);
                if (f_sn && f_sn[0]) snprintf(ls, sizeof ls, "%s", f_sn);
                if (lte_cc == 0) {   /* serving-cell signal from main fields */
                    if (d.lte_rsrp) snprintf(lr, sizeof lr, "%d", d.lte_rsrp);
                    if (d.lte_snr[0]) snprintf(ls, sizeof ls, "%s", d.lte_snr);
                }
                struct signal_carrier_metric *metric =
                    signal_pick_carrier_metric(sig.lte_carriers, sig.lte_carrier_n,
                                               f_pci ? f_pci : "-", f_arfcn ? f_arfcn : "-",
                                               gi == 0);
                car_add(bn, f_bw, lr, ls, lte_show_cc == 0,
                        carrier_is_inactive(lr) || (nf >= 11 && !strcmp(f[6], "off")), hsr_freq_hint(d.mcc, f_arfcn), metric);
                lte_show_cc++;
                if (!carrier_is_inactive(lr)) lte_cc++;
            }
        }
    }

    carriers_html(s_carriers, sizeof s_carriers);
    snprintf(s_sigcards, sizeof s_sigcards,
             "<div class='card%s'>"
             "<div class='title'>%s <span class='sub'>%s</span>"
             "<span class='qa'><b>QCI %s</b><br>AMBR %s</span></div>"
             "%s"
             "%s"
             "</div>",
             d.hsr ? " hsrmode" : "", s_oper, d.net_type, s_qci, s_ambr,
             d.hsr ? "<div class='hsrmode-note'>高铁模式</div>" : "", s_carriers);

    /* generation badge: 5GA / 5G+ / 5G / 4G+ / 4G / LTE-A / LTE / 3G */
    int gen_nr_cc = nr_show_cc;
    int gen_nr_bw = nr_show_bw;
    int gen_lte_cc = lte_show_cc;
    int op = 0;   /* 1 mobile, 2 unicom, 3 telecom, 4 broadnet, 5 other-mainland, 6 CMHK */
    if (d.mcc == 460) {
        int m = d.mnc;
        if (m == 0 || m == 2 || m == 4 || m == 7 || m == 8 || m == 13 || m == 20) op = 1;
        else if (m == 1 || m == 6 || m == 9) op = 2;
        else if (m == 3 || m == 5 || m == 11 || m == 12) op = 3;
        else if (m == 15) op = 4;
        else op = 5;
    } else if (d.mcc == 454) {
        if (d.mnc == 12 || d.mnc == 13) op = 6;
    }
    if (d.mcc == 460) {
        const char *cn = op == 1 ? "中国移动" : op == 2 ? "中国联通" :
                         op == 3 ? "中国电信" : op == 4 ? "中国广电" : NULL;
        if (cn) snprintf(s_oper, sizeof s_oper, "%s", cn);
    }
    const char *gen = "--";
    if (d.rat_badge[0]) {
        gen = d.rat_badge;
    } else if (is_sa) {
        if (op == 1 || op == 4 || op == 6) {
            if (gen_nr_cc >= 3) gen = "5GA";
            else if (gen_nr_cc >= 2) gen = "5G+";
            else gen = "5G";
        } else if (op == 2 || op == 3) {
            if (gen_nr_bw >= 200) gen = "5GA";
            else if (gen_nr_bw > 100) gen = "5G+";
            else gen = "5G";
        } else {
            gen = (gen_nr_cc >= 2) ? "5G+" : "5G";
        }
    } else if (is_nsa || is_endc) {
        gen = "5G";
    } else if (is_lte) {
        if (d.mcc == 460) gen = (gen_lte_cc >= 2) ? "4G+" : "4G";
        else              gen = (gen_lte_cc >= 2) ? "LTE-A" : "LTE";
    } else if (d.net_type[0]) {
        gen = "3G";
    }
    snprintf(s_gen, sizeof s_gen, "%s", gen);
    const char *genc = "g3";
    if      (!strcmp(gen, "5GA")) genc = "g5ga";
    else if (!strcmp(gen, "5G+")) genc = "g5p";
    else if (!strcmp(gen, "5G"))  genc = "g5";
    else if (!strcmp(gen, "4G") || !strcmp(gen, "4G+"))    genc = "g4";
    else if (!strcmp(gen, "LTE") || !strcmp(gen, "LTE-A")) genc = "glte";
    snprintf(g_stat_time, sizeof g_stat_time, "%s", s_time);
    g_stat_sig = signal_level(d.nr_rsrp ? d.nr_rsrp : d.lte_rsrp);
    snprintf(g_stat_gen, sizeof g_stat_gen, "%s", gen);

    /* ---- shared status bar: native-drawn content over a simple 26px slot ---- */
    {
        g_stat_bat = clampi(d.bat_percent, 0, 100);
        g_stat_lowbat = bat_tone(d.bat_percent);
        {
            int ur = 0;
            uint32_t nms = millis();
            for (int si = 0; si < d.sms_n; si++) {
#ifdef DEVUI_PLAIN_OPENWRT
                if (sms_gone(d.sms[si].id, nms) || sms_local_read(d.sms[si].id, nms)) continue;
#endif
                if (d.sms[si].unread) ur++;
            }
            g_sms_unread_now = d.sms_n > 0 ? (ur > 0) : (d.sms_unread > 0);
        }
        g_stat_rx = d.rx_speed;
        g_stat_tx = d.tx_speed;
        snprintf(s_sbar, sizeof s_sbar, "<div class='sbar'></div>");
    }

    /* ---- bottom page dots (dark on a really light wallpaper there) ---- */
    {
        const char *dk = html_view_wallpaper_on() && html_view_wallpaper_light(100, 450, 120, 30) ? " dk" : "";
        int o = snprintf(s_dots, sizeof s_dots, "<div class='dots'>");
        for (int p = 0; p < g_npages; p++)
            o += snprintf(s_dots + o, sizeof s_dots - o, "<span class='dot%s'></span>", p == g_cur ? " on" : dk);
        snprintf(s_dots + o, sizeof s_dots - o, "</div>");
    }

    /* charts are drawn natively after render (see draw_charts), not via tokens. */

    /* ---- band lock: universe grows to the largest set seen; selection mirrors
     * the live lock unless the user is editing in the modal ---- */
    static char s_netseg[640], s_cursa[300], s_curnsa[300], s_curlte[300], s_toast[120], s_celllock[400];
    const char *s_netst;
    if (band_count(d.sa_bands)  >= band_count(g_uni_sa))  snprintf(g_uni_sa,  sizeof g_uni_sa,  "%s", d.sa_bands);
    if (band_count(d.nsa_bands) >= band_count(g_uni_nsa)) snprintf(g_uni_nsa, sizeof g_uni_nsa, "%s", d.nsa_bands);
    if (band_count(d.lte_bands) >= band_count(g_uni_lte)) snprintf(g_uni_lte, sizeof g_uni_lte, "%s", d.lte_bands);
    if (d.sa_bands_all[0])  snprintf(g_uni_sa,  sizeof g_uni_sa,  "%s", d.sa_bands_all);
    if (d.nsa_bands_all[0]) snprintf(g_uni_nsa, sizeof g_uni_nsa, "%s", d.nsa_bands_all);
    if (d.lte_bands_all[0]) snprintf(g_uni_lte, sizeof g_uni_lte, "%s", d.lte_bands_all);
    if (!g_modal) {
        if (d.sa_bands[0])  snprintf(g_sel_sa,  sizeof g_sel_sa,  "%s", d.sa_bands);
        if (d.nsa_bands[0]) snprintf(g_sel_nsa, sizeof g_sel_nsa, "%s", d.nsa_bands);
        if (d.lte_bands[0]) snprintf(g_sel_lte, sizeof g_sel_lte, "%s", d.lte_bands);
    }
    band_summary(s_cursa,  sizeof s_cursa,  g_uni_sa,  g_sel_sa,  "n");
    band_summary(s_curnsa, sizeof s_curnsa, g_uni_nsa, g_sel_nsa, "n");
    band_summary(s_curlte, sizeof s_curlte, g_uni_lte, g_sel_lte, "B");
    /* the cell lock the modem holds (set in the web interface), with the switch that undoes it: a rollback of the
     * firmware does not.  While an unlock is on its way the row says so; it goes once the modem holds no lock. */
    if (g_cl_pending && (!d.cell_lock_present || millis() > g_cl_until)) g_cl_pending = 0;
    if (d.cell_lock_present)
        snprintf(s_celllock, sizeof s_celllock,
                 "<div class=\"card\"><div class=\"row\"><span class=\"lab\">小区锁定<span class=\"st\">%s</span></span>"
                 "<span class=\"ctrl\"><a href=\"act:cellunlock\" class=\"sw %s\"><span class=\"kn\"></span></a></span></div></div>",
                 g_cl_pending ? "解锁中" : d.cell_lock, g_cl_pending ? "off" : "on");
    else
        s_celllock[0] = 0;
    s_netst = "";
#ifdef DEVUI_PLAIN_OPENWRT
    {   /* the choices the modem supports; the one asked for is lit, with 切换中 beside the title, until it is read back */
        netmode_sync(&d);
        int on = g_nm_pend[0] ? netmode_find(g_nm_pend) : g_nm_cur;
        if (g_segdrag == 1) on = -1;
        if (g_nm_pend[0]) s_netst = "切换中";
        int o = snprintf(s_netseg, sizeof s_netseg, "<div id='netseg' class='seg seg%d'>", g_nm_n);
        for (int k = 0; k < g_nm_n; k++)
            o += snprintf(s_netseg + o, sizeof s_netseg - o, "<a href='act:net:%s' class='segc%s'>%s</a>",
                          g_nm[k].id, k == on ? " seg-on" : "", g_nm[k].lab);
        snprintf(s_netseg + o, sizeof s_netseg - o, "</div>");
        if (!g_nm_n) snprintf(s_netseg, sizeof s_netseg, "<div class='srow'><span class='muted'>基带未就绪</span></div>");
    }
#else
    {   /* segmented control: highlight current mode (pending overrides until it applies) */
        if (g_net_pending[0] && !strcmp(g_net_pending, d.net_select)) g_net_pending[0] = 0;
        const char *cur = g_net_pending[0] ? g_net_pending : d.net_select;
        int active = 0;
        for (int k = 0; k < NNETMODES; k++) if (!strcmp(netmode_value(k), cur)) active = k;
        int hl = g_segdrag == 1 ? -1 : active;   /* during drag the native box is the highlight */
        int o = snprintf(s_netseg, sizeof s_netseg, "<div id='netseg' class='seg seg%d'>", NNETMODES);
        for (int k = 0; k < NNETMODES; k++)
            o += snprintf(s_netseg + o, sizeof s_netseg - o, "<a href='act:net:%s' class='segc%s'>%s</a>",
                          netmode_value(k), k == hl ? " seg-on" : "", g_netmodes[k].lab);
        snprintf(s_netseg + o, sizeof s_netseg - o, "</div>");
    }
#endif
    s_toast[0] = 0;
    if (g_toast[0]) snprintf(s_toast, sizeof s_toast, "<div class='toast'>%s</div>", g_toast);

    /* ---- system extras: usage, temps, version, imei, brightness, auto-off ---- */
    static char s_cusage[8], s_ctemp[8], s_btemp[8], s_swver[80], s_imei[24], s_spu[8], s_bright[8];
    static char s_memdet[24], s_upshort[16], s_autooff[420], s_refreshseg[480];
    { int bmax = backlight_max(); if (bmax <= 0) bmax = 255;
      snprintf(s_bright, sizeof s_bright, "%d", clampi(backlight_get() * 100 / bmax, 0, 100)); }
    static char s_glass[8], s_gblur[8], s_tintseg[900];
    snprintf(s_glass, sizeof s_glass, "%d", g_glass);
    snprintf(s_gblur, sizeof s_gblur, "%d", g_glass_blur);
    {   /* glass colour chips, each with a swatch of the pane colour */
        int o = snprintf(s_tintseg, sizeof s_tintseg, "<div class='aoffs'>");
        for (int k = 0; k < NTINTS; k++)
            o += snprintf(s_tintseg + o, sizeof s_tintseg - o,
                          "<a href='act:glasstint:%d' class='%s'><span class='swatch' style='background:#%06x'></span>%s</a>",
                          k, k == g_glass_tint ? "aoff-on" : "aoff", tint_rgb(k), g_tints[k].name);
        snprintf(s_tintseg + o, sizeof s_tintseg - o, "</div>");
    }
    { long mt = d.mem_total, ma = d.mem_avail;
      snprintf(s_memdet, sizeof s_memdet, "%ld/%ld MB", mt ? (mt - ma) / 1048576 : 0, mt / 1048576); }
    static char s_chgv[8], s_chgi[10], s_batv[8], s_bati[10], s_pwr[10], s_batpwr[10], s_batpwrlbl[8];
    snprintf(s_chgv, sizeof s_chgv, "%.2f", d.chg_uv / 1e6);
    snprintf(s_chgi, sizeof s_chgi, "%ld", d.chg_ua / 1000);
    snprintf(s_batv, sizeof s_batv, "%.2f", d.bat_uv / 1e6);
    /* signed: + while charging, - while discharging (matches PWRLBL) */
    snprintf(s_bati, sizeof s_bati, "%s%ld", d.charger_connect ? "+" : "-", labs(d.bat_ua) / 1000);
    { double pw = d.charger_connect ? (d.chg_uv / 1e6) * (d.chg_ua / 1e6)
                                    : (d.bat_uv / 1e6) * (labs(d.bat_ua) / 1e6);
      snprintf(s_pwr, sizeof s_pwr, "%.1f", pw); }
    {
        double bat_pw = (d.bat_uv / 1e6) * (labs(d.bat_ua) / 1e6);
        snprintf(s_batpwr, sizeof s_batpwr, "%.1f", bat_pw);
        snprintf(s_batpwrlbl, sizeof s_batpwrlbl, "%s", d.bat_ua >= 0 ? "充电" : "放电");
    }
    fmt_uptime_s(s_upshort, sizeof s_upshort, d.uptime);
    {   /* auto-off segmented control (#autoseg), same UI as net mode */
        int active = 0;
        for (int k = 0; k < 6; k++) if (g_autooffs[k].ms == g_autooff_ms) active = k;
        int hl = g_segdrag == 2 ? -1 : active;
        int o = snprintf(s_autooff, sizeof s_autooff, "<div id='autoseg' class='seg seg6'>");
        for (int k = 0; k < 6; k++)
            o += snprintf(s_autooff + o, sizeof s_autooff - o,
                "<a href='act:autooff:%d' class='segc%s'>%s</a>",
                g_autooffs[k].ms, k == hl ? " seg-on" : "", g_autooffs[k].lab);
        snprintf(s_autooff + o, sizeof s_autooff - o, "</div>");
    }
    {   /* refresh segmented control (#refreshseg), same UI as auto-off */
        int active = 0;
        for (int k = 0; k < 5; k++) if (g_refresh_rates[k].ms == g_refresh_ms) active = k;
        int hl = g_segdrag == 3 ? -1 : active;
        int o = snprintf(s_refreshseg, sizeof s_refreshseg, "<div id='refreshseg' class='seg seg5'>");
        for (int k = 0; k < 5; k++)
            o += snprintf(s_refreshseg + o, sizeof s_refreshseg - o,
                "<a href='act:refreshms:%d' class='segc%s'>%s</a>",
                g_refresh_rates[k].ms, k == hl ? " seg-on" : "", g_refresh_rates[k].lab);
        snprintf(s_refreshseg + o, sizeof s_refreshseg - o, "</div>");
    }
    snprintf(s_cusage, sizeof s_cusage, "%ld", d.cpu_usage < 0 ? 0 : d.cpu_usage);
    snprintf(s_ctemp, sizeof s_ctemp, "%ld", d.cpu_temp);
    snprintf(s_btemp, sizeof s_btemp, "%d", d.bat_temp);
    snprintf(s_swver, sizeof s_swver, "%s", d.sw_version[0] ? d.sw_version : "-");
    if (g_show_imei && d.imei[0]) snprintf(s_imei, sizeof s_imei, "%s", d.imei);
    else { int n = d.imei[0] ? (int)strlen(d.imei) : 15; if (n > 23) n = 23; memset(s_imei, '*', n); s_imei[n] = 0; }
    snprintf(s_spu, sizeof s_spu, "%s", g_speed_bits ? "Mbps" : "MB/s");

    /* ---- connected device list (page 2): all of them, filtered to currently
     * WiFi-associated MACs (leases linger after a device leaves) ---- */
    static char s_clist[2600];
    {
        int o = 0, shown = 0;
        for (int i = 0; i < d.client_n; i++) {
            if (!mac_assoc(d.client[i].mac)) continue;
            o += snprintf(s_clist + o, sizeof s_clist - o,
                "<div class='cli'><span class='cn'>%s</span><span class='cip'>%s</span></div>",
                d.client[i].name, d.client[i].ip);
            shown++;
        }
        if (shown == 0)
            snprintf(s_clist, sizeof s_clist, "<div class='cli muted'>暂无已连接设备</div>");
        /* keep the header count consistent with the filtered list (including 0 when all disconnect) */
        if (g_assoc_known) snprintf(s_clients, sizeof s_clients, "%d", shown);
    }

    /* ---- sms list (read-only page): collapsed cards, newest first. Each card is
     * a tap target (act:sms:ID) that opens the full message in a dialog. ---- */
    static char s_smslist[131072];
    {
        /* only for a page that shows it, whichever that is (one of functions/ or of one model too): each line is measured */
        int o = 0, wanted = template_uses(path, "{{SMSLIST}}");
        s_smslist[0] = 0;
        for (int si = 0; wanted && si < d.sms_n; si++) {
            char prev[700];   /* a line of the card: about 20 Chinese characters */
#ifdef DEVUI_PLAIN_OPENWRT
            if (sms_gone(d.sms[si].id, millis())) continue;
#endif
            html_wrap(prev, sizeof prev, d.sms[si].text, 13, 273, 273, 1, WRAP_FLAT);
            if (o >= (int)sizeof(s_smslist)) break;
#ifdef DEVUI_PLAIN_OPENWRT
            int is_un = d.sms[si].unread && !sms_local_read(d.sms[si].id, millis());
#else
            int is_un = d.sms[si].unread;
#endif
            int wr = snprintf(s_smslist + o, sizeof(s_smslist) - o,
                "<a href='act:sms:%ld' class='sms%s'>"
                "<div class='smsh'><span class='smsn'>%s</span><span class='smsd'>%s</span></div>"
                "<div class='smsp'>%s</div></a>",
                d.sms[si].id,
                is_un ? " un" : "",
                d.sms[si].num, d.sms[si].date, prev);
            if (wr < 0) wr = 0;
            if (wr >= (int)(sizeof(s_smslist) - o)) {
                o = (int)sizeof(s_smslist) - 1;
                s_smslist[o] = 0;
                break;
            }
            o += wr;
        }
        if (d.sms_n == 0)
            snprintf(s_smslist, sizeof s_smslist, "<div class='sms muted'>暂无短信</div>");
    }

    /* ---- dhcp summary (page 2) ---- */
    static char s_pool[64], s_lease[24];
    snprintf(s_pool, sizeof s_pool, "%s · 共 %s",
             d.dhcp_start[0] ? d.dhcp_start : "-", d.dhcp_limit[0] ? d.dhcp_limit : "-");
    { long lt = atol(d.dhcp_leasetime);
      if (lt >= 3600)     snprintf(s_lease, sizeof s_lease, "%ld 小时", lt / 3600);
      else if (lt >= 60)  snprintf(s_lease, sizeof s_lease, "%ld 分钟", lt / 60);
      else if (lt > 0)    snprintf(s_lease, sizeof s_lease, "%ld 秒", lt);
      else                strcpy(s_lease, "-"); }

    int adb_on = !strcmp(d.usb_mode, "debug");
    int usb_net_on = (g_usb_net == 1) || usb_pid_is("9057") || usb_pid_is("90b1") || usb_pid_is("90B1");
    int usb_reverse = (g_typec_source == 1);
    uint32_t now_ms = millis();
    if (g_adb_pending >= 0) {
        if (g_adb_pending == adb_on) g_adb_pending = -1;
        else                         adb_on = g_adb_pending;
    }
    if (g_usb_net_pending >= 0) {
        if (g_usb_net_pending == usb_net_on || now_ms > g_usb_net_until) g_usb_net_pending = -1;
        else                                                            usb_net_on = g_usb_net_pending;
    }
    if (g_typec_pending >= 0) {
        if (g_typec_pending == usb_reverse || now_ms > g_typec_until) g_typec_pending = -1;
        else                                                         usb_reverse = g_typec_pending;
    }
    const char *adb_state = g_adb_pending >= 0 ? "切换中" : (adb_on ? "已开启" : "已关闭");
    const char *usb_pwr_state = g_typec_pending >= 0 ? "切换中" : (usb_reverse ? "反向供电" : "给U60充电");
    const char *usb_net_state = g_usb_net_pending >= 0 ? "切换中" : (usb_net_on ? "共享中" : "仅充电");

    /* The rows and the control centre button that depend on the system: the vendor firmware has the USB power
     * direction, USB tethering, Wi-Fi power save and NFC; plain OpenWrt has reverse charging, the network
     * function of the USB port and NFC from its own services, and what it has no service for is left out. */
    static char s_usbpwrrow[440], s_usbnetrow[1700], s_psmrow[440], s_nfcrow[440], s_ccnfc[280];
    s_usbpwrrow[0] = s_usbnetrow[0] = s_psmrow[0] = s_nfcrow[0] = s_ccnfc[0] = 0;
#ifdef DEVUI_PLAIN_OPENWRT
    {
        int pb = d.usb_pb_on, nfc = d.nfc_switch;
        const char *mode = d.usbnet_mode;
        (void)usb_pwr_state; (void)usb_net_state;
        g_pb_on = d.usb_pb_present ? d.usb_pb_on : -1;
        g_nfc_on = d.nfc_present ? d.nfc_switch : -1;
        if (g_nfc_pending >= 0) {
            if (g_nfc_pending == nfc || now_ms > g_nfc_until) g_nfc_pending = -1;
            else                                             nfc = g_nfc_pending;
        }
        if (d.nfc_present)
            snprintf(s_nfcrow, sizeof s_nfcrow, "<div class=\"row\"><span class=\"lab\">%s<span class=\"st\">%s</span></span>"
            "<span class=\"ctrl\"><a href=\"act:nfc\" class=\"sw %s\"><span class=\"kn\"></span></a></span></div>",
                "NFC 碰一碰", g_nfc_pending >= 0 ? "切换中" : nfc ? "已开启" : "已关闭", nfc ? "on" : "off");
        snprintf(g_usbmode, sizeof g_usbmode, "%s", d.usbnet_present ? d.usbnet_mode : "");
        /* a tap shows its target until the service is done: it reports busy while it switches (seconds, with a role
         * swap), then the new state, or the old one with the reason it failed */
        g_pb_busy = d.usb_pb_present && d.usb_pb_busy;
        if (g_pb_pending >= 0) {
            if ((g_pb_pending == pb && !g_pb_busy) || now_ms > g_pb_until ||
                (!g_pb_busy && d.usb_pb_note[0] && now_ms > g_pb_tap + 2500)) g_pb_pending = -1;
            else pb = g_pb_pending;
        }
        if (g_usbmode_pending[0]) {
            if (!strcmp(g_usbmode_pending, mode) || now_ms > g_usbmode_until) g_usbmode_pending[0] = 0;
            else                                                             mode = g_usbmode_pending;
        }
        g_dial.pb_on = d.usb_pb_present && pb;
        /* off and refused by the service now (a partner that powers this device and cannot be asked to stop), or a
         * switch under way: shown faint, a tap does nothing; the state line gives the service's reason */
        g_pb_blocked = d.usb_pb_present && d.usb_pb_blocked;
        {
            int sw_busy = g_pb_busy || g_pb_pending >= 0;
            const char *st = sw_busy ? "切换中" : d.usb_pb_note[0] ? d.usb_pb_note : pb ? "给接入的设备供电" : "已关闭";
            g_dial.pb_dis = sw_busy || (g_pb_blocked && !pb);
            if (d.usb_pb_present) {
                snprintf(s_usbpwrrow, sizeof s_usbpwrrow, "<div class=\"row%s\"><span class=\"lab\">%s<span class=\"st\">%s</span></span>"
                "<span class=\"ctrl\"><a href=\"act:%s\" class=\"sw %s%s\"><span class=\"kn\"></span></a></span></div>",
                    " u60only", "USB反向充电", st, "usbpower", pb ? "on" : "off", g_dial.pb_dis ? " dis" : "");
                snprintf(s_ccnfc, sizeof s_ccnfc,
                    "<a href=\"act:usbpower\" class=\"ccb %s%s\"><span class=\"ccc\" id=\"cc-pb\"></span>"
                    "<span class=\"ccl\">反向充电</span></a>", pb ? "on" : "off", g_dial.pb_dis ? " dis" : "");
            }
        }
        if (d.usbnet_present) {
            static const struct { const char *id, *lab; } um[3] = { { "rndis", "RNDIS" }, { "ecm", "ECM" }, { "ncm", "NCM" } };
            int o = 0;
            /* the direction first (where the service has one): out, this device gives network; in, the other side does,
             * with the uplink's address once it has one */
            snprintf(g_usbdir, sizeof g_usbdir, "%s", d.usbnet_dir);
            if (d.usbnet_dir[0]) {
                const char *dir = d.usbnet_dir;
                if (g_usbdir_pending[0]) {
                    if (!strcmp(g_usbdir_pending, dir) || now_ms > g_usbdir_until) g_usbdir_pending[0] = 0;
                    else dir = g_usbdir_pending;
                }
                o = snprintf(s_usbnetrow, sizeof s_usbnetrow,
                    "<div class=\"row u60only\"><span class=\"lab\">USB供网方向<span class=\"st\">%s</span></span></div>"
                    "<div class=\"stseg\"><a href=\"act:usbdir:out\" class=\"stsegc%s\">本机供网</a>"
                    "<a href=\"act:usbdir:in\" class=\"stsegc%s\">对方供网</a></div>",
                    g_usbdir_pending[0] ? "切换中" : strcmp(dir, "in") ? "给接入的设备供网" :
                    d.usb_uplink_up && d.usb_uplink_ip[0] ? d.usb_uplink_ip : "等待对方供网",
                    strcmp(dir, "in") ? " on" : "", strcmp(dir, "in") ? "" : " on");
            }
            o += snprintf(s_usbnetrow + o, sizeof s_usbnetrow - o,
                "<div class=\"row u60only\"><span class=\"lab\">USB网络模式<span class=\"st\">%s</span></span></div>"
                "<div class=\"stseg\">",
                (g_usbmode_pending[0] || d.usbnet_busy) ? "切换中" :
                !strcmp(d.usbnet_host, "windows") ? "已连接 Windows" :
                !strcmp(d.usbnet_host, "other") ? "已连接其他设备" : "未连接");
            for (int k = 0; k < 3; k++)
                o += snprintf(s_usbnetrow + o, sizeof s_usbnetrow - o, "<a href=\"act:usbmode:%s\" class=\"stsegc%s\">%s</a>",
                              um[k].id, !strcmp(mode, um[k].id) ? " on" : "", um[k].lab);
            snprintf(s_usbnetrow + o, sizeof s_usbnetrow - o, "</div>");
        }
    }
#else
    snprintf(s_usbpwrrow, sizeof s_usbpwrrow, "<div class=\"row%s\"><span class=\"lab\">%s<span class=\"st\">%s</span></span>"
            "<span class=\"ctrl\"><a href=\"act:%s\" class=\"sw %s\"><span class=\"kn\"></span></a></span></div>",
        " u60only", "USB供电方向", usb_pwr_state, "usbpower", usb_reverse ? "on" : "off");
    snprintf(s_usbnetrow, sizeof s_usbnetrow, "<div class=\"row%s\"><span class=\"lab\">%s<span class=\"st\">%s</span></span>"
            "<span class=\"ctrl\"><a href=\"act:%s\" class=\"sw %s\"><span class=\"kn\"></span></a></span></div>",
        " u60only", "USB网络共享", usb_net_state, "usbnet", usb_net_on ? "on" : "off");
    snprintf(s_psmrow, sizeof s_psmrow, "<div class=\"row%s\"><span class=\"lab\">%s<span class=\"st\">%s</span></span>"
            "<span class=\"ctrl\"><a href=\"act:%s\" class=\"sw %s\"><span class=\"kn\"></span></a></span></div>",
        "", "Wi-Fi 节能模式", g_wpsm < 0 ? "—" : g_wpsm ? "已开启（省电）" : "已关闭（高性能）", "psm", g_wpsm == 1 ? "on" : "off");
    snprintf(s_nfcrow, sizeof s_nfcrow, "<div class=\"row%s\"><span class=\"lab\">%s<span class=\"st\">%s</span></span>"
            "<span class=\"ctrl\"><a href=\"act:%s\" class=\"sw %s\"><span class=\"kn\"></span></a></span></div>",
        "", "NFC 碰一碰", d.nfc_switch ? "已开启" : "已关闭", "nfc", d.nfc_switch ? "on" : "off");
    snprintf(s_ccnfc, sizeof s_ccnfc,
        "<a href=\"act:nfc\" class=\"ccb %s\"><span class=\"ccc\" id=\"cc-nfc\"></span><span class=\"ccl\">NFC</span></a>",
        d.nfc_switch ? "on" : "off");
#endif

    /* ---- TopFlow: modems, aggregation, cooling (empty on other models) ---- */
    static char s_modemcards[3600], s_aggpaths[1400], s_aggstate[64], s_aggsum[40], s_tfcards[4800];
    static char s_fanseg[420], s_liqseg[420], s_fanstate[40], s_liqstate[40], s_temps[640], s_ccextra[900];
    s_modemcards[0] = s_aggpaths[0] = s_aggsum[0] = s_temps[0] = s_ccextra[0] = s_tfcards[0] = 0;
    s_fanseg[0] = s_liqseg[0] = 0;
    snprintf(s_aggstate, sizeof s_aggstate, "—");
    snprintf(s_fanstate, sizeof s_fanstate, "—");
    snprintf(s_liqstate, sizeof s_liqstate, "—");
    if (dev_is_tf()) {
        uint32_t tnow = millis();
        if (d.agg_present && (int32_t)(tnow - g_agg_hold_until) >= 0) g_agg_on = d.agg_enabled;
        if (d.fan_mode[0] && (int32_t)(tnow - g_fan_hold_until) >= 0)
            snprintf(g_fan_mode, sizeof g_fan_mode, "%s", d.fan_mode);
        if (d.liquid_mode[0] && (int32_t)(tnow - g_liq_hold_until) >= 0)
            snprintf(g_liq_mode, sizeof g_liq_mode, "%s", d.liquid_mode);
        g_dial.agg_on = g_agg_on == 1;
        g_dial.fan_on = !strcmp(g_fan_mode, "always_on");
        g_dial.liq_on = !strcmp(g_liq_mode, "low") || !strcmp(g_liq_mode, "high");

        if (d.modem_n > 0) {
            int o = snprintf(s_modemcards, sizeof s_modemcards,
                             "<div class='card mdm'><div class='title'>多基带<span class='sub'>%d 路</span></div>",
                             d.modem_n);
            for (int k = 0; k < d.modem_n && o < (int)sizeof s_modemcards; k++) {
                const devui_modem_t *m = &d.modem[k];
                int nr = m->nr_rsrp != 0;
                char rsrp[12], sinr[12], band[24], rx[20], tx[20], oper[40], temp[12];
                const char *st, *stc, *qlab = "SINR", *cardtag = "";
                snprintf(rsrp, sizeof rsrp, "%d", nr ? m->nr_rsrp : m->lte_rsrp);
                if (!(nr ? m->nr_rsrp : m->lte_rsrp)) snprintf(rsrp, sizeof rsrp, "-");
                snprintf(sinr, sizeof sinr, "%s", signal_value_present(nr ? m->nr_snr : m->lte_snr)
                                                  ? (nr ? m->nr_snr : m->lte_snr) : "-");
                if (!strcmp(sinr, "-") && m->rsrq[0]) {   /* a modem that reports no SINR (TopFlow's 4G modules) */
                    qlab = "RSRQ";
                    snprintf(sinr, sizeof sinr, "%s", m->rsrq);
                }
                if (nr && !strcmp(m->id, "5G") && d.nr_band[0])
                    snprintf(band, sizeof band, "%s", d.nr_band);
                else if (!strncmp(m->band, "LTE BAND ", 9))
                    snprintf(band, sizeof band, "B%s", m->band + 9);
                else
                    snprintf(band, sizeof band, "%s", m->band[0] ? m->band : "-");
                if (m->mode == 2)                                             { st = "已关闭"; stc = "muted"; }
                else if (m->mode == 1)                                        { st = "仅短信"; stc = "q-mid"; }
                else if (strstr(m->wwan, "connected") && !strstr(m->wwan, "dis")) { st = "在线"; stc = "ok"; }
                else if (!m->sim_state[0] || strstr(m->sim_state, "absent") || strstr(m->sim_state, "no_sim"))
                                                                              { st = "无卡"; stc = "muted"; }
                else                                                          { st = "未连接"; stc = "q-mid"; }
                fmt_speed_u(rx, sizeof rx, m->rx_speed, g_speed_bits);
                fmt_speed_u(tx, sizeof tx, m->tx_speed, g_speed_bits);
                html_esc(oper, sizeof oper, m->oper[0] ? m->oper : "--");
                if (m->has_temp) snprintf(temp, sizeof temp, "%d°", m->temp);
                else             snprintf(temp, sizeof temp, "--");
                /* the card in use (switched on the MU5252 page): the modules' tray SIM / built-in card, the 5G's slot */
                if (!strcmp(m->id, "5G"))
                    cardtag = !d.sim_dual ? "" : d.sim_slot == 2 ? "<span class='mcard'>卡 2</span>" : "<span class='mcard'>卡 1</span>";
                else
                    cardtag = m->card_sw >= 0 ? "<span class='mcard'>切卡中</span>" :
                              m->card == 1 ? "<span class='mcard'>内置卡</span>" :
                              m->card == 0 ? "<span class='mcard'>实体卡</span>" : "";
                o += snprintf(s_modemcards + o, sizeof s_modemcards - o,
                    "<div class='mrow'><div class='mh'><span class='chip %s'>%s</span>"
                    "<span class='mo'>%s</span>%s<span class='mst %s'>%s</span></div>"
                    "<div class='mm'><span class='ml'>%s</span><b class='%s'>%s</b>"
                    "<span class='ml ml2'>%s</span><b>%s</b><span class='mb'>%s · %s</span></div>"
                    "<div class='mr'><span class='acc'>↓</span>%s <span class='acc2'>↑</span>%s</div></div>",
                    nr ? "g5" : "g4", m->id, oper, cardtag, stc, st,
                    nr ? "NR" : "RSRP", signal_rsrp_class(rsrp), rsrp, qlab, sinr, band, temp, rx, tx);
            }
            if (o < (int)sizeof s_modemcards)
                snprintf(s_modemcards + o, sizeof s_modemcards - o, "</div>");
        }
#ifdef DEVUI_PLAIN_OPENWRT
        /* the MU5252 page: the three lines' cards (and 4G1/4G2 work mode: data / sms / off), each switched by two
         * taps and greyed while a switch runs, with this month's traffic on the card in use; then the month through
         * the aggregation */
        {
            static const char *const ln_id[3] = { "5G", "4G2", "4G1" };
            int o = snprintf(s_tfcards, sizeof s_tfcards,
                             "<div class='card'><div class='title'>切卡与开关<span class='sub'>点两次切换</span></div>");
            for (int pass = 0; pass < 3 && o < (int)sizeof s_tfcards; pass++) {
                int line = pass == 0 ? 0 : pass == 1 ? 2 : 1;   /* shown 5G, 4G1, 4G2 */
                const devui_modem_t *m = NULL;
                char used[24], lab0[40], lab1[40], cls0[24], cls1[24], key0[8], key1[8];
                const char *sval, *chip = line == 0 ? "g5" : "g4";
                int cur, sw, v0 = line == 0 ? 1 : 0, v1 = line == 0 ? 2 : 1, present;
                int mcur = -1, msw = 0;
                for (int k = 0; k < d.modem_n; k++)
                    if (!strcmp(d.modem[k].id, ln_id[line])) m = &d.modem[k];
                present = m != NULL;
                if (line == 0) {
                    cur = d.sim_dual ? (d.sim_slot == 2 ? 2 : 1) : -1;
                    sw = g_simslot_pending > 0;
                    if (sw) cur = g_simslot_pending;
                } else {
                    cur = m ? m->card : -1;
                    /* pending: held while the device says a switch runs, else for 15 s after the tap */
                    if (g_tfcard_pend[line] >= 0 && !(m && m->card_sw >= 0) && tnow - g_tfcard_pend_at[line] > 15000)
                        g_tfcard_pend[line] = -1;
                    sw = (m && m->card_sw >= 0) || g_tfcard_pend[line] >= 0;
                    if (sw) cur = m && m->card_sw >= 0 ? m->card_sw : g_tfcard_pend[line];
                    if (g_tfmode_pend[line] >= 0) {
                        if ((m && m->mode == g_tfmode_pend[line]) || tnow - g_tfmode_pend_at[line] > 25000)
                            g_tfmode_pend[line] = -1;
                    }
                    msw = g_tfmode_pend[line] >= 0;
                    mcur = msw ? g_tfmode_pend[line] : (m ? m->mode : -1);
                }
                g_tfcard_cur[line] = cur;
                g_tfcard_dis[line] = sw || msw || mcur == 2 || cur < 0 || !present;
                g_tfmode_cur[line] = mcur;
                g_tfmode_dis[line] = line == 0 || sw || msw || mcur < 0 || !present;
                if (m && m->usage_ok) {
                    char b[20];
                    fmt_bytes(b, sizeof b, (long)(m->usage_rx + m->usage_tx));
                    snprintf(used, sizeof used, "本月 %s", b);
                } else snprintf(used, sizeof used, "本月 —");
                if (!present) sval = "未接入";
                else if (sw || msw) sval = "切换中…";
                else if (line == 0) sval = cur < 0 ? "单卡" : (cur == 2 ? "当前卡 2" : "当前卡 1");
                else if (mcur == 2) sval = "已关闭";
                else if (mcur == 1) sval = cur == 1 ? "仅短信 · 内置卡" : cur == 0 ? "仅短信 · 实体卡" : "仅短信";
                else sval = cur < 0 ? "读取中" : (cur == 1 ? "当前内置卡" : "当前实体卡");
                o += snprintf(s_tfcards + o, sizeof s_tfcards - o,
                              "<div class='tfline'><div class='srow'><span><span class='chip %s'>%s</span>"
                              "<span class='tfu'>%s</span></span><span class='sval'>%s</span></div>",
                              chip, ln_id[line], used, sval);
                if (o >= (int)sizeof s_tfcards) break;
                if (line == 0 && !d.sim_dual) {       /* one SIM slot: nothing to switch */
                    o += snprintf(s_tfcards + o, sizeof s_tfcards - o, "</div>");
                    continue;
                }
                snprintf(key0, sizeof key0, "%d:%d", line, v0);
                snprintf(key1, sizeof key1, "%d:%d", line, v1);
                snprintf(lab0, sizeof lab0, "%s", line == 0 ? "卡 1" : "实体卡");
                snprintf(lab1, sizeof lab1, "%s", line == 0 ? "卡 2" : "内置卡");
                snprintf(cls0, sizeof cls0, "%s", cur == v0 ? " seg-on" : "");
                snprintf(cls1, sizeof cls1, "%s", cur == v1 ? " seg-on" : "");
                if (!g_tfcard_dis[line] && tnow < g_tfcard_arm_until) {
                    if (!strcmp(g_tfcard_arm, key0)) { snprintf(lab0, sizeof lab0, "再点一次"); snprintf(cls0, sizeof cls0, " seg-arm"); }
                    if (!strcmp(g_tfcard_arm, key1)) { snprintf(lab1, sizeof lab1, "再点一次"); snprintf(cls1, sizeof cls1, " seg-arm"); }
                }
                if (o >= (int)sizeof s_tfcards) break;
                if (g_tfcard_dis[line])
                    o += snprintf(s_tfcards + o, sizeof s_tfcards - o,
                                  "<div class='seg seg2 seg-dis'><span class='segc%s'>%s</span><span class='segc%s'>%s</span></div>",
                                  cls0, lab0, cls1, lab1);
                else
                    o += snprintf(s_tfcards + o, sizeof s_tfcards - o,
                                  "<div class='seg seg2'><a href='act:tfcard:%s' class='segc%s'>%s</a>"
                                  "<a href='act:tfcard:%s' class='segc%s'>%s</a></div>",
                                  key0, cls0, lab0, key1, cls1, lab1);
                if (line != 0 && mcur >= 0 && o < (int)sizeof s_tfcards) {
                    static const char *const mnames[3] = { "数据", "仅短信", "关闭" };
                    char ml[3][24], mc[3][24], mk[3][8];
                    for (int j = 0; j < 3; j++) {
                        snprintf(mk[j], sizeof mk[j], "%d:%d", line, j);
                        snprintf(ml[j], sizeof ml[j], "%s", mnames[j]);
                        snprintf(mc[j], sizeof mc[j], "%s", mcur == j ? " seg-on" : "");
                        if (!g_tfmode_dis[line] && tnow < g_tfmode_arm_until && !strcmp(g_tfmode_arm, mk[j])) {
                            snprintf(ml[j], sizeof ml[j], "再点一次");
                            snprintf(mc[j], sizeof mc[j], " seg-arm");
                        }
                    }
                    if (g_tfmode_dis[line])
                        o += snprintf(s_tfcards + o, sizeof s_tfcards - o,
                                      "<div class='seg seg3 tfmode seg-dis'><span class='segc%s'>%s</span>"
                                      "<span class='segc%s'>%s</span><span class='segc%s'>%s</span></div>",
                                      mc[0], ml[0], mc[1], ml[1], mc[2], ml[2]);
                    else
                        o += snprintf(s_tfcards + o, sizeof s_tfcards - o,
                                      "<div class='seg seg3 tfmode'><a href='act:tfmode:%s' class='segc%s'>%s</a>"
                                      "<a href='act:tfmode:%s' class='segc%s'>%s</a>"
                                      "<a href='act:tfmode:%s' class='segc%s'>%s</a></div>",
                                      mk[0], mc[0], ml[0], mk[1], mc[1], ml[1], mk[2], mc[2], ml[2]);
                }
                if (o < (int)sizeof s_tfcards) o += snprintf(s_tfcards + o, sizeof s_tfcards - o, "</div>");
            }
            if (o < (int)sizeof s_tfcards) o += snprintf(s_tfcards + o, sizeof s_tfcards - o, "</div>");
            if (o < (int)sizeof s_tfcards) {
                char b[20] = "—";
                if (d.agg_usage_ok) fmt_bytes(b, sizeof b, (long)(d.agg_usage_rx + d.agg_usage_tx));
                snprintf(s_tfcards + o, sizeof s_tfcards - o,
                         "<div class='card'><div class='srow'><span>本月走聚合</span><span class='sval'>%s</span></div>"
                         "<div class='sec tfsec'>内置卡由云卡服务开通，不在服务区会一直搜网</div></div>", b);
            }
        }
#endif

        if (d.agg_present) {
            int o = 0;
            if (g_agg_on == 0)
                snprintf(s_aggstate, sizeof s_aggstate, "已关闭 · 多链路负载均衡");
            else if (d.agg_online)
                snprintf(s_aggstate, sizeof s_aggstate, "在线 · %d/%d 条链路", d.agg_paths_online, d.agg_paths);
            else
                snprintf(s_aggstate, sizeof s_aggstate, "连接中 · %d/%d 条链路", d.agg_paths_online, d.agg_paths);
            if ((int32_t)(tnow - g_agg_armed_until) < 0)
                snprintf(s_aggstate, sizeof s_aggstate, "再点一次关闭聚合");
            if (g_agg_on == 0) snprintf(s_aggsum, sizeof s_aggsum, "已关闭");
            else               snprintf(s_aggsum, sizeof s_aggsum, "%d/%d 在线", d.agg_paths_online, d.agg_paths);
            for (int k = 0; g_agg_on != 0 && k < d.agg_path_n && o < (int)sizeof s_aggpaths; k++) {
                const devui_agg_path_t *a = &d.agg_path[k];
                char lab[24], lat[16], loss[16];
                html_esc(lab, sizeof lab, a->label);
                if (a->latency_ms < 0 && a->loss_pct < 0) {
                    /* no latency / loss reported (the stock backend keeps them to itself): the state only */
                    o += snprintf(s_aggpaths + o, sizeof s_aggpaths - o,
                        "<div class='aggp'><span class='ad %s'></span><span class='an'>%s</span>"
                        "<span class='av'>%s</span></div>", a->online ? "on" : "off", lab, a->online ? "在线" : "离线");
                    continue;
                }
                if (a->latency_ms >= 0) snprintf(lat, sizeof lat, "%.0f ms", a->latency_ms);
                else                    snprintf(lat, sizeof lat, "-- ms");
                if (a->loss_pct >= 0)   snprintf(loss, sizeof loss, "%.1f%%", a->loss_pct);
                else                    snprintf(loss, sizeof loss, "--");
                o += snprintf(s_aggpaths + o, sizeof s_aggpaths - o,
                    "<div class='aggp'><span class='ad %s'></span><span class='an'>%s</span>"
                    "<span class='av'>%s<span class='muted'> · 丢包 </span>%s</span></div>",
                    a->online ? "on" : "off", lab, lat, loss);
            }
            /* the stock backend: what ZTE's cloud says is left (and used today) */
            if (d.agg_quota_ok && o < (int)sizeof s_aggpaths) {
                char rb[20], tb[20] = "—";
                fmt_bytes(rb, sizeof rb, (long)d.agg_residual);
                if (d.agg_today >= 0) fmt_bytes(tb, sizeof tb, (long)d.agg_today);
                o += snprintf(s_aggpaths + o, sizeof s_aggpaths - o,
                    "<div class='srow aggq'><span>原厂聚合剩余</span><span class='sval'>%s<span class='muted'> · 今日 </span>%s</span></div>",
                    rb, tb);
            }
        }

        if (d.cool_present) {
            static const struct { const char *v, *lab; } fans[3] = {
                { "automatic", "原厂" }, { "custom", "曲线" }, { "always_on", "常开" } };
            static const struct { const char *v, *lab; } liqs[3] = {
                { "automatic", "自动" }, { "low", "低档" }, { "high", "高档" } };
            int o = snprintf(s_fanseg, sizeof s_fanseg, "<div class='seg seg3'>");
            for (int k = 0; k < 3; k++)
                o += snprintf(s_fanseg + o, sizeof s_fanseg - o, "<a href='act:fan:%s' class='segc%s'>%s</a>",
                              fans[k].v, !strcmp(g_fan_mode, fans[k].v) ? " seg-on" : "", fans[k].lab);
            snprintf(s_fanseg + o, sizeof s_fanseg - o, "</div>");
            o = snprintf(s_liqseg, sizeof s_liqseg, "<div class='seg seg3'>");
            for (int k = 0; k < 3; k++)
                o += snprintf(s_liqseg + o, sizeof s_liqseg - o, "<a href='act:liq:%s' class='segc%s'>%s</a>",
                              liqs[k].v, !strcmp(g_liq_mode, liqs[k].v) ? " seg-on" : "", liqs[k].lab);
            snprintf(s_liqseg + o, sizeof s_liqseg - o, "</div>");
            snprintf(s_fanstate, sizeof s_fanstate, "%d%% · %d°C", d.fan_pct, d.fan_temp);
            if (d.liquid_active) snprintf(s_liqstate, sizeof s_liqstate, "运行中 · %d%%", d.liquid_pct);
            else                 snprintf(s_liqstate, sizeof s_liqstate, "待机");
        }

        {   /* CPU and per-modem temperatures, two per row */
            int o = snprintf(s_temps, sizeof s_temps, "<table class='grid2'><tr><td class='gl'>CPU <b>%ld°</b></td>",
                             d.cpu_temp);
            for (int k = 0; k < d.modem_n; k++) {
                char v[12];
                if (d.modem[k].has_temp) snprintf(v, sizeof v, "%d°", d.modem[k].temp);
                else                     snprintf(v, sizeof v, "--");
                o += snprintf(s_temps + o, sizeof s_temps - o, "%s<td%s>%s <b>%s</b></td>",
                              (k + 1) % 2 == 0 ? "</tr><tr>" : "", (k + 1) % 2 == 0 ? " class='gl'" : "",
                              d.modem[k].id, v);
            }
            if ((d.modem_n + 1) % 2) o += snprintf(s_temps + o, sizeof s_temps - o, "<td></td>");
            snprintf(s_temps + o, sizeof s_temps - o, "</tr></table>");
        }

        snprintf(s_ccextra, sizeof s_ccextra,
            "<div class='cc-grid cc2'>"
            "<a href='act:agg' class='ccb %s'><span class='ccc' id='cc-agg'></span><span class='ccl'>%s</span></a>"
            "<a href='act:fanon' class='ccb %s'><span class='ccc' id='cc-fan'></span><span class='ccl'>风扇常开</span></a>"
            "<a href='act:liqon' class='ccb %s'><span class='ccc' id='cc-liq'></span><span class='ccl'>液冷</span></a>"
#ifdef DEVUI_PLAIN_OPENWRT
            "<a href='act:wifiqr' class='ccb'><span class='ccc' id='cc-qr'></span><span class='ccl'>Wi-Fi 码</span></a>"
#endif
            "</div>",
            g_dial.agg_on ? "on" : "off",
            (int32_t)(tnow - g_agg_armed_until) < 0 ? "再点一次" : "聚合",
            g_dial.fan_on ? "on" : "off", g_dial.liq_on ? "on" : "off");
    }

    int connected = strstr(d.wan_status, "connect") != NULL;
    int wifi_master = (g_w24 == 1 || g_w5 == 1 || g_w6 == 1);
    /* the 6 GHz switch is there only when a radio is on that band */
    static char s_w6row[420];
    s_w6row[0] = 0;
    if (g_w6 >= 0)
        snprintf(s_w6row, sizeof s_w6row,
            "<div class=\"row\"><span class=\"lab\">6 GHz<span class=\"st\">%s</span></span>"
            "<span class=\"ctrl\"><a href=\"act:wifi6\" class=\"sw %s\"><span class=\"kn\"></span></a></span></div>",
            g_w6 == 1 && arm_is("wifi6", now_ms) ? wifi_ask_text() : g_w6 ? "已开启" : "已关闭",
            g_w6 != 1 ? "off" : arm_is("wifi6", now_ms) ? "on ask" : "on");
    /* the devices on the home page; on the U60 a tap on them goes to the Wi-Fi's QR code (home_wifi_tap) */
    static char s_homecli[200];
    {
        int off = wifi_known_off() && !d.wifi_waking && !atoi(s_clients);   /* (a device on USB still counts) */
        int link = 0;
#ifdef DEVUI_PLAIN_OPENWRT
        link = !dev_is_tf();
#endif
        snprintf(s_homecli, sizeof s_homecli, "<%s><span id=\"home-wifi\" class=\"ico-wifi\"></span>%s%s</%s>",
                 link ? "a href=\"act:homewifi\" class=\"hf hcl\"" : "span class=\"hf\"",
                 off ? "已关闭" : s_clients, off ? "" : " 台", link ? "a" : "span");
    }
    int i = 0;
    t[i++] = (struct kv){ "STATUSBAR", s_sbar };
    t[i++] = (struct kv){ "DOTS", g_lock_state == 1 ? "" : s_dots };   /* the lock badge sits there */
    t[i++] = (struct kv){ "SIGBARS", "" };
    t[i++] = (struct kv){ "TIME", s_time };        t[i++] = (struct kv){ "BAT", s_bat };
    t[i++] = (struct kv){ "DATE", s_date };
    t[i++] = (struct kv){ "OPER", s_oper };        t[i++] = (struct kv){ "NETTYPE", d.net_type };
    t[i++] = (struct kv){ "BAND", d.band };        t[i++] = (struct kv){ "WAN", connected ? "已连接" : "未连接" };
    t[i++] = (struct kv){ "RSRP", s_rsrp };        t[i++] = (struct kv){ "RSRP_W", w_rsrp };
    t[i++] = (struct kv){ "RSRQ", s_rsrq };        t[i++] = (struct kv){ "RSRQ_W", w_rsrq };
    t[i++] = (struct kv){ "SINR", s_sinr };        t[i++] = (struct kv){ "SINR_W", w_sinr };
    t[i++] = (struct kv){ "BW", s_bw };            t[i++] = (struct kv){ "BW_W", w_bw };
    t[i++] = (struct kv){ "CELLID", s_cellid };    t[i++] = (struct kv){ "PCI", s_pci };
    t[i++] = (struct kv){ "TA", s_ta };            t[i++] = (struct kv){ "TADIST", s_tadist };
    t[i++] = (struct kv){ "SIGDETAILCARDS", s_signalcards };
    t[i++] = (struct kv){ "CELLBTN", g_show_cellid ? "隐藏" : "显示" };
    t[i++] = (struct kv){ "HOMECLIENTS", s_homecli };
    t[i++] = (struct kv){ "CLIENTS", s_clients };  t[i++] = (struct kv){ "UPTIME", s_up };
    t[i++] = (struct kv){ "RXSPEED", s_rxs };      t[i++] = (struct kv){ "TXSPEED", s_txs };
    t[i++] = (struct kv){ "RXBYTES", s_rxb };      t[i++] = (struct kv){ "TXBYTES", s_txb };
    t[i++] = (struct kv){ "USEDTOTAL", s_totb };
    t[i++] = (struct kv){ "CPU", s_cpu };          t[i++] = (struct kv){ "MEM", s_mem };
    t[i++] = (struct kv){ "QCI", s_qci };          t[i++] = (struct kv){ "AMBR", s_ambr };
    t[i++] = (struct kv){ "SSID", s_ssid };        t[i++] = (struct kv){ "KEY", s_key };
    t[i++] = (struct kv){ "SSIDW", s_ssidw };      t[i++] = (struct kv){ "KEYW", s_keyw };
    const char *enc_disp = !strcmp(d.wifi_enc, "none") ? "开放（无密码）" :
                           !strcmp(d.wifi_enc, "owe") ? "OWE（加密，无密码）" :
                           !strcmp(d.wifi_enc, "psk2") ? "WPA2" :
                           !strcmp(d.wifi_enc, "sae-mixed") ? "WPA2/WPA3" :
                           !strcmp(d.wifi_enc, "sae") ? "WPA3" :
                           (d.wifi_enc[0] ? d.wifi_enc : "-");
    t[i++] = (struct kv){ "ENC", enc_disp };
    t[i++] = (struct kv){ "MODEL", s_model };      t[i++] = (struct kv){ "FW", s_fw };
    t[i++] = (struct kv){ "PAGE", s_page };        t[i++] = (struct kv){ "NPAGES", s_np };
    t[i++] = (struct kv){ "CARRIERS", s_carriers }; t[i++] = (struct kv){ "GEN", s_gen };
    t[i++] = (struct kv){ "SIGNALCARDS", s_sigcards };
    t[i++] = (struct kv){ "SIGGAUGES", s_siggauges };
    t[i++] = (struct kv){ "NEIGHBORCARDS", s_neighborcards };
    t[i++] = (struct kv){ "GENCLASS", genc };
    t[i++] = (struct kv){ "THEME", theme_body_class() };
    t[i++] = (struct kv){ "SHEETCLASS", g_sheet ? "sheet" : "" };   /* opened by an edge pull */
    t[i++] = (struct kv){ "BATCLASS", bat_tone(d.bat_percent) == 2 ? "low" : bat_tone(d.bat_percent) ? "warn" : "" };
    t[i++] = (struct kv){ "KEYBTN", g_show_key ? "隐藏密码" : "显示密码" };
    t[i++] = (struct kv){ "KEYREV", keyless ? "" : g_show_key ? "<a href=\"act:revealkey\" class=\"rev\">隐藏密码</a>"
                                                             : "<a href=\"act:revealkey\" class=\"rev\">显示密码</a>" };
    t[i++] = (struct kv){ "ADBCLASS", adb_on ? "on" : "off" };
    t[i++] = (struct kv){ "ADBSTATE", adb_state };
    t[i++] = (struct kv){ "USBPWRCLASS", usb_reverse ? "on" : "off" };
    t[i++] = (struct kv){ "USBPWRSTATE", usb_pwr_state };
    t[i++] = (struct kv){ "USBNETCLASS", usb_net_on ? "on" : "off" };
    t[i++] = (struct kv){ "USBNETSTATE", usb_net_state };
    /* the firmware updater of plain OpenWrt: a line on the home page and a card on the system page while an update
     * is on offer, being installed or waiting for a restart */
    static char s_otacard[420];
    const char *otahint = "";
    s_otacard[0] = 0;
#ifdef DEVUI_PLAIN_OPENWRT
    if (d.ota_pending[0]) {
        otahint = "<a href=\"act:update\" class=\"hf acc\">更新待重启</a>";
        snprintf(s_otacard, sizeof s_otacard, "<a href=\"act:otaapply\" class=\"card updbtn acc\">%s</a>",
                 now_ms < g_ota_confirm_until ? "再点一次重启" : "新固件已装好 · 点按重启");
    } else if (!strcmp(d.ota_state, "rebooting")) {
        otahint = "<a href=\"act:update\" class=\"hf acc\">正在重启</a>";
        snprintf(s_otacard, sizeof s_otacard, "<div class=\"card updbtn acc\">新固件已装好 · 正在重启</div>");
    } else if (!strcmp(d.ota_state, "downloading") || !strcmp(d.ota_state, "installing") ||
               (now_ms < g_ota_hold_until && !strcmp(d.ota_state, "available"))) {
        otahint = "<a href=\"act:update\" class=\"hf acc\">正在更新</a>";
        snprintf(s_otacard, sizeof s_otacard, "<div class=\"card updbtn acc\">%s</div>",
                 !strcmp(d.ota_state, "installing") ? "正在安装新固件" : "正在下载新固件");
    } else if (!strcmp(d.ota_state, "available") && d.ota_wipe) {
        /* another channel / kernel line: the settings are not kept, and the updater installs it only when that is
         * confirmed on the web page (rpcd update refuses it without confirm_wipe) - no button here */
        otahint = "<a href=\"act:update\" class=\"hf acc\">有新固件</a>";
        snprintf(s_otacard, sizeof s_otacard, "<div class=\"card updbtn acc\">新固件 %.24s<br>请前往网页端确认更新</div>",
                 !strncmp(d.ota_new, "mu5250-openwrt-", 15) ? d.ota_new + 15 : d.ota_new);
    } else if (!strcmp(d.ota_state, "available")) {
        otahint = "<a href=\"act:update\" class=\"hf acc\">有新固件</a>";
        if (now_ms < g_ota_confirm_until)
            snprintf(s_otacard, sizeof s_otacard, "<a href=\"act:otaupdate\" class=\"card updbtn acc\">再点一次 · 装好后立即重启</a>");
        else   /* the release by its date: "mu5250-openwrt-2026-11-12-5" is too long for the card */
            snprintf(s_otacard, sizeof s_otacard, "<a href=\"act:otaupdate\" class=\"card updbtn acc\">新固件 %.24s · 点按更新</a>",
                     !strncmp(d.ota_new, "mu5250-openwrt-", 15) ? d.ota_new + 15 : d.ota_new);
    }
    g_ota_wipe = d.ota_wipe;
#endif
    if (d.wifi_waking) otahint = "<span class=\"hf\">Wi-Fi 正在恢复</span>";   /* a few seconds, then the update's again */
    t[i++] = (struct kv){ "OTAHINT", otahint };
    t[i++] = (struct kv){ "OTACARD", s_otacard };
    t[i++] = (struct kv){ "OTANOTE", d.ota_rolled_back ? "<div class=\"card otanote\">更新没有成功，已退回原版本，设置没有丢</div>" : "" };

    /* plain OpenWrt: this month's traffic on the home page, the SIM page, writing a message */
    static char s_usedlab[16], s_simhint[96], s_simtitle[48], s_simdots[640], s_simmsg[96], s_simpad[2400];
    static char s_cmpnum[64], s_cmptext[1100], s_kbd[4200], s_smsnew[160];
    /* today's traffic beside this month's, in the same card (u60pro-cell r38); a service without it: the card as before */
    static char s_factcls[8], s_todayfact[160], s_fact2l[16], s_fact2v[16], s_wifiqr[1800];
    static char s_homeplan[160];
    const char *usedcls = "";
    s_homeplan[0] = 0;
    static char s_wifiedit[900], s_wfencseg[512], s_wfssid[700], s_wfkey[900], s_wfkbd[4200];
    snprintf(s_usedlab, sizeof s_usedlab, "本次已用");
    s_factcls[0] = s_todayfact[0] = s_wifiqr[0] = 0;
    snprintf(s_fact2l, sizeof s_fact2l, "已运行");
    snprintf(s_fact2v, sizeof s_fact2v, "%s", s_upshort);
    s_simhint[0] = s_simtitle[0] = s_simdots[0] = s_simmsg[0] = s_simpad[0] = 0;
    s_cmpnum[0] = s_cmptext[0] = s_kbd[0] = s_smsnew[0] = 0;
    s_wifiedit[0] = s_wfencseg[0] = s_wfssid[0] = s_wfkey[0] = s_wfkbd[0] = 0;
#ifdef DEVUI_PLAIN_OPENWRT
    if (d.usage_ok) {
        /* down, up, and both together (the home page shows the total; the web pages have each) */
        double b[3] = { d.usage_rx, d.usage_tx, d.usage_rx + d.usage_tx };
        char *o[3] = { s_rxb, s_txb, s_totb };
        snprintf(s_usedlab, sizeof s_usedlab, "本月已用");
        for (int k = 0; k < 3; k++) {
            if (b[k] >= 1073741824.0) snprintf(o[k], 16, "%.2f GB", b[k] / 1073741824.0);
            else                      snprintf(o[k], 16, "%.1f MB", b[k] / 1048576.0);
        }
        if (d.usage_today_ok) {
            char tb[16];
            fmt_day_bytes(tb, sizeof tb, d.usage_today_rx + d.usage_today_tx);
            snprintf(s_factcls, sizeof s_factcls, " f2");
            snprintf(s_todayfact, sizeof s_todayfact,
                     "<td class='fcol fday'><span class='fk'>本日已用</span><span class='fv'>%s</span></td>", tb);
            if (d.usage_limit > 0) {   /* a plan: today's count moves over, the run time is on the system page */
                snprintf(s_fact2l, sizeof s_fact2l, "本日已用");
                snprintf(s_fact2v, sizeof s_fact2v, "%s", tb);
            }
        }
        if (d.usage_limit > 0) {       /* what is left of it, and the days until the count starts again */
            double used = d.usage_rx + d.usage_tx, left = d.usage_limit - used;
            int days = days_to_reset(time(NULL), d.usage_reset_day);
            usedcls = left <= 0 ? " fbad" : d.usage_warn_pct > 0 && used * 100 >= d.usage_limit * d.usage_warn_pct ? " fwarn" : "";
            snprintf(s_usedlab, sizeof s_usedlab, "%s", d.usage_data_off ? "超量已断网" : left <= 0 ? "已超套餐" : "剩余流量");
            fmt_day_bytes(s_totb, 16, left < 0 ? -left : left);
            snprintf(s_factcls, sizeof s_factcls, " f2");
            /* TOPFLOW's home page keeps its two cards: a line above them, with the modem's name */
            if (d.usage_modem[0]) {
                int o = snprintf(s_homeplan, sizeof s_homeplan, "<span class=\"hf%s\">%s %s", usedcls, d.usage_modem,
                                 d.usage_data_off ? "超量已断网" : left <= 0 ? "已超" : "剩余");
                if (!d.usage_data_off) o += snprintf(s_homeplan + o, sizeof s_homeplan - o, " %s", s_totb);
                if (days > 0) o += snprintf(s_homeplan + o, sizeof s_homeplan - o, " · %d 天", days);
                snprintf(s_homeplan + o, sizeof s_homeplan - o, "</span>");
            }
            if (days > 0)
                snprintf(s_todayfact, sizeof s_todayfact,
                         "<td class='fcol fday'><span class='fk'>距月结日</span><span class='fv'>%d 天</span></td>", days);
            else
                snprintf(s_todayfact, sizeof s_todayfact,
                         "<td class='fcol fday'><span class='fk'>月结日</span><span class='fv'>%d 日</span></td>", d.usage_reset_day);
        }
    }
    snprintf(s_smsnew, sizeof s_smsnew, "<a href='act:smsnew' class='card cmpbtn'><span class='acc'>写短信</span></a>");
    {   /* the SIM: a line on the home page while it waits for a PIN; its page with the keypad */
        const char *st = d.sim_state;
        int pin = !strcmp(st, "pin"), puk = !strcmp(st, "puk");
        if (strcmp(st, g_sim_seen)) {          /* a new state: what was typed belongs to the old one */
            snprintf(g_sim_seen, sizeof g_sim_seen, "%s", st);
            sim_entry_clear();
            g_sim_busy_until = 0;
        }
        if (pin || puk || !strcmp(st, "blocked"))
            snprintf(s_simhint, sizeof s_simhint, "<a href=\"act:sub:simpin.html\" class=\"hf simhint\">%s</a>",
                     pin ? "SIM 需要 PIN" : puk ? "SIM 需要 PUK" : "SIM 已锁死");
        snprintf(s_simtitle, sizeof s_simtitle, "%s",
                 pin ? "输入 SIM 卡 PIN" : puk ? (g_sim_stage ? "设置新的 PIN" : "输入 PUK 码") :
                 !strcmp(st, "ready") ? "SIM 卡已解锁" : !strcmp(st, "blocked") ? "SIM 卡已锁死" :
                 !strcmp(st, "absent") ? "未插 SIM 卡" : "SIM 卡");
        if (pin || puk) {
            int n = (int)strlen(g_sim_entry), slots = puk && !g_sim_stage ? 8 : (n > 4 ? n : 4);
            int o = snprintf(s_simdots, sizeof s_simdots, "<div class='pin-slots%s'>", slots > 4 ? " tight" : "");
            for (int k = 0; k < slots; k++)
                o += snprintf(s_simdots + o, sizeof s_simdots - o, k < n ? "<span class='ps'><span class='dot'></span></span>"
                              : "<span class='ps'><span class='ring'><span class='ri'></span></span></span>");
            snprintf(s_simdots + o, sizeof s_simdots - o, "</div><a href='act:spin:del' class='pin-del'>删除</a>");
            if (now_ms < g_sim_busy_until) snprintf(s_simmsg, sizeof s_simmsg, "<div class='sim-left'>正在验证</div>");
            else {
                int left = puk ? d.sim_puk_retries : d.sim_pin_retries;
                if (left >= 0) snprintf(s_simmsg, sizeof s_simmsg, "<div class='sim-left'>剩余 %d 次</div>", left);
            }
            o = snprintf(s_simpad, sizeof s_simpad, "<div class='keypad'>");
            for (int r = 0; r < 4; r++) {
                o += snprintf(s_simpad + o, sizeof s_simpad - o, "<div class='kprow'>");
                for (int c = 0; c < 3; c++) {
                    int k = r * 3 + c + 1;
                    if (k <= 9) o += snprintf(s_simpad + o, sizeof s_simpad - o,
                                              "<span class='kpcell'><a href='act:spin:%d' class='kp'>%d</a></span>", k, k);
                    else if (k == 10) o += snprintf(s_simpad + o, sizeof s_simpad - o, "<span class='kpcell'></span>");
                    else if (k == 11) o += snprintf(s_simpad + o, sizeof s_simpad - o,
                                                    "<span class='kpcell'><a href='act:spin:0' class='kp'>0</a></span>");
                    else o += snprintf(s_simpad + o, sizeof s_simpad - o,
                                       "<span class='kpcell'><a href='act:spin:ok' class='kp kpx'>%s</a></span>",
                                       puk && !g_sim_stage ? "下一步" : "确定");
                }
                o += snprintf(s_simpad + o, sizeof s_simpad - o, "</div>");
            }
            snprintf(s_simpad + o, sizeof s_simpad - o, "</div>");
        }
    }
    {   /* writing a message: the two fields, the keyboard of the field written to */
        char esc[700];
        const char *caret = "<span class='acc'>|</span>";
        html_esc(esc, sizeof esc, g_cmp_num);
        snprintf(s_cmpnum, sizeof s_cmpnum, "%s%s", g_cmp_num[0] ? esc : "", g_cmp_field == 0 ? caret : "");
        if (!g_cmp_num[0] && g_cmp_field != 0) snprintf(s_cmpnum, sizeof s_cmpnum, "<span class='cmpph'>号码</span>");
        {
            size_t l = strlen(g_cmp_text);
            const char *tail = l > 120 ? g_cmp_text + l - 120 : g_cmp_text;
            html_esc(esc, sizeof esc, tail);
            if (!g_cmp_text[0] && g_cmp_field != 1) snprintf(s_cmptext, sizeof s_cmptext, "<span class='cmpph'>内容</span>");
            else snprintf(s_cmptext, sizeof s_cmptext, "%s%s%s", l > 120 ? "…" : "", esc, g_cmp_field == 1 ? caret : "");
        }
        int o = snprintf(s_kbd, sizeof s_kbd, "<div class='kbd'>");
#define KEY(cls, act, lab) (o += snprintf(s_kbd + o, sizeof s_kbd - o, "<a href='act:kb:%s' class='kk%s'>%s</a>", act, cls, lab))
#define ROWS() (o += snprintf(s_kbd + o, sizeof s_kbd - o, "<div class='kbr'>"))
#define ROWE() (o += snprintf(s_kbd + o, sizeof s_kbd - o, "</div>"))
        if (g_cmp_field == 0) {                 /* the number: a dial pad */
            static const char *pad = "123456789+0";
            for (int r = 0; r < 4; r++) {
                ROWS();
                for (int c = 0; c < 3; c++) {
                    int k = r * 3 + c;
                    if (k < 11) { char a[8], lab[4]; snprintf(a, sizeof a, "x%02x", pad[k]); snprintf(lab, sizeof lab, "%c", pad[k]); KEY(" kn", a, lab); }
                    else KEY(" kn", "del", "删除");
                }
                ROWE();
            }
            ROWS(); KEY(" kn2", "next", "下一步"); ROWE();
        } else {
            o += kbd_html(s_kbd + o, sizeof s_kbd - o, "kb", g_cmp_layer, "send", now_ms < g_cmp_sending_until ? "发送中" : "发送", 0);
        }
#undef KEY
#undef ROWS
#undef ROWE
        snprintf(s_kbd + o, sizeof s_kbd - o, "</div>");
    }
    {   /* Wi-Fi quick encryption switcher + edit page (wifi.html & wifiedit.html) */
        /* OWE has a cell only while the hotspot is on it: it is set on the web page, from here one can go back to it
         * before anything is saved, or away */
        static const struct { const char *v, *lab; } encs[5] = {
            { "none", "开放" }, { "owe", "OWE" }, { "psk2", "WPA2" }, { "sae-mixed", "混合" }, { "sae", "WPA3" } };
        const char *cur_enc = wifi_enc_norm(d.wifi_enc);
        int owe = !strcmp(cur_enc, "owe"), ask = arm_is("wifienc:none", now_ms) && strcmp(cur_enc, "none");
        int o = snprintf(s_wifiedit, sizeof s_wifiedit, "<div class='wfbar'><div class='seg seg%d wfseg'>", owe ? 5 : 4);
        for (int k = 0; k < 5; k++) {
            if (k == 1 && !owe) continue;
            o += snprintf(s_wifiedit + o, sizeof s_wifiedit - o,
                          "<a href='act:wifienc:%s' class='segc%s'>%s</a>",
                          encs[k].v, !strcmp(cur_enc, encs[k].v) ? " seg-on" : !k && ask ? " seg-ask" : "",
                          !k && ask ? "再点一次" : encs[k].lab);
        }
        snprintf(s_wifiedit + o, sizeof s_wifiedit - o,
                 "</div><table class='wf2'><tr><td class='wf2l'><a href='act:wifiqr' class='wfbtn'><span class='acc'>二维码</span></a></td>"
                 "<td class='wf2r'><a href='act:wifiedit' class='wfbtn'><span class='acc'>修改名称与密码</span></a></td></tr></table></div>");
        wifi_qr_page(s_wifiqr, sizeof s_wifiqr, &d);
        owe = !strcmp(g_wf_enc0, "owe");
        o = snprintf(s_wfencseg, sizeof s_wfencseg, "<div class='seg seg%d wfseg'>", owe ? 5 : 4);
        for (int k = 0; k < 5; k++) {
            if (k == 1 && !owe) continue;
            o += snprintf(s_wfencseg + o, sizeof s_wfencseg - o,
                          "<a href='act:wfenc:%s' class='segc%s'>%s</a>",
                          encs[k].v, !strcmp(g_wf_enc, encs[k].v) ? " seg-on" : "", encs[k].lab);
        }
        snprintf(s_wfencseg + o, sizeof s_wfencseg - o, "</div>");
        /* a name or password longer than its field: smaller, in lines; the end of the password, where one types */
        char esc[660];
        const char *caret = "<span class='acc'>|</span>";
        if (!g_wf_ssid[0])
            snprintf(s_wfssid, sizeof s_wfssid, "%s<span class='cmpph'>请输入名称</span>", g_wf_field == 0 ? caret : "");
        else {
            int big = html_view_text_width_px(g_wf_ssid, 15) <= 216;
            if (big) html_esc(esc, sizeof esc, g_wf_ssid);
            else     html_wrap(esc, sizeof esc, g_wf_ssid, 13, 216, 250, 2, 0);
            snprintf(s_wfssid, sizeof s_wfssid, "%s%s%s%s", big ? "" : "<span class='wfsm'>", esc, big ? "" : "</span>",
                     g_wf_field == 0 ? caret : "");
        }
        if (wifi_enc_keyless(g_wf_enc)) {
            snprintf(s_wfkey, sizeof s_wfkey, "<span class='wfdis'>%s</span>",
                     !strcmp(g_wf_enc, "owe") ? "OWE 无需密码" : "开放热点无需密码");
        } else if (!g_wf_key[0]) {
            snprintf(s_wfkey, sizeof s_wfkey, "%s<span class='cmpph'>请输入密码</span>", g_wf_field == 1 ? caret : "");
        } else {
            char shown[sizeof g_wf_key];
            int big;
            wf_key_shown(shown, sizeof shown, now_ms);
            big = html_view_text_width_px(shown, 15) <= 152;
            if (big) html_esc(esc, sizeof esc, shown);
            else     html_wrap(esc, sizeof esc, shown, 13, 152, 190, 3, WRAP_TAIL);
            snprintf(s_wfkey, sizeof s_wfkey, "%s%s%s%s", big ? "" : "<span class='wfsm'>", esc, big ? "" : "</span>",
                     g_wf_field == 1 ? caret : "");
        }
        ask = arm_is("wfkb:save", now_ms);
        o = snprintf(s_wfkbd, sizeof s_wfkbd, "<div class='kbd'>");
        o += kbd_html(s_wfkbd + o, sizeof s_wfkbd - o, "wfkb", g_wf_layer, "save",
                      now_ms < g_wf_saving_until ? "保存中" : ask ? "再点一次" : "保存", ask);
        snprintf(s_wfkbd + o, sizeof s_wfkbd - o, "</div>");
    }
#endif
    static char s_homeqos[256], s_homesim[128], s_ccsim[900];
    snprintf(s_homeqos, sizeof s_homeqos,
             "<div class=\"home-qos\">QCI <b>%s</b><span class=\"qsep\">·</span>AMBR <b>%s</b></div>",
             s_qci, s_ambr);
    s_homesim[0] = s_ccsim[0] = 0;
#ifdef DEVUI_PLAIN_OPENWRT
    g_sim_dual = d.sim_dual;
    g_sim_slot = d.sim_slot;
    if (d.sim_dual) {
        int cur = (d.sim_slot == 2) ? 2 : 1;
        if (g_simslot_pending > 0) {
            if (d.sim_slot == g_simslot_pending || now_ms > g_simslot_until) g_simslot_pending = 0;
            else cur = g_simslot_pending;
        }
        /* the other card waiting for its second tap; one without a card is paler, and can be taken all the same */
        int ask1 = cur != 1 && !g_simslot_pending && arm_is("simslot:1", now_ms);
        int ask2 = cur != 2 && !g_simslot_pending && arm_is("simslot:2", now_ms);
        int nil1 = !dev_is_tf() && !d.sim1_present, nil2 = !dev_is_tf() && !d.sim2_present;
        snprintf(s_homesim, sizeof s_homesim,
                 "<a href=\"act:sub:control.html\" class=\"hf simchip\">卡 %d</a>", cur);
        snprintf(s_ccsim, sizeof s_ccsim,
                 "<div class=\"card\"><div class=\"srow\"><span>SIM 卡槽</span><span class=\"sval\">%s</span></div>"
                 "<div class=\"seg seg2\">"
                 "<a href=\"act:simslot:1\" class=\"segc%s\">%s</a>"
                 "<a href=\"act:simslot:2\" class=\"segc%s\">%s</a>"
                 "</div></div>",
                 g_simslot_pending ? "切换中…" : ask1 || ask2 ? "<span class='askt'>切换会断网</span>" :
                 (cur == 2 ? "当前卡 2" : "当前卡 1"),
                 cur == 1 ? " seg-on" : ask1 ? " seg-ask" : nil1 ? " seg-nil" : "",
                 ask1 ? "再点一次" : d.sim1_present ? "卡 1" : "卡 1 · 无卡",
                 cur == 2 ? " seg-on" : ask2 ? " seg-ask" : nil2 ? " seg-nil" : "",
                 ask2 ? "再点一次" : d.sim2_present ? "卡 2" : "卡 2 · 无卡");
    }
#endif
    t[i++] = (struct kv){ "HOMEQOS", s_homeqos };
    t[i++] = (struct kv){ "HOMESIM", s_homesim };
    t[i++] = (struct kv){ "CCSIM", s_ccsim };
    /* the home page's line with everything in it is set closer */
    t[i++] = (struct kv){ "FOOTCLS", s_homesim[0] && s_simhint[0] && otahint[0] ? " tight" : "" };
    /* the control center: its fourth button (the QR code on the U60, whose theme is chosen on the system page), and the
     * line at its end without words where the SIM card needs the room */
    static char s_cctheme[200];
#ifdef DEVUI_PLAIN_OPENWRT
    if (!dev_is_tf())
        snprintf(s_cctheme, sizeof s_cctheme, "<a href=\"act:wifiqr\" class=\"ccb\"><span class=\"ccc\" id=\"cc-qr\"></span>"
                 "<span class=\"ccl\">二维码</span></a>");
    else
#endif
    snprintf(s_cctheme, sizeof s_cctheme, "<a href=\"act:theme\" class=\"ccb\"><span class=\"ccc\" id=\"cc-theme\"></span>"
             "<span class=\"ccl\">%s</span></a>", g_themes[g_theme].name);
    t[i++] = (struct kv){ "CCTHEME", s_cctheme };
    t[i++] = (struct kv){ "HINTCLS", s_ccsim[0] && !dev_is_tf() ? " slim" : "" };
    t[i++] = (struct kv){ "USEDLABEL", s_usedlab };
    t[i++] = (struct kv){ "FACTCLS", s_factcls };
    t[i++] = (struct kv){ "TODAYFACT", s_todayfact };
    t[i++] = (struct kv){ "USEDCLS", usedcls };
    t[i++] = (struct kv){ "HOMEPLAN", d.wifi_waking ? "<span class=\"hf\">Wi-Fi 正在恢复</span>" : s_homeplan };
    t[i++] = (struct kv){ "FACT2L", s_fact2l };
    t[i++] = (struct kv){ "FACT2V", s_fact2v };
    t[i++] = (struct kv){ "WIFIQR", s_wifiqr };
    t[i++] = (struct kv){ "SIMHINT", s_simhint };
    t[i++] = (struct kv){ "SIMTITLE", s_simtitle };
    t[i++] = (struct kv){ "SIMDOTS", s_simdots };
    t[i++] = (struct kv){ "SIMMSG", s_simmsg };
    t[i++] = (struct kv){ "SIMPAD", s_simpad };
    t[i++] = (struct kv){ "CMPNUM", s_cmpnum };
    t[i++] = (struct kv){ "CMPTEXT", s_cmptext };
#ifdef DEVUI_PLAIN_OPENWRT
    t[i++] = (struct kv){ "CMPNUMCLS", g_cmp_field == 0 ? "on" : "" };
    t[i++] = (struct kv){ "CMPTEXTCLS", g_cmp_field == 1 ? "on" : "" };
#endif
    t[i++] = (struct kv){ "KBD", s_kbd };
    t[i++] = (struct kv){ "WIFIEDIT", s_wifiedit };
    t[i++] = (struct kv){ "WFENCSEG", s_wfencseg };
    t[i++] = (struct kv){ "WFSSID", s_wfssid };
    t[i++] = (struct kv){ "WFKEY", s_wfkey };
#ifdef DEVUI_PLAIN_OPENWRT
    t[i++] = (struct kv){ "WFSSIDCLS", g_wf_field == 0 ? "on" : "" };
    t[i++] = (struct kv){ "WFKEYCLS", (g_wf_field == 1 && !wifi_enc_keyless(g_wf_enc)) ? "on" : "" };
#else
    t[i++] = (struct kv){ "WFSSIDCLS", "" };
    t[i++] = (struct kv){ "WFKEYCLS", "" };
#endif
    t[i++] = (struct kv){ "WFKBD", s_wfkbd };
#ifdef DEVUI_PLAIN_OPENWRT
    t[i++] = (struct kv){ "WFEYE", g_wf_show ? "隐藏" : "显示" };
    t[i++] = (struct kv){ "FACTORYROW", "<a href=\"act:sub:factory.html\" class=\"card resetbtn2\">恢复出厂设置</a>" };
    t[i++] = (struct kv){ "FACTORY", factory_html(&d) };
#else
    t[i++] = (struct kv){ "WFEYE", "" };
    t[i++] = (struct kv){ "FACTORYROW", "" };   /* the vendor firmware has its own reset; none is offered here */
    t[i++] = (struct kv){ "FACTORY", "" };
#endif
    t[i++] = (struct kv){ "SMSNEW", s_smsnew };
    t[i++] = (struct kv){ "SMSTAG", s_smsnew[0] ? "" : "仅查看" };
#ifdef DEVUI_PLAIN_OPENWRT
    t[i++] = (struct kv){ "AMBRBTN", "" };   /* the modem service has no AMBR cache to refresh */
#else
    t[i++] = (struct kv){ "AMBRBTN", "<a href=\"act:refreshambr\" class=\"card plainbtn\">刷新 AMBR 缓存</a>" };
#endif
    t[i++] = (struct kv){ "USBPWRROW", s_usbpwrrow };
    t[i++] = (struct kv){ "USBNETROW", s_usbnetrow };
    t[i++] = (struct kv){ "PSMROW", s_psmrow };
    t[i++] = (struct kv){ "NFCROW", s_nfcrow };
    t[i++] = (struct kv){ "CCNFC", s_ccnfc };
    t[i++] = (struct kv){ "BATPCTCLASS", g_show_batpct ? "on" : "off" };
    t[i++] = (struct kv){ "BATPCTSTATE", g_show_batpct ? "已显示" : "已隐藏" };
    t[i++] = (struct kv){ "SBSPEEDCLASS", g_show_sbspeed ? "on" : "off" };
    t[i++] = (struct kv){ "SBSPEEDSTATE", g_show_sbspeed ? "已显示" : "已隐藏" };
    t[i++] = (struct kv){ "TEXTADAPTCLASS", g_text_adapt ? "on" : "off" };
    t[i++] = (struct kv){ "TEXTADAPTSTATE", g_text_adapt ? "已开启 · 浅色背景上自动变深" : "已关闭" };
    t[i++] = (struct kv){ "GLASS", s_glass };
    t[i++] = (struct kv){ "GLASSBLUR", s_gblur };
    t[i++] = (struct kv){ "GLASSTINT", g_tints[g_glass_tint].name };
    t[i++] = (struct kv){ "GLASSTINTSEG", s_tintseg };
    t[i++] = (struct kv){ "THEMECLASS", "on" };
    t[i++] = (struct kv){ "THEMESTATE", g_themes[g_theme].name };
    static char s_themeseg[700], s_spunitseg[220];
    {
        int o = snprintf(s_themeseg, sizeof s_themeseg, "<div class='seg seg4 thseg'>");
        for (int k = 0; k < NTHEMES; k++)
            o += k == g_theme ? snprintf(s_themeseg + o, sizeof s_themeseg - o, "<a href='act:theme:%d' class='segc seg-on'>%s</a>",
                                         k, g_themes[k].name)
                              : snprintf(s_themeseg + o, sizeof s_themeseg - o, "<a href='act:theme:%d' class='segc'>"
                                         "<span class='thdot' style='background:#%06x'></span>%s</a>", k, g_themes[k].a, g_themes[k].name);
        snprintf(s_themeseg + o, sizeof s_themeseg - o, "</div>");
        snprintf(s_spunitseg, sizeof s_spunitseg, "<div class='seg seg2 useg'><a href='act:spunit:1' class='segc%s'>Mbps</a>"
                 "<a href='act:spunit:0' class='segc%s'>MB/s</a></div>", g_speed_bits ? " seg-on" : "", g_speed_bits ? "" : " seg-on");
    }
    t[i++] = (struct kv){ "THEMESEG", s_themeseg };
    t[i++] = (struct kv){ "SPUNITSEG", s_spunitseg };
    t[i++] = (struct kv){ "SPUNITCLASS", g_speed_bits ? "on" : "off" };
    t[i++] = (struct kv){ "SPUNITSTATE", g_speed_bits ? "比特率 Mbps" : "字节率 MB/s" };
    t[i++] = (struct kv){ "SPUNIT", s_spu };
    t[i++] = (struct kv){ "CPUUSAGE", s_cusage }; t[i++] = (struct kv){ "CPUTEMP", s_ctemp };
    t[i++] = (struct kv){ "BATTEMP", s_btemp };   t[i++] = (struct kv){ "SWVER", s_swver };
    t[i++] = (struct kv){ "IMEI", s_imei };
    t[i++] = (struct kv){ "IMEIBTN", g_show_imei ? "隐藏" : "显示" };
    t[i++] = (struct kv){ "BRIGHT", s_bright };
    t[i++] = (struct kv){ "AUTOBRIGHTCLASS", dev_is_tf() && g_auto_bright ? "on" : "off" };
    t[i++] = (struct kv){ "BRIGHTBAR", dev_is_tf() && g_auto_bright ? "auto" : "" };
    t[i++] = (struct kv){ "AUTOOFF", s_autooff };
    t[i++] = (struct kv){ "REFRESHSEG", s_refreshseg };
    t[i++] = (struct kv){ "SEASONCARD", season_card_html() };
    t[i++] = (struct kv){ "STSRCSEG", speedtest_src_html() };
    t[i++] = (struct kv){ "STDIRSEG", speedtest_dir_html() };
    t[i++] = (struct kv){ "STDURSEG", speedtest_dur_html() };
    t[i++] = (struct kv){ "STLOOPHINT", speedtest_loop_hint_html() };
    t[i++] = (struct kv){ "STMULTISEG", speedtest_multi_html() };
    t[i++] = (struct kv){ "STOPTIONS", speedtest_options_html() };
    t[i++] = (struct kv){ "STLOGCARD", speedtest_log_card_html() };
    t[i++] = (struct kv){ "STACTION", speedtest_action_html() };
    t[i++] = (struct kv){ "STINSTALL", speedtest_install_html() };
    t[i++] = (struct kv){ "STGAUGE", speedtest_dial_html() };
    t[i++] = (struct kv){ "STCHART", speedtest_lines_html() };
    t[i++] = (struct kv){ "STNODE", speedtest_node_row_html() };
    t[i++] = (struct kv){ "STHIST", speedtest_history_html(path) };
    t[i++] = (struct kv){ "STABOUT", speedtest_about_html() };
    t[i++] = (struct kv){ "STNODES", speedtest_nodes_html(path) };
    t[i++] = (struct kv){ "STHOMEBTN", speedtest_home_button_html() };
    t[i++] = (struct kv){ "STHOMEINLINE", speedtest_home_inline_html() };
    t[i++] = (struct kv){ "TFFUNCTIONTILE", tf_function_tile_html() };
    t[i++] = (struct kv){ "STFUNCTIONTILE", speedtest_function_tile_html() };
    t[i++] = (struct kv){ "CUSTOMFUNCTIONTILES", custom_function_tiles_html() };
    t[i++] = (struct kv){ "SIGADVSTATE", s_sigadvstate };
    t[i++] = (struct kv){ "SIGADVCARD", sig_settings_card_html(s_sigadvstate) };
    t[i++] = (struct kv){ "SIGFUNCTIONTILE", sig_function_tile_html() };
    t[i++] = (struct kv){ "MEMDETAIL", s_memdet }; t[i++] = (struct kv){ "UPSHORT", s_upshort };
    t[i++] = (struct kv){ "CHGV", s_chgv };       t[i++] = (struct kv){ "CHGI", s_chgi };
    t[i++] = (struct kv){ "BATV", s_batv };       t[i++] = (struct kv){ "BATI", s_bati };
    t[i++] = (struct kv){ "PWR", s_pwr };         t[i++] = (struct kv){ "PWRLBL", d.charger_connect ? "充电" : "放电" };
    if (is_charts) {
        t[i++] = (struct kv){ "BATPWR", s_batpwr };
        t[i++] = (struct kv){ "BATPWRLBL", s_batpwrlbl };
    } else {
        t[i++] = (struct kv){ "BATPWR", "" };
        t[i++] = (struct kv){ "BATPWRLBL", "" };
    }
    t[i++] = (struct kv){ "NETST", s_netst };
    t[i++] = (struct kv){ "NETSEG", s_netseg };   t[i++] = (struct kv){ "TOAST", s_toast };
#ifdef DEVUI_PLAIN_OPENWRT
    {
        const char *cc = getenv("DEVUI_CHARGE_CMD");
        int has_chg = access(cc && cc[0] ? cc : "/usr/sbin/u60pro-charge", X_OK) == 0;
        t[i++] = (struct kv){ "PWROFFLBL", g_pwr_confirm == 1 ? (d.charger_connect ? (has_chg ? "关机充电" : "再点一次重启") : "再点一次") : "关机" };
    }
#else
    t[i++] = (struct kv){ "PWROFFLBL",  g_pwr_confirm == 1 ? "再点一次" : "关机" };
#endif
    t[i++] = (struct kv){ "PWROFFCLS",  g_pwr_confirm == 1 ? "armed" : "" };
    t[i++] = (struct kv){ "PWRREBLBL",  g_pwr_confirm == 2 ? "再点一次" : "重启" };
    t[i++] = (struct kv){ "PWRREBCLS",  g_pwr_confirm == 2 ? "armed" : "" };
    t[i++] = (struct kv){ "CURSA", s_cursa };     t[i++] = (struct kv){ "CURNSA", s_curnsa };
    t[i++] = (struct kv){ "CURLTE", s_curlte };   t[i++] = (struct kv){ "CELLLOCK", s_celllock };
    t[i++] = (struct kv){ "NFCCLASS", d.nfc_switch ? "on" : "off" };
    t[i++] = (struct kv){ "NFCSTATE", d.nfc_switch ? "已开启" : "已关闭" };
    int ask_all = wifi_master && arm_is("wifi", now_ms), ask_24 = g_w24 == 1 && arm_is("wifi24", now_ms),
        ask_5 = g_w5 == 1 && arm_is("wifi5", now_ms);
    t[i++] = (struct kv){ "WIFICLASS", ask_all ? "on ask" : wifi_master ? "on" : "off" };
    t[i++] = (struct kv){ "CCWIFILBL", ask_all ? "再点一次" : "Wi-Fi" };
    t[i++] = (struct kv){ "WIFISTATE", ask_all ? wifi_ask_text() : d.wifi_waking ? "Wi-Fi 正在恢复" : (g_w24 < 0 && g_w5 < 0 && g_w6 < 0) ? "—" : wifi_master ? "已开启" : "已关闭" };
    t[i++] = (struct kv){ "WIFI6ROW", s_w6row };
    t[i++] = (struct kv){ "WIFI24CLASS", ask_24 ? "on ask" : g_w24 == 1 ? "on" : "off" };
    t[i++] = (struct kv){ "WIFI24STATE", ask_24 ? wifi_ask_text() : g_w24 < 0 ? "—" : g_w24 ? "已开启" : "已关闭" };
    t[i++] = (struct kv){ "WIFI5CLASS", ask_5 ? "on ask" : g_w5 == 1 ? "on" : "off" };
    t[i++] = (struct kv){ "WIFI5STATE", ask_5 ? wifi_ask_text() : g_w5 < 0 ? "—" : g_w5 ? "已开启" : "已关闭" };
    t[i++] = (struct kv){ "DPSCLASS", g_dps == 1 ? "on" : "off" };
    t[i++] = (struct kv){ "DPSSTATE", g_dps < 0 ? "—" : g_dps ? "已开启" : "已关闭" };
    t[i++] = (struct kv){ "PSMCLASS", g_wpsm == 1 ? "on" : "off" };
    t[i++] = (struct kv){ "PSMSTATE", g_wpsm < 0 ? "—" : g_wpsm ? "已开启（省电）" : "已关闭（高性能）" };
    t[i++] = (struct kv){ "CLIENTLIST", s_clist }; t[i++] = (struct kv){ "DHCP_IP", d.dhcp_ip[0] ? d.dhcp_ip : "-" };
    t[i++] = (struct kv){ "SMSLIST", s_smslist };
    t[i++] = (struct kv){ "DHCP_POOL", g_dhcp_pool[0] ? g_dhcp_pool : s_pool };
    t[i++] = (struct kv){ "DHCP_LEASE", s_lease };
    t[i++] = (struct kv){ "MODEMCARDS", s_modemcards };
    t[i++] = (struct kv){ "TFCARDS", s_tfcards };
    t[i++] = (struct kv){ "AGGCLASS", g_dial.agg_on ? "on" : "off" };
    t[i++] = (struct kv){ "AGGSTATE", s_aggstate };
    t[i++] = (struct kv){ "AGGSUM", s_aggsum };
    t[i++] = (struct kv){ "AGGPATHS", s_aggpaths };
    t[i++] = (struct kv){ "FANSEG", s_fanseg };
    t[i++] = (struct kv){ "FANSTATE", s_fanstate };
    t[i++] = (struct kv){ "LIQSEG", s_liqseg };
    t[i++] = (struct kv){ "LIQSTATE", s_liqstate };
    t[i++] = (struct kv){ "TEMPS", s_temps };
    t[i++] = (struct kv){ "CCEXTRA", s_ccextra };

    /* ---- lock screen (PIN pad): dots reflect typed digits. ---- */
    static char s_pindots[512], s_lockaux[140];
    {
        int filled = (int)strlen(g_pin_entry);
        int o = snprintf(s_pindots, sizeof s_pindots, "<div class='pin-slots'>");
        for (int k = 0; k < 4; k++)
            o += (k < filled)
               ? snprintf(s_pindots + o, sizeof s_pindots - o, "<span class='ps'><span class='dot'></span></span>")
               : snprintf(s_pindots + o, sizeof s_pindots - o,
                          "<span class='ps'><span class='ring'><span class='ri'></span></span></span>");
        snprintf(s_pindots + o, sizeof s_pindots - o, "</div>");
    }
    if (g_lock_state == 2)
        snprintf(s_lockaux, sizeof s_lockaux, "<a href='act:lockcancel' class='kp kpx'>取消</a>");
    else s_lockaux[0] = 0;
    t[i++] = (struct kv){ "PINDOTS", s_pindots };
    t[i++] = (struct kv){ "LOCKAUX", s_lockaux };
    t[i++] = (struct kv){ "LOCKTITLE", g_lock_state != 2 ? "请输入锁屏密码" :
                                      g_pin_miss ? "<span class='pinbad'>两次不一致，重新设置</span>" :
                                      g_pin_first[0] ? "再输一次" : "设置锁屏密码" };
    t[i++] = (struct kv){ "LOCKMSG", g_lock_err ? "<div class='lock-err'>密码错误</div>" : "" };
    t[i++] = (struct kv){ "LOCKCLASS", lock_enabled() ? "on" : "off" };
    t[i++] = (struct kv){ "LOCKSTATE", lock_enabled() ? "已开启" : "已关闭" };
    return i;
}

static void refresh_status_cache(void)
{
    struct kv t[256];
    (void)build_kv(t, NULL);
}

static const char *kv_get(struct kv *t, int n, const char *key)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(t[i].k, key)) return t[i].v ? t[i].v : "";
    return "";
}

static const char *custom_page_html(const char *path)
{
    static char out[PAGE_HTML_CACHE_CAP];
    const char *tmpl = read_template_cached(path);
    const char *start, *end, *body, *gt;
    char *body_src;
    size_t len;
    struct kv t[256];
    int n;
    char raw_title[96], title[160];
    const char *base;
    char *filled;
    int o;

    if (!tmpl) return NULL;
    start = tmpl;
    end = tmpl + strlen(tmpl);
    body = strcasestr(tmpl, "<body");
    if (body) {
        gt = strchr(body, '>');
        if (gt) {
            start = gt + 1;
            end = strcasestr(start, "</body>");
            if (!end) end = tmpl + strlen(tmpl);
        }
    }
    len = (size_t)(end - start);
    body_src = malloc(len + 1);
    if (!body_src) return NULL;
    memcpy(body_src, start, len);
    body_src[len] = 0;

    n = build_kv(t, path);
    filled = apply_template(body_src, t, n);
    free(body_src);

    base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (!function_title_from_html(tmpl, raw_title, sizeof raw_title))
        function_label_from_name(raw_title, sizeof raw_title, base);
    html_esc(title, sizeof title, raw_title);

    o = snprintf(out, sizeof out,
                 "<!DOCTYPE html><html lang=\"zh-CN\">"
                 "<head><meta charset=\"UTF-8\"><link rel=\"stylesheet\" href=\"style.css\"></head>"
                 "<body class=\"%s\">"
                 "%s"
                 "<div class=\"subtop\"><a href=\"act:backfunc\" class=\"subback\">返回</a>"
                 "<span class=\"subname\">%s</span></div>"
                 "<div class=\"custom-page\">",
                 theme_body_class(), kv_get(t, n, "STATUSBAR"), title);
    if (o < 0) o = 0;
    if (o < (int)sizeof(out) - 1) {
        size_t room = sizeof(out) - (size_t)o - 1;
        size_t fl = strlen(filled);
        if (fl > room) fl = room;
        memcpy(out + o, filled, fl);
        o += (int)fl;
        out[o] = 0;
    }
    if (o < (int)sizeof(out) - 1)
        snprintf(out + o, sizeof(out) - (size_t)o,
                 "</div>%s<div class=\"pgpad\"></div></body></html>",
                 kv_get(t, n, "TOAST"));
    return out;
}

/* Build the data-filled HTML for a page (returns a static buffer). */
static const char *page_html(const char *path)
{
    if (path_is_function_page(path)) return custom_page_html(path);
    const char *tmpl = read_template_cached(path);   /* cache templates with mtime invalidation */
    if (!tmpl) return NULL;
    struct kv t[256];
    int n = build_kv(t, path);
    char *html = apply_template(tmpl, t, n);
    return html;
}

static void invalidate_render_html_cache(void)
{
    g_render_html_cache_len = 0;
    g_render_html_cache_path[0] = 0;
    g_render_html_cache_css_mtime = -1;
}

/* ---- power menu: three large round buttons with native-drawn glyphs
 * (litehtml can't render a power symbol / circular arrow / X reliably). The
 * HTML provides the circle placeholders (#pmc-*) + labels + tap targets; we
 * fill the disc and draw the glyph centered over each. ---- */
#define PM_PI 3.14159265358979

/* kind: 0=power, 1=reboot, 2=cancel */
/* One power-menu button: a glass disc ringed in the action colour with the
 * glyph in that colour; once armed (first tap) the disc fills with it and the
 * glyph turns dark. kind: 0 power off, 1 reboot, 2 cancel. */
static void pm_glyph(const char *sel, int kind, unsigned col)
{
    int x, y, w, h;
    if (!html_view_rect(sel, &x, &y, &w, &h)) return;
    float rad = (float)(w < h ? w : h) / 2.f;
    float cx = (float)x + (float)w / 2.f, cy = (float)y + (float)h / 2.f;
    int armed = (kind == 0 && g_pwr_confirm == 1) || (kind == 1 && g_pwr_confirm == 2);
    unsigned ic = armed ? 0x0B1220u : col;
    float r = rad * .40f, th = rad * .10f;

    if (armed) {
        html_view_fill_circle(cx, cy, rad + 5.f, RGB3(col), 70);   /* soft halo */
        html_view_fill_circle(cx, cy, rad, RGB3(col), 255);
    } else {
        html_view_glass_rect(x + (w - (int)(2.f * rad)) / 2, y + (h - (int)(2.f * rad)) / 2,
                             (int)(2.f * rad), (int)(2.f * rad), (int)rad);
        html_view_arc(cx, cy, rad - 1.f, 1.6f, 0.f, 360.f, RGB3(col), 110);
    }
    if (kind == 0) {                         /* power: open ring + bar through the gap */
        html_view_arc(cx, cy + 2.f, r, th, 38.f, 322.f, RGB3(ic), 255);
        html_view_line(cx, cy - r * 1.25f, cx, cy - r * .15f, th, RGB3(ic), 255);
    } else if (kind == 1) {                  /* reboot: ring + arrowhead at its end */
        const float a1 = 310.f, ra = a1 * (float)PM_PI / 180.f;
        float ex = cx + r * sinf(ra), ey = cy - r * cosf(ra);
        float tx = cosf(ra), ty = sinf(ra);          /* clockwise tangent */
        float nx = sinf(ra), ny = -cosf(ra);         /* outward normal */
        float L = th * 2.2f, hw = th * 1.6f;
        int ax[3] = { (int)(ex + tx * L + .5f), (int)(ex + nx * hw + .5f), (int)(ex - nx * hw + .5f) };
        int ay[3] = { (int)(ey + ty * L + .5f), (int)(ey + ny * hw + .5f), (int)(ey - ny * hw + .5f) };
        html_view_arc(cx, cy, r, th, 40.f, a1, RGB3(ic), 255);
        html_view_fill_poly(ax, ay, 3, RGB3(ic), 255);
    } else {                                 /* cancel: X */
        float d = r * .78f;
        html_view_line(cx - d, cy - d, cx + d, cy + d, th, RGB3(ic), 255);
        html_view_line(cx - d, cy + d, cx + d, cy - d, th, RGB3(ic), 255);
    }
}

static void draw_power_menu(void)
{
    pm_glyph("#pmc-off",    0, C_BAD);
    pm_glyph("#pmc-reboot", 1, C_WARN);
    pm_glyph("#pmc-cancel", 2, C_DIM);
}

static int st_hist_max(const int *hist, int n)
{
    int mx = 10;
    for (int i = 0; i < n; i++) if (hist[i] > mx) mx = hist[i];
    return mx;
}

static void st_chart_grid(int x, int y, int w, int h)
{
    html_view_fill_rect(x + 1, y + h / 3, w - 2, 1, RGB3(C_TXT), 22);
    html_view_fill_rect(x + 1, y + h * 2 / 3, w - 2, 1, RGB3(C_TXT), 22);
}

static void st_draw_one_chart(const char *sel, const int *hist, int n, int r, int g, int b)
{
    int x, y, w, h;
    if (!html_view_rect(sel, &x, &y, &w, &h)) return;
    st_chart_grid(x, y, w, h);
    if (n >= 2) {
        html_view_polyline(x + 3, y + 4, w - 6, h - 7, hist, n, 0, st_hist_max(hist, n), r, g, b, 2, 40);
    } else if (n == 1) {
        int cy = y + h - 6 - (hist[0] * (h - 12)) / st_hist_max(hist, n);
        html_view_fill_round_rect(x + w - 10, cy - 3, 6, 6, 3, r, g, b, 255);
    }
}

/* text whose digits stand on the line base, from x (align 0) or centred on it (1); the width it took */
static int st_text(int x, int base, const char *t, int size, int bold, unsigned col, int centre)
{
    int y0, y1, x0, x1, w = html_view_text_width_px(t, size);
    html_view_text_bounds_px("0", size, &x0, &y0, &x1, &y1);      /* the digits' foot: the line stays whatever the text */
    html_view_draw_text_px(centre ? x - w / 2 : x, base - y1, t, size, bold, RGB3(col), 255);
    return w;
}

/* one direction of the result card: the speed with its unit; its peak, or why there is none, at the end of the line above */
static void st_result(const char *val, const char *peak, int measured, double v, double pk, const char *none)
{
    char t[40], n[16];
    int x, y, w, h;
    if (html_view_rect(val, &x, &y, &w, &h)) {
        if (measured) speedtest_num(t, sizeof t, v); else snprintf(t, sizeof t, "--");
        w = st_text(x, y + h - 4, t, 26, 1, measured ? C_TXT : C_FAINT, 0);
        if (measured) st_text(x + w + 5, y + h - 4, "Mbps", 12, 0, C_DIM, 0);
    }
    if (html_view_rect(peak, &x, &y, &w, &h)) {
        if (measured) { speedtest_num(n, sizeof n, pk); snprintf(t, sizeof t, "峰值 %s", n); }
        else snprintf(t, sizeof t, "%s", none);
        if (t[0]) st_text(x + w - html_view_text_width_px(t, 12), y + h - 4, t, 12, 0, C_DIM, 0);
    }
}

static double st_hist_avg(const int *hist, int n)
{
    double s = 0;
    for (int i = 0; i < n; i++) s += hist[i];
    return n ? s / n / 10.0 : 0.0;
}

/* The ring of the speed test: the 270 degree arc of the signal gauges; the speed in it, an arrow for its direction over
 * it.  The theme's first colour down, its second one up; before there is a speed a short piece goes round. */
static void st_ring(int x, int y, int w)
{
    const float rad = 72.f, th = 9.f, cx = (float)x + (float)w / 2.f, cy = (float)y + rad + 6.f;
    int up, sg = speedtest_stage(), ping = sg == SG_PING && g_st_have_ping;
    double v = speedtest_display_mbps(&up);
    float lv = speedtest_ring();
    unsigned col = up ? theme_b() : theme_a();
    char num[16] = "--";

    html_view_arc(cx, cy, rad, th, -135.f, 135.f, RGB3(C_TXT), 26);
    if (sg == SG_PREP || sg == SG_PING) {
        float a = -135.f + 27.f * (float)(millis() / 300u % 9u);
        html_view_arc(cx, cy, rad, th, a, a + 54.f, RGB3(C_DIM), 255);
    } else if (lv > .004f)
        html_view_arc(cx, cy, rad, th, -135.f, -135.f + 270.f * lv, RGB3(col), 255);
    if (v >= 0) {                                        /* the arrow */
        float ay = cy - 42.f, s = up ? -1.f : 1.f;
        html_view_line(cx, ay - 6.f * s, cx, ay + 6.f * s, 2.4f, RGB3(col), 255);
        html_view_line(cx - 5.f, ay + 1.f * s, cx, ay + 6.f * s, 2.4f, RGB3(col), 255);
        html_view_line(cx + 5.f, ay + 1.f * s, cx, ay + 6.f * s, 2.4f, RGB3(col), 255);
        speedtest_num(num, sizeof num, v);
    } else if (ping) snprintf(num, sizeof num, "%.0f", g_st_ping);
    st_text((int)cx, (int)cy + 13, num, 40, 1, v >= 0 || ping ? C_TXT : C_FAINT, 1);
    st_text((int)cx, (int)cy + 34, ping ? "ms" : "Mbps", 13, 0, C_DIM, 1);
}

static void draw_speedtest_widgets(void)
{
    int x, y, w, h, done = g_st_have_result;
    html_view_set_clip_top(26);
    if (html_view_rect("#st-gauge-dial", &x, &y, &w, &h)) st_ring(x, y, w);
    if (html_view_rect("#st-v-dl", &x, &y, &w, &h)) {
        /* the result, or the average so far (as on the web page) */
        const char *wait = done ? "未测" : "";
        int dl = done ? g_st_dl_avg > 0 : g_st_dl_n > 0, ul = done ? g_st_ul_avg > 0 : g_st_ul_n > 0;
        st_result("#st-v-dl", "#st-p-dl", dl, done ? g_st_dl_avg : st_hist_avg(g_st_dl_hist, g_st_dl_n), g_st_dl_peak, wait);
        st_result("#st-v-ul", "#st-p-ul", ul, done ? g_st_ul_avg : st_hist_avg(g_st_ul_hist, g_st_ul_n), g_st_ul_peak,
                  done && g_st_ulmsg[0] ? "节点不支持" : wait);
    }
    st_draw_one_chart("#st-chart-dl", g_st_dl_hist, g_st_dl_n, RGB3(theme_a()));
    st_draw_one_chart("#st-chart-ul", g_st_ul_hist, g_st_ul_n, RGB3(theme_b()));
    html_view_set_clip_top(0);
}

/* ---- pulled sheets: open/close with a vertical slide ---- */
/* The U60 Pro panel is mounted upside down, so the framebuffer holds the page
 * rotated 180 degrees; the TopFlow panel is upright (set in main()). */
static int g_panel_rot = 1;
static uint16_t g_slide_a[320 * 480], g_slide_b[320 * 480];

/* Logical row y of the framebuffer: write n pixels from src at logical x0. */
static void fb_put_row(drm_disp_t *d, int y, int x0, const uint16_t *src, int n)
{
    if (n <= 0) return;
    if (!g_panel_rot) {
        memcpy(d->fb + (size_t)y * d->pitch_px + x0, src, (size_t)n * sizeof *src);
        return;
    }
    uint16_t *dp = d->fb + (size_t)(d->height - 1 - y) * d->pitch_px + (d->width - 1 - x0);
    for (int i = 0; i < n; i++) *dp-- = src[i];
}

static uint16_t fb_get(const drm_disp_t *d, int x, int y)
{
    return g_panel_rot ? d->fb[(size_t)(d->height - 1 - y) * d->pitch_px + (d->width - 1 - x)]
                       : d->fb[(size_t)y * d->pitch_px + x];
}

/* ---- the wallpaper stays put while frames move ----
 * A rendered frame carries the wallpaper drawn into it, so sliding the frame
 * (page swipe, scroll, sheet, back swipe) would slide the wallpaper too. Each
 * buffer html_view drew (or html_view_bg_copy copied to) knows how much
 * wallpaper and glass shows through every pixel, and html_view_bg_fix_row
 * gives a moved row the ground where it lands, tinted fills and text edges
 * included. A frame without that (written some other way) falls back to
 * wp_key: only pixels still equal to the wallpaper follow. Rows here are
 * logical (fb_put_row rotates). */
static uint16_t g_wpl[320 * 480];
static int g_wpc_gen = -1;

static int wp_pinned(const drm_disp_t *d)
{
    if (d->width != 320 || d->height != 480 || d->pitch_px != 320 || !html_view_wallpaper_on()) return 0;
    if (g_wpc_gen != g_wp_gen) {
        for (int y = 0; y < 480; y++) memcpy(&g_wpl[y * 320], html_view_wallpaper_row(y), 320 * sizeof g_wpl[0]);
        g_wpc_gen = g_wp_gen;
    }
    return 1;
}

/* dst = src, except pixels equal to the wallpaper `from` show `to` */
static void wp_key(uint16_t *dst, const uint16_t *src, int n, const uint16_t *from, const uint16_t *to)
{
    for (int i = 0; i < n; i++) dst[i] = src[i] == from[i] ? to[i] : src[i];
}

/* The U60 Pro panel is upside down, the TopFlow one upright; touch follows
 * the panel (they are one TDDI chip). */
static void apply_panel_rotation(drm_disp_t *d, touch_input_t *t)
{
    g_panel_rot = !dev_is_tf();
    d->rot180 = g_panel_rot;
    html_view_set_rotate(g_panel_rot);
    if (t) t->rot180 = g_panel_rot;
}

/* Push logical rows [y0, y1]. */
static void fb_dirty_rows(drm_disp_t *d, int y0, int y1)
{
    if (g_panel_rot) drm_disp_dirty(d, 0, d->height - 1 - y1, d->width - 1, d->height - 1 - y0);
    else             drm_disp_dirty(d, 0, y0, d->width - 1, y1);
}

/* ---- moving frames sent while the next one is worked out ----
 * DIRTYFB blocks for the whole panel transfer (about 32 ms on the U60), so a
 * frame composed and then sent pays both. Page swipes and scrolls compose
 * into g_next while tx_main sends the previous frame, and write the fb only
 * once that send is done (tx_wait); everything else that writes the fb waits
 * for it first too. */
static pthread_mutex_t g_tx_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_tx_cv = PTHREAD_COND_INITIALIZER;
static drm_disp_t *g_tx_d;
static int g_tx_busy, g_tx_y0, g_tx_y1, g_tx_state;   /* state: 0 not started, 1 running, -1 none */
static uint16_t g_next[320 * 480];

static void *tx_main(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&g_tx_mu);
    for (;;) {
        while (!g_tx_busy) pthread_cond_wait(&g_tx_cv, &g_tx_mu);
        drm_disp_t *d = g_tx_d;
        int y0 = g_tx_y0, y1 = g_tx_y1;
        pthread_mutex_unlock(&g_tx_mu);
        fb_dirty_rows(d, y0, y1);
        pthread_mutex_lock(&g_tx_mu);
        g_tx_busy = 0;
        pthread_cond_broadcast(&g_tx_cv);
    }
    return NULL;
}

static void tx_idle(void)
{
    if (g_tx_state != 1) return;
    pthread_mutex_lock(&g_tx_mu);
    while (g_tx_busy) pthread_cond_wait(&g_tx_cv, &g_tx_mu);
    pthread_mutex_unlock(&g_tx_mu);
}

/* Before writing the fb: a live wallpaper playing stops where it is. */
static void tx_wait(void)
{
    live_stop();
    tx_idle();
}

/* Send logical rows [y0, y1] of the fb without waiting (after tx_wait). */
static void tx_send(drm_disp_t *d, int y0, int y1)
{
    if (g_tx_state == 0) {
        pthread_t t;
        g_tx_state = pthread_create(&t, NULL, tx_main, NULL) == 0 ? 1 : -1;
        if (g_tx_state == 1) pthread_detach(t);
    }
    if (g_tx_state != 1) { fb_dirty_rows(d, y0, y1); return; }
    pthread_mutex_lock(&g_tx_mu);
    g_tx_d = d;
    g_tx_y0 = y0;
    g_tx_y1 = y1;
    g_tx_busy = 1;
    pthread_cond_broadcast(&g_tx_cv);
    pthread_mutex_unlock(&g_tx_mu);
}

static void maybe_dump_fb(drm_disp_t *d);

/* Logical row r of snapshot src (a full frame as the fb holds it) into out. */
static void snap_row(const drm_disp_t *d, const uint16_t *src, int r, uint16_t *out)
{
    const int W = d->width;
    const uint16_t *sp = src + (size_t)(g_panel_rot ? d->height - 1 - r : r) * d->pitch_px;
    if (!g_panel_rot) { memcpy(out, sp, (size_t)W * sizeof *out); return; }
    for (int x = 0; x < W; x++) out[x] = sp[W - 1 - x];
}

/* Logical row r of snapshot src as it shows at logical row dst_r, into out. */
static void slide_row(drm_disp_t *d, const uint16_t *src, int r, int dst_r, uint16_t *out)
{
    snap_row(d, src, r, out);
    if (r != dst_r && wp_pinned(d) && !html_view_bg_fix_row(src, out, dst_r, 0, d->width, 0, r - dst_r))
        wp_key(out, out, d->width, &g_wpl[r * 320], &g_wpl[dst_r * 320]);
}

/* Put g_next rows [y0, y1] on the fb once the frame before is sent, and send
 * them without waiting: the next frame is worked out meanwhile. */
static void next_show(drm_disp_t *d, int y0, int y1)
{
    tx_wait();
    html_view_bg_drop(d->fb);
    for (int y = y0; y <= y1; y++) fb_put_row(d, y, 0, &g_next[(size_t)y * d->width], d->width);
    tx_send(d, y0, y1);
    maybe_dump_fb(d);
}

/* ---- live wallpaper ----
 * While the clip plays (html_view_live_*), a thread of its own (live_main)
 * shows each frame when it is due: the page in g_live_snap (logical rows,
 * drawn over the wallpaper) regrounded onto the frame. A refresh meanwhile
 * draws the page off screen into g_live_back and hands it over as
 * g_live_next (live_render), so neither waits for the other. Whatever else
 * writes the fb stops it first (tx_wait): the frame on screen becomes the
 * wallpaper, and the clip plays on from there once things are quiet again. */
static uint16_t g_live_bufs[3][320 * 480], g_live_stage[320 * 480];
static uint16_t *g_live_snap = g_live_bufs[0], *g_live_next = g_live_bufs[1], *g_live_back = g_live_bufs[2];
static drm_disp_t *g_live_d;
static int g_live_run;
static pthread_mutex_t g_lp_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_lp_cv = PTHREAD_COND_INITIALIZER;
static int g_lp_thread, g_lp_on, g_lp_busy, g_lp_new;   /* new: a page handed over in g_live_next */

/* Take the page handed over (lock held). */
static void live_take_next(void)
{
    uint16_t *t = g_live_snap;
    g_live_snap = g_live_next;
    g_live_next = t;
    html_view_live_snap_next();
    g_lp_new = 0;
}

static int g_scrollbuf_ok;   /* g_scrollbuf still holds the page (see scrollbuf_prepare) */

/* Rows [y0, y1) of the page over the frame playing onto the fb, and send. */
static void live_show(drm_disp_t *d, int y0, int y1)
{
    const int W = d->width;
    for (int y = y0; y < y1; y++) {   /* while the last frame is sent */
        uint16_t *row = &g_live_stage[(size_t)y * W];
        memcpy(row, &g_live_snap[(size_t)y * W], (size_t)W * sizeof *row);
        html_view_live_fix_row(row, y);
    }
    tx_idle();
    for (int y = y0; y < y1; y++) fb_put_row(d, y, 0, &g_live_stage[(size_t)y * W], W);
    tx_send(d, y0, y1 - 1);
    maybe_dump_fb(d);
}

static void *live_main(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&g_lp_mu);
    for (;;) {
        if (!g_lp_on) { pthread_cond_wait(&g_lp_cv, &g_lp_mu); continue; }
        int y0 = 0, y1 = 0;
        if (g_lp_new) {   /* a new page: all of it */
            live_take_next();
            y1 = g_live_d->height;
        } else {
            int ms = html_view_live_wait(millis());
            if (ms > 0 || !html_view_live_poll(millis(), &y0, &y1)) {   /* not due, or not worked out yet */
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                long ns = ts.tv_nsec + (ms > 1 ? ms : 1) * 1000000L;
                ts.tv_sec += ns / 1000000000L;
                ts.tv_nsec = ns % 1000000000L;
                pthread_cond_timedwait(&g_lp_cv, &g_lp_mu, &ts);
                continue;
            }
        }
        g_lp_busy = 1;
        pthread_mutex_unlock(&g_lp_mu);
        live_show(g_live_d, y0, y1);
        pthread_mutex_lock(&g_lp_mu);
        g_lp_busy = 0;
        pthread_cond_broadcast(&g_lp_cv);
    }
    return NULL;
}

static void live_begin(drm_disp_t *d)
{
    if (!wp_pinned(d)) return;
    for (int y = 0; y < d->height; y++) snap_row(d, d->fb, y, &g_live_snap[(size_t)y * d->width]);
    html_view_live_snap(d->fb);
    html_view_live_snap_next();
    html_view_live_start(millis());
    if (!html_view_live_on()) return;
    g_live_d = d;
    g_live_run = 1;
    pthread_mutex_lock(&g_lp_mu);
    if (!g_lp_thread) {
        pthread_t t;
        g_lp_thread = pthread_create(&t, NULL, live_main, NULL) == 0;
        if (g_lp_thread) pthread_detach(t);
    }
    g_lp_new = 0;
    g_lp_on = 1;
    pthread_cond_broadcast(&g_lp_cv);
    pthread_mutex_unlock(&g_lp_mu);
}

static void live_stop(void)
{
    if (!g_live_run) return;
    drm_disp_t *d = g_live_d;
    pthread_mutex_lock(&g_lp_mu);
    g_lp_on = 0;
    while (g_lp_busy) pthread_cond_wait(&g_lp_cv, &g_lp_mu);
    int fresh = g_lp_new;
    if (fresh) live_take_next();
    pthread_mutex_unlock(&g_lp_mu);
    if (fresh) live_show(d, 0, d->height);   /* the page handed over last, not shown yet */
    tx_idle();
    html_view_live_snap_put(d->fb);   /* the fb holds that page now */
    html_view_live_freeze();
    g_live_run = 0;
    g_wp_gen++;                       /* the frame on screen is the wallpaper now: */
    invalidate_render_html_cache();   /* frames kept were drawn over the one before */
    g_scrollbuf_ok = 0;
}

/* Slide between two frames: `over` moves in (opening) or out (closing) from
 * the top (from_top) or the bottom edge, `under` stays put beneath it. */
#define SHEET_SLIDE_MS 220

/* One frame of a sheet over the page, into g_next: the status bar (rows
 * 0..DEVUI_EXT_STATUSBAR_H) stays put, taken from `bar` (the frame on screen
 * when the slide began), and only the rows under it move, as in a page swipe
 * (compose_frame) and the edge swipe back (back_draw).  vis (0..H) is how far
 * the sheet is in, scaled to the content rows.  The control center (from_top)
 * comes down from under the status bar, the SMS list up from the bottom edge;
 * the sheet's own status bar never moves with it (it showed as a second status
 * bar inside the screen while the SMS list was pulled up). */
static void sheet_compose(drm_disp_t *d, const uint16_t *over, const uint16_t *under, const uint16_t *bar,
                          int from_top, int vis)
{
    const int H = d->height, S = DEVUI_EXT_STATUSBAR_H, C = H - S;
    if (vis < 0) vis = 0;
    if (vis > H) vis = H;
    int cv = (vis * C + H / 2) / H;                       /* content rows of the sheet on screen */
    for (int r = 0; r < H; r++) {
        uint16_t *row = &g_next[(size_t)r * d->width];
        if (r < S)                                    slide_row(d, bar, r, r, row);
        else if (from_top ? r < S + cv : r >= H - cv) slide_row(d, over, from_top ? r + C - cv : r - (H - cv) + S, r, row);
        else                                          slide_row(d, under, r, r, row);
    }
}

static void sheet_slide(drm_disp_t *d, const uint16_t *over, const uint16_t *under, int from_top, int opening)
{
    const int H = d->height;
    if (d->width * H > 320 * 480) return;
    uint32_t t0 = millis();
    for (;;) {
        /* as many frames as the panel takes in SHEET_SLIDE_MS, eased out */
        float t = (float)(millis() - t0) / SHEET_SLIDE_MS;
        if (t > 1.f) t = 1.f;
        int vis = (int)(H * (1.f - (1.f - t) * (1.f - t) * (1.f - t)) + .5f);
        if (!opening) vis = H - vis;                          /* visible rows of `over` */
        /* the status bar of the frame it began on, and on the last frame the one it ends on (the slide ends on
         * the rendered frame, nothing draws it again) */
        sheet_compose(d, over, under, (t >= 1.f) == opening ? over : under, from_top, vis);
        next_show(d, 0, H - 1);
        if (t >= 1.f) break;
    }
}

static void sheet_snapshot(drm_disp_t *d, uint16_t *dst)
{
    if ((size_t)d->pitch_px * d->height > 320 * 480) return;
    memcpy(dst, d->fb, (size_t)d->pitch_px * d->height * 2);
    html_view_bg_copy(dst, d->fb);
}

static void render(drm_disp_t *disp, const char *path);
static void maybe_dump_fb(drm_disp_t *d);

/* ---- gesture disambiguation (pure functions; tests/ui/gesture_test.c) ----
 *
 * Opening a sheet is an edge gesture, as on iOS / HarmonyOS: the control
 * center comes down only from the status bar strip at the top, the SMS list
 * comes up only from the page-dot strip at the bottom. A drag that starts in
 * the middle of a page scrolls it, swipes to the next page or is a sloppy tap,
 * never a sheet. Closing stays easy and never fights a scroll: the reverse
 * pull anywhere once the sheet is at that end of its scroll (the control
 * center at its end, where its grabber pill is; the SMS list at its top), and
 * the SMS list also by a pull from the status bar, which never scrolls.
 *
 * Every drag first travels GESTURE_SLOP_PX, then picks one axis and keeps it
 * (gesture_classify): a sheet only within ~27 degrees of vertical, a page
 * swipe or edge-back within ~39 degrees of horizontal, a scroll otherwise
 * vertical; the band in between is nothing. */
#define GESTURE_SLOP_PX      8    /* travel before a drag picks its axis */
#define TOP_PULL_ZONE_PX     44   /* the status bar (26) and the strip under it */
#define BOTTOM_PULL_ZONE_PX  36   /* the page-dot strip */
#define SHEET_AXIS_RATIO     2    /* sheet pull: |dy| >= 2 |dx| */
#define QUEUED_AXIS_RATIO    3    /* a stroke only seen after release: stricter */
#define QUEUED_SHEET_PX      72   /* ... and longer */
#define SHEET_COMMIT_PCT     30   /* released past 30% of the screen: it goes */
#define SHEET_FLICK_V        600.0f   /* px/s: a flick commits (or cancels) at any travel */
#define SHEET_FLICK_MIN_PX   24
#define SHEET_REVERSE_PX     24   /* pulled back this far from the deepest point: cancel */
#define SHEET_PROJECT_S      0.12f    /* release position projected this far ahead */
#define VEL_WINDOW_MS        90
#define VEL_STALE_MS         80   /* finger resting this long before the release: no velocity */

enum { GES_PENDING, GES_NONE, GES_SHEET, GES_BACK, GES_PAGE, GES_SCROLL };

/* What a vertical pull starting at sy (logical row) in direction dir (> 0
 * down) may do: open a sheet (*which) or close the open one (*closing). */
static int sheet_pull_allowed(int dir, int sy, int H, int sheet, int subpage, int scroll, int maxs,
                              int *which, int *closing)
{
    int top = sy < TOP_PULL_ZONE_PX, bottom = sy >= H - BOTTOM_PULL_ZONE_PX;
    *which = *closing = 0;
    if (dir > 0) {
        if (sheet == SHEET_SMS) *closing = scroll <= 0 || sy < DEVUI_EXT_STATUSBAR_H;
        else if (!subpage && top && (scroll <= 0 || sy < DEVUI_EXT_STATUSBAR_H)) *which = SHEET_CONTROL;
    } else {
        if (sheet == SHEET_CONTROL) *closing = scroll >= maxs;
        else if (!subpage && bottom && scroll >= maxs) *which = SHEET_SMS;
    }
    return *which || *closing;
}

static int sheet_pull_target(int dir, int sy, int H, int maxs, int *which, int *closing)
{
    return sheet_pull_allowed(dir, sy, H, g_sheet, g_subpage[0] != 0, g_scroll, maxs, which, closing);
}

struct gesture_ctx {
    int H, sheet, subpage, scroll, maxs, npages;
    int back_ok;     /* an edge-back may start where the finger went down */
};

/* One decision per drag, once it has travelled the slop. */
static int gesture_classify(int sy, int dx, int dy, const struct gesture_ctx *c)
{
    int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy, which, closing;
    if (adx * adx + ady * ady < GESTURE_SLOP_PX * GESTURE_SLOP_PX) return GES_PENDING;
    if (ady >= adx * SHEET_AXIS_RATIO &&
        sheet_pull_allowed(dy > 0 ? 1 : -1, sy, c->H, c->sheet, c->subpage, c->scroll, c->maxs, &which, &closing))
        return GES_SHEET;
    if (adx * 4 >= ady * 5) {
        if (dx > 0 && c->back_ok) return GES_BACK;
        if (!c->subpage && c->npages > 1) return GES_PAGE;
        return GES_NONE;
    }
    if (ady > adx && c->maxs > 0) return GES_SCROLL;
    return GES_NONE;
}

/* A drag classified as nothing (GES_NONE) is still a tap while the finger is
 * inside the tap radius (the release path's 14 px): a key or toggle pressed
 * with a wobble works; only past it does the touch stop being a tap. */
#define TAP_RADIUS_PX 14
static int tap_still_possible(int dx, int dy)
{
    return dx * dx + dy * dy <= TAP_RADIUS_PX * TAP_RADIUS_PX;
}

/* A stroke seen only as its two ends after the release (the loop was busy):
 * no velocity, no path, so a stricter cone and a longer travel. */
static int queued_sheet_ok(int sy, int dx, int dy, int H, int sheet, int subpage, int scroll, int maxs)
{
    int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy, which, closing;
    return ady >= QUEUED_SHEET_PX && ady >= adx * QUEUED_AXIS_RATIO &&
           sheet_pull_allowed(dy > 0 ? 1 : -1, sy, H, sheet, subpage, scroll, maxs, &which, &closing);
}

/* A finger that lands on a slider or a segmented control only arms it (as
 * UISlider / a HarmonyOS slider inside a scrolling list): past CTRL_SLOP_PX a
 * mostly horizontal drag takes the control, a vertical one gives the drag to
 * the page (scroll, pull) with the value untouched, and a release inside the
 * slop is a tap that sets it there. The hit band reaches CTRL_HIT_PX above and
 * below the 14 px bar, safe now that landing on it changes nothing. */
#define CTRL_SLOP_PX 6
#define CTRL_HIT_PX  12
enum { CTRL_WAIT, CTRL_TAKE, CTRL_RELEASE };

static int ctrl_arm_decide(int dx, int dy)
{
    int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    if (adx * adx + ady * ady < CTRL_SLOP_PX * CTRL_SLOP_PX) return CTRL_WAIT;
    return adx >= ady ? CTRL_TAKE : CTRL_RELEASE;
}

/* Finger velocity over the last VEL_WINDOW_MS of samples. */
#define VEL_N 16
struct vel_track { int n, head; uint32_t t[VEL_N]; int p[VEL_N]; };

static void vel_reset(struct vel_track *v) { v->n = v->head = 0; }

/* One sample per finger move: a sample where the finger has not moved is
 * dropped (the loop runs every few ms whether the finger moves or not), so
 * the window spans real time and a finger resting before the release leaves
 * the newest sample old (VEL_STALE_MS). */
static void vel_push(struct vel_track *v, uint32_t t, int p)
{
    int last = (v->head + VEL_N - 1) % VEL_N;
    if (v->n && v->p[last] == p) return;
    if (v->n && v->t[last] == t) { v->p[last] = p; return; }
    v->t[v->head] = t; v->p[v->head] = p;
    v->head = (v->head + 1) % VEL_N;
    if (v->n < VEL_N) v->n++;
}

/* px/s, positive along increasing p; 0 with fewer than two samples or a
 * finger that rested before letting go. */
static float vel_get(const struct vel_track *v, uint32_t now)
{
    if (v->n < 2) return 0.f;
    int ni = (v->head + VEL_N - 1) % VEL_N, oi = ni;
    if (now - v->t[ni] > VEL_STALE_MS) return 0.f;
    for (int k = 1; k < v->n; k++) {
        int i = (v->head + VEL_N - 1 - k) % VEL_N;
        oi = i;
        if (v->t[ni] - v->t[i] >= VEL_WINDOW_MS) break;
    }
    uint32_t dt = v->t[ni] - v->t[oi];
    return dt ? (float)(v->p[ni] - v->p[oi]) * 1000.f / (float)dt : 0.f;
}

/* Release of a live sheet pull: travel and peak along the pull direction,
 * v its velocity (px/s, > 0 still going). A flick decides by itself; a pull
 * brought back from its deepest point cancels; otherwise the position
 * projected a little ahead must be past SHEET_COMMIT_PCT of the screen. */
static int sheet_pull_decide(int travel, int peak, float v, int H)
{
    if (v <= -SHEET_FLICK_V) return 0;
    if (v >= SHEET_FLICK_V && travel >= SHEET_FLICK_MIN_PX) return 1;
    if (peak - travel >= SHEET_REVERSE_PX && v <= 0.f) return 0;
    return (float)travel + v * SHEET_PROJECT_S >= (float)(H * SHEET_COMMIT_PCT / 100);
}

/* A quick vertical stroke of dy that was only seen after the release: slide
 * the sheet the whole way. Returns 1 when the pull was used. */
static int sheet_edge_pull(drm_disp_t *d, int sy, int dx, int dy, int maxs)
{
    int which, closing;
    if (!queued_sheet_ok(sy, dx, dy, d->height, g_sheet, g_subpage[0] != 0, g_scroll, maxs) ||
        !sheet_pull_target(dy > 0 ? 1 : -1, sy, d->height, maxs, &which, &closing))
        return 0;

    sheet_snapshot(d, g_slide_a);                 /* frame on screen now */
    g_render_quiet = 1;                           /* the next frame only feeds the slide */
    if (closing) {
        int was = g_sheet;
        subpage_close();
        render(d, active_page_path());
        sheet_snapshot(d, g_slide_b);             /* page underneath */
        g_render_quiet = 0;
        sheet_slide(d, g_slide_a, g_slide_b, was == SHEET_CONTROL, 0);
    } else {
        if (!subpage_open(which == SHEET_CONTROL ? "control.html" : "sms.html")) { g_render_quiet = 0; return 0; }
        g_sheet = which;
        render(d, active_page_path());
        sheet_snapshot(d, g_slide_b);             /* the sheet */
        g_render_quiet = 0;
        sheet_slide(d, g_slide_b, g_slide_a, which == SHEET_CONTROL, 1);
    }
    maybe_dump_fb(d);                             /* the slide ends on the rendered frame */
    return 1;
}

/* A live edge pull: the sheet follows the finger and the release finishes or
 * cancels it. g_slide_a holds the frame on screen when the pull began,
 * g_slide_b the frame on the far side (the sheet when opening, the page under
 * it when closing); the state change itself waits for the release. */
static struct {
    int active, which, closing, vis;
    int from_top;   /* edge the sheet hangs from: control center top, SMS bottom */
    int dir;        /* finger direction: +1 down, -1 up */
    int peak;       /* deepest travel so far (a pull brought back cancels) */
    struct vel_track vel;   /* finger travel over time, from the first move after the far frame */
} g_pull;

/* Rows of the moving sheet on screen for a finger travel of dy. */
static int sheet_pull_vis(int H, int dy)
{
    int travel = g_pull.dir > 0 ? dy : -dy;
    if (travel < 0) travel = 0;
    if (travel > H) travel = H;
    return g_pull.closing ? H - travel : travel;
}

static void sheet_pull_draw(drm_disp_t *d, int vis)
{
    const int H = d->height;
    const uint16_t *over = g_pull.closing ? g_slide_a : g_slide_b;
    const uint16_t *under = g_pull.closing ? g_slide_b : g_slide_a;
    if (d->width * H > 320 * 480) return;
    sheet_compose(d, over, under, g_slide_a, g_pull.from_top, vis);   /* the status bar of the frame the pull began on */
    next_show(d, 0, H - 1);
    g_pull.vis = vis;
}

/* A vertical drag heading down (dir > 0) or up: prepare the far frame
 * quietly and leave the state as it was. Returns 1 when a sheet can open or
 * close this way. */
static int sheet_pull_begin(drm_disp_t *d, int dir, int sy, int maxs)
{
    const int H = d->height;
    int which, closing;
    char sub[sizeof g_subpage], sub_path[sizeof g_subpage_path];
    int sheet = g_sheet, scroll = g_scroll;
    struct arm arm = g_arm;      /* a tap waiting for its second one goes with the page, not with the pull */

    if (!sheet_pull_target(dir, sy, H, maxs, &which, &closing)) return 0;

    snprintf(sub, sizeof sub, "%s", g_subpage);
    snprintf(sub_path, sizeof sub_path, "%s", g_subpage_path);
    sheet_snapshot(d, g_slide_a);
    g_render_quiet = 1;
    g_pull.dir = dir > 0 ? 1 : -1;
    if (closing) {
        g_pull.from_top = g_sheet == SHEET_CONTROL;   /* it leaves the way it came */
        subpage_close();
    } else {
        g_pull.from_top = which == SHEET_CONTROL;
        if (!subpage_open(which == SHEET_CONTROL ? "control.html" : "sms.html")) { g_render_quiet = 0; return 0; }
        g_sheet = which;
    }
    render(d, active_page_path());
    sheet_snapshot(d, g_slide_b);
    g_render_quiet = 0;
    /* back to where we were until the release decides */
    snprintf(g_subpage, sizeof g_subpage, "%s", sub);
    snprintf(g_subpage_path, sizeof g_subpage_path, "%s", sub_path);
    g_sheet = sheet;
    g_scroll = scroll;
    g_arm = arm;
    invalidate_render_html_cache();

    g_pull.active = 1;
    g_pull.which = which;
    g_pull.closing = closing;
    g_pull.vis = closing ? H : 0;
    g_pull.peak = 0;
    vel_reset(&g_pull.vel);   /* the far frame took a while: velocity starts after it */
    return 1;
}

/* Every finger sample of a live pull (dy from the touch-down); draws only when draw. */
static void sheet_pull_track(drm_disp_t *d, int dy, uint32_t now, int draw)
{
    int travel = g_pull.dir > 0 ? dy : -dy;
    if (!g_pull.active) return;
    if (travel > g_pull.peak) g_pull.peak = travel;
    vel_push(&g_pull.vel, now, travel);
    if (draw) sheet_pull_draw(d, sheet_pull_vis(d->height, dy));
}

/* Release: sheet_pull_decide (position, flick, pulled back) says whether the
 * sheet goes the rest of the way or springs back; either way from where the
 * finger left it. */
static void sheet_pull_end(drm_disp_t *d, int dy, uint32_t now)
{
    const int H = d->height;
    int travel = g_pull.dir > 0 ? dy : -dy;
    int commit = sheet_pull_decide(travel, g_pull.peak, vel_get(&g_pull.vel, now), H);
    int from = g_pull.vis;
    int to = commit != g_pull.closing ? H : 0;
    int ms = SHEET_SLIDE_MS * abs(to - from) / H;
    uint32_t t0 = millis();

    if (!g_pull.active) return;
    if (ms < 60) ms = 60;
    for (;;) {
        float t = (float)(millis() - t0) / (float)ms;
        if (t > 1.f) t = 1.f;
        float e = 1.f - (1.f - t) * (1.f - t) * (1.f - t);
        sheet_pull_draw(d, from + (int)((float)(to - from) * e + (to > from ? .5f : -.5f)));
        if (t >= 1.f) break;
    }
    g_pull.active = 0;
    if (!commit) return;
    if (g_pull.closing) {
        subpage_close();
    } else if (subpage_open(g_pull.which == SHEET_CONTROL ? "control.html" : "sms.html")) {
        g_sheet = g_pull.which;
    }
    invalidate_render_html_cache();
    render(d, active_page_path());
}

/* Edge swipe back on a second-level page: a drag that starts on the left edge
 * moves the page right with the finger and uncovers, slightly dimmed, the page
 * it returns to (g_slide_a: the page as it was, g_slide_b: the one beneath).
 * Past BACK_COMMIT_PX, or on a quick flick, it slides off and goes back;
 * otherwise it slides back into place. Pulled sheets close by their own pull. */
#define BACK_EDGE_PX   24
#define BACK_COMMIT_PX 100
#define BACK_FLICK_MS  250
#define BACK_SLIDE_MS  220
static struct { int active, x; } g_back;

/* The back pill of a second-level page is 58 x 32 px; a tap that hits nothing
 * in the band around it (from the left edge to SUBBACK_SLOP_X past it, from
 * under the status bar to SUBBACK_SLOP_Y below it: about 80 x 46 px) is the
 * back button too, a 44 pt-class target. A pulled sheet has no back pill. */
#define SUBBACK_SLOP_X 24   /* litehtml reports the pill's content box: its 12 px padding is inside this */
#define SUBBACK_SLOP_Y 4
static int subback_hit(int x, int y)
{
    int bx, by, bw, bh;
    if (!g_subpage[0] || g_sheet || !html_view_rect(".subback", &bx, &by, &bw, &bh)) return 0;
    return x >= 0 && x < bx + bw + SUBBACK_SLOP_X &&
           y >= DEVUI_EXT_STATUSBAR_H && y < by + bh + SUBBACK_SLOP_Y;
}

/* Small controls answer a near miss: drawn 14 to 40 px tall, they take a tap up to `up` px above and below them (about
 * 44 px in all). Only where the tap hit nothing itself; the nearest one wins. Keys, cards and the buttons that ask or
 * reset are not here: they keep their drawn size. */
static const char *near_action(int x, int y)
{
    static const struct { const char *sel; int side, up; } k[] = {
        { "a.sw", 8, 8 }, { "a.rev", 9, 12 }, { "a.slider", 0, 14 }, { "a.segc", 0, 4 }, { "a.wfeye", 0, 4 },
        { "a.subr", 10, 6 }, { "a.aoff", 0, 6 }, { "a.aoff-on", 0, 6 },
        { "a.hf", 6, 12 } };   /* the lines of the home page: an update, the SIM */
    int best = 1000, px = 0, py = 0;
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
        for (int j = 0, bx, by, bw, bh; html_view_rect_nth(k[i].sel, j, &bx, &by, &bw, &bh); j++) {
            if (bw <= 0 || bh <= 0 || x < bx - k[i].side || x >= bx + bw + k[i].side) continue;
            int d = y < by ? by - y : y >= by + bh ? y - by - bh + 1 : 0;
            if (d > k[i].up || d >= best) continue;
            best = d;
            px = x < bx ? bx : x >= bx + bw ? bx + bw - 1 : x;
            py = by + bh / 2;
        }
    return best < 1000 ? html_view_click((float)px, (float)py) : "";
}

/* The link a tap at x, y means: what it hit, else a near miss of the back pill or of a small control. */
static const char *tap_action(int x, int y)
{
    const char *act = html_view_click((float)x, (float)y);
    if (strncmp(act, "act:", 4) && subback_hit(x, y)) return "act:backfunc";
    if (strncmp(act, "act:", 4) && y >= DEVUI_EXT_STATUSBAR_H) {
        const char *near = near_action(x, y);
        if (!strncmp(near, "act:", 4)) return near;
    }
    return act;
}

static int back_pull_ok(int down_x)
{
    return g_subpage[0] && !g_sheet && !g_modal && g_sms_open < 0 && down_x <= BACK_EDGE_PX;
}

/* RGB565 run scaled by k/256: the uncovered page is dimmed toward black. */
static void dim565(uint16_t *dst, const uint16_t *src, int n, int k)
{
    for (int i = 0; i < n; i++) {
        unsigned v = src[i];
        dst[i] = (uint16_t)(((((v >> 11) & 31) * k >> 8) << 11) | ((((v >> 5) & 63) * k >> 8) << 5) | ((v & 31) * k >> 8));
    }
}

/* The page shifted right by off over the dimmed page beneath. Snapshots are
 * physical frames, so on the rotated U60 panel the shift runs the other way. */
static void back_draw(drm_disp_t *d, int off)
{
    const int W = d->width, H = d->height;
    if (W * H > 320 * 480) return;
    if (off < 0) off = 0;
    if (off > W) off = W;
    int k = 256 - 80 * (W - off) / W;             /* darker while mostly covered */
    int pin = wp_pinned(d);
    for (int y = 0; y < H; y++) {                  /* logical rows, into g_next */
        uint16_t *row = &g_next[(size_t)y * W], tmp[320];
        snap_row(d, g_slide_a, y, tmp);
        if (y < DEVUI_EXT_STATUSBAR_H) {           /* the status bar stays put */
            memcpy(row, tmp, (size_t)W * sizeof *row);
            continue;
        }
        memcpy(row + off, tmp, (size_t)(W - off) * sizeof *row);   /* the page moved right by off */
        if (pin && off > 0 && !html_view_bg_fix_row(g_slide_a, row + off, y, off, W - off, -off, 0)) {
            const uint16_t *wp = &g_wpl[(size_t)y * 320];
            wp_key(row + off, row + off, W - off, wp, wp + off);
        }
        snap_row(d, g_slide_b, y, tmp);
        dim565(row, tmp, off, k);
    }
    next_show(d, 0, H - 1);
    g_back.x = off;
}

static int back_pull_begin(drm_disp_t *d)
{
    char sub[sizeof g_subpage], sub_path[sizeof g_subpage_path];
    int scroll = g_scroll;
    struct arm arm = g_arm;
    if ((size_t)d->pitch_px * d->height > 320 * 480) return 0;
    snprintf(sub, sizeof sub, "%s", g_subpage);
    snprintf(sub_path, sizeof sub_path, "%s", g_subpage_path);
    sheet_snapshot(d, g_slide_a);
    g_render_quiet = 1;
    subpage_back();
    render(d, active_page_path());
    sheet_snapshot(d, g_slide_b);
    g_render_quiet = 0;
    snprintf(g_subpage, sizeof g_subpage, "%s", sub);   /* back where we were until the release */
    snprintf(g_subpage_path, sizeof g_subpage_path, "%s", sub_path);
    g_scroll = scroll;
    g_arm = arm;
    invalidate_render_html_cache();
    g_back.active = 1;
    g_back.x = 0;
    return 1;
}

static void back_pull_end(drm_disp_t *d, int dx, int quick)
{
    const int W = d->width;
    int commit = dx >= BACK_COMMIT_PX || (quick && dx >= 30);
    int from = g_back.x, to = commit ? W : 0;
    int ms = BACK_SLIDE_MS * abs(to - from) / W;
    uint32_t t0 = millis();

    if (!g_back.active) return;
    if (ms < 60) ms = 60;
    for (;;) {
        float t = (float)(millis() - t0) / (float)ms;
        if (t > 1.f) t = 1.f;
        float e = 1.f - (1.f - t) * (1.f - t) * (1.f - t);
        back_draw(d, from + (int)((float)(to - from) * e + (to > from ? .5f : -.5f)));
        if (t >= 1.f) break;
    }
    g_back.active = 0;
    if (!commit) return;
    subpage_back();
    g_modal = 0;
    g_sms_open = -1;
    invalidate_render_html_cache();
    render(d, active_page_path());
}

static void capture_fb(drm_disp_t *d);   /* fwd: fb snapshot for modal overlay */
static void render_sms_overlay(drm_disp_t *d, int restore_background);

/* what was typed on the PIN pad is forgotten */
static void pin_drop(void)
{
    memset(g_pin_entry, 0, sizeof g_pin_entry);
    memset(g_pin_first, 0, sizeof g_pin_first);
    g_pin_miss = g_lock_err = 0;
}

/* Locking (screen off, the idle minute, the power key, start) leaves nothing
 * half open: a message dialog, a band / signal dialog, a pulled sheet, the home
 * speed test, an armed delete / power / restart tap.  An overlay replaces the
 * document taps go to (html_view_render_overlay), so one left open over the
 * locked preview or the PIN pad hid "长按解锁" and took the pad's taps: the
 * screen looked frozen.  An ordinary subpage stays and comes back on unlock. */
static void enter_lock(int setup)
{
    g_lock_state = setup ? 2 : 1;
    g_lock_hold = 0;
    pin_drop();
    g_scroll = 0;
    arm_clear();
    g_modal = 0;
    g_sms_open = -1;
    g_sms_scroll = g_sms_scroll_max = 0;
#ifdef DEVUI_PLAIN_OPENWRT
    g_sms_del_armed = -1;
    g_sms_del_until = 0;
#endif
    g_pwr_confirm = 0;
    g_ota_confirm_until = 0;
    g_st_home_open = 0;
#ifdef DEVUI_PLAIN_OPENWRT
    g_tfcard_arm[0] = 0;            /* TOPFLOW: an armed card switch / mode / aggregation tap */
    g_tfcard_arm_until = 0;
    g_tfmode_arm[0] = 0;
    g_tfmode_arm_until = 0;
    if (!strcmp(g_subpage, "wifiqr.html")) subpage_close();   /* the password is not left behind the lock */
    g_qr_text[0] = 0;
#endif
    g_agg_armed_until = 0;
    if (g_sheet) subpage_close();   /* a pulled sheet goes back where it came from */
    g_pull.active = 0;
    g_back.active = 0;
    invalidate_render_html_cache();
}

/* A key of the PIN pad; the fourth digit is the answer, there is no confirm key.  Setting a PIN on the U60 takes it
 * twice.  Returns 1 when what is typed starts over (the taps still queued were for what was there before); the digit
 * that ended it tapped again at once is the same finger bouncing. */
static int pin_key(const char *k, uint32_t now)
{
    static char last;
    int len = (int)strlen(g_pin_entry);
    if (!strcmp(k, "del")) {
        if (len > 0) g_pin_entry[len - 1] = 0;
        g_lock_err = g_pin_miss = 0;
        return 0;
    }
    if (k[0] < '0' || k[0] > '9' || k[1]) return 0;
    if (g_lock_state == 2 && !len && last == k[0] && (g_pin_first[0] || g_pin_miss) &&
        (int32_t)(now - g_pin_turn_at) < ARM_DUP_MS) return 0;
    last = k[0];
    if (len < 4) { g_pin_entry[len] = k[0]; g_pin_entry[len + 1] = 0; len++; g_lock_err = g_pin_miss = 0; }
    if (len < 4) return 0;
    if (g_lock_state != 2) {
        int ok = !strcmp(g_pin_entry, g_pin);
        g_pin_entry[0] = 0;
        g_lock_err = !ok;                      /* wrong: keep the pad, show the error */
        if (ok) g_lock_state = 0;
        return 0;
    }
    g_pin_turn_at = now;
    if (!dev_is_tf() && !g_pin_first[0]) {     /* typed once: again, from nothing */
        memcpy(g_pin_first, g_pin_entry, sizeof g_pin_first);
        g_pin_entry[0] = 0;
        return 1;
    }
    if (!dev_is_tf() && strcmp(g_pin_entry, g_pin_first)) {
        pin_drop();
        g_pin_miss = 1;
        return 1;
    }
    save_pin(g_pin_entry);                     /* store + enable */
    pin_drop();
    g_lock_state = 0;
    return 1;
}

/* No dialog is ever drawn over, or takes the taps of, the lock screen. */
static int modal_visible(void)      { return !g_lock_state && g_modal && (SIG_SETTINGS || g_modal != 4); }
static int sms_dialog_visible(void) { return !g_lock_state && g_sms_open >= 0; }

static void maybe_dump_fb(drm_disp_t *d)
{
    if (access("/tmp/u60-dumpfb", F_OK) != 0) return;
    FILE *f = fopen("/tmp/fb.dump", "wb");
    if (!f) return;
    const int W = d->width, H = d->height, pp = d->pitch_px;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            uint16_t px = fb_get(d, x, y);
            fwrite(&px, sizeof px, 1, f);
        }
    }
    fclose(f);
}

static void live_render(const char *path);

static void render(drm_disp_t *disp, const char *path)
{
    if (g_live_run && !g_render_quiet && !modal_visible() && !sms_dialog_visible()) { live_render(path); return; }
    tx_wait();
    g_scrollbuf_ok = 0;   /* the page may have changed: scroll from a fresh buffer */
    const char *html = page_html(path);
    if (!html) return;
    int special_page = strstr(path, "menu.html") || strstr(path, "lockscreen.html");
    int scroll = special_page ? 0 : g_scroll;
    size_t html_len = strlen(html);
    int is_speedtest = path_is_speedtest(path);
    int has_charts = strstr(path, "charts.html") != NULL;
    char css_path[200];
    snprintf(css_path, sizeof css_path, "%s/style.css", UI_DIR);
    long long css_mtime = file_mtime_ns(css_path);
    if (is_speedtest) {
        snprintf(css_path, sizeof css_path, "%s/speedtest.css", UI_DIR);
        css_mtime ^= file_mtime_ns(css_path);
    }
    int cacheable = html_len > 0 && html_len < sizeof(g_render_html_cache);
    static int season_was;              /* the page kept was painted with other holiday decorations, or with none */
    if (season_was != season_stamp()) { season_was = season_stamp(); invalidate_render_html_cache(); }
    int reuse = cacheable && !has_charts &&
                 g_render_html_cache_scroll == scroll &&
                 g_render_html_cache_modal == g_modal &&
                 g_render_html_cache_sms_open == g_sms_open &&
                 g_render_html_cache_lock == g_lock_state &&
                 g_render_html_cache_css_mtime == css_mtime &&
                 g_render_html_cache_len == html_len &&
                 !strcmp(g_render_html_cache_path, path) &&
                 !strncmp(g_render_html_cache, html, html_len);
    size_t fb_px = (size_t)disp->pitch_px * disp->height;
    if (fb_px > sizeof g_render_base / sizeof g_render_base[0]) reuse = cacheable = 0;
    html_view_set_scroll(scroll);
    if (reuse) {
        memcpy(disp->fb, g_render_base, fb_px * sizeof(uint16_t));
        html_view_bg_copy(disp->fb, g_render_base);
    } else {
        season_next(path, g_lock_state == 1, g_st_home_open);
        g_page_h = html_view_render_html(html);
        draw_carriers();
        if (cacheable) {
            memcpy(g_render_html_cache, html, html_len + 1);
            g_render_html_cache_len = html_len;
            snprintf(g_render_html_cache_path, sizeof g_render_html_cache_path, "%s", path);
            g_render_html_cache_scroll = scroll;
            g_render_html_cache_modal = g_modal;
            g_render_html_cache_sms_open = g_sms_open;
            g_render_html_cache_lock = g_lock_state;
            g_render_html_cache_css_mtime = css_mtime;
            memcpy(g_render_base, disp->fb, fb_px * sizeof(uint16_t));
            html_view_bg_copy(g_render_base, disp->fb);
        } else {
            invalidate_render_html_cache();
        }
    }
    draw_charts();      /* native polylines into any #chart-* placeholders */
    draw_dials();       /* gauges, home ring and icons into their placeholders */
    season_anim_draw(); /* subtle New Year twinkle glints when animating */
    draw_func_icons();  /* function-list icons */
    if (!g_lock_state && (is_speedtest || g_st_home_open)) draw_speedtest_widgets();
    draw_native_statusbar();
    draw_sms_icon();    /* native envelope in the status bar when unread SMS */
    if (strstr(path, "menu.html")) draw_power_menu();   /* round power buttons */
    if (g_lock_state == 1) draw_lock_icon();   /* locked preview: lock glyph */
    int H = disp->height, maxs = g_page_h - H;
    (void)maxs;
    if (modal_visible()) {                            /* dim page + second-level dialog */
        html_view_fill_rect(0, 28, disp->width, H - 28, 0, 0, 0, 150);
        capture_fb(disp);                             /* snapshot page+dim for fast modal refresh */
        html_view_render_overlay(modal_html());
    } else if (sms_dialog_visible()) {                /* dim page + SMS detail dialog */
        html_view_fill_rect(0, 28, disp->width, H - 28, 0, 0, 0, 150);
        capture_fb(disp);
        render_sms_overlay(disp, 0);
    }
    if (g_render_quiet) return;
    drm_disp_present(disp, 0, disp->height - 1);
    maybe_dump_fb(disp);
}

static void render_ext_view(drm_disp_t *disp, devui_ext_t *ext)
{
    tx_wait();
    devui_ext_render(ext, disp);
    draw_native_statusbar();
    draw_sms_icon();
    drm_disp_dirty(disp, 0, 0, disp->width - 1, disp->height - 1);
    maybe_dump_fb(disp);
}

/* Offscreen page bitmaps (logical, no rotation) for slide transitions.
 * During a drag: g_bufA = left page, g_bufB = right page (windowed by offset o:
 * window column x shows [left|right][x+o], o in 0..W). */
static uint16_t g_bufA[320 * 480], g_bufB[320 * 480];

/* Status bar stays pinned during a swipe (only the content below slides), so
 * we keep the already-rendered native status bar rows untouched and only
 * update the content area beneath it. */
#define SBAR_H DEVUI_EXT_STATUSBAR_H
/* Keep only a tiny hysteresis so page/scroll drags respond immediately,
 * without turning every resting-finger jitter into a swipe. */
#define DRAG_START_PX 2
#define DRAG_CANCEL_PX 8
#define SCROLL_INERTIA_MIN_V 180.0f
#define SCROLL_INERTIA_MAX_V 2200.0f
#define SCROLL_INERTIA_DECEL 3600.0f
#define STATE_RENDER_THROTTLE_MS 1500
#define STATE_RENDER_IDLE_THROTTLE_MS 2500
#define EXT_BACK_EDGE_PX 24
#define EXT_BACK_COMMIT_PX 56
#define EXT_BACK_MAX_DY 44
#define TOUCH_FRAME_MIN_MS 16
#define TOUCH_QUIET_MS 350
#define QUEUED_SWIPE_PX 52
#define QUEUED_SCROLL_PX 28
#define IDLE_SLEEP_ON_US 8000
#define MOTION_SLEEP_US 2000

static int motion_frame_due(uint32_t now, uint32_t *last)
{
    if (*last == 0 || now - *last >= TOUCH_FRAME_MIN_MS) {
        *last = now;
        return 1;
    }
    return 0;
}

static float clamp_scroll_v(float v)
{
    if (v >  SCROLL_INERTIA_MAX_V) return  SCROLL_INERTIA_MAX_V;
    if (v < -SCROLL_INERTIA_MAX_V) return -SCROLL_INERTIA_MAX_V;
    return v;
}

static void compose_frame(drm_disp_t *d, int o)
{
    const int W = d->width, H = d->height;
    int left;
    if (o < 0) o = 0; if (o > W) o = W;
    left = W - o;
    if (W * H > 320 * 480) return;
    int pin = wp_pinned(d);
    for (int y = SBAR_H; y < H; y++) {   /* into g_next while the last frame is sent */
        const uint16_t *lr = g_bufA + (size_t)y * W, *rr = g_bufB + (size_t)y * W;
        uint16_t *row = &g_next[(size_t)y * W];
        memcpy(row, lr + o, (size_t)left * sizeof *row);
        memcpy(row + left, rr, (size_t)o * sizeof *row);
        if (pin) {   /* the pages slide, the wallpaper and the glass over it stay */
            const uint16_t *wp = &g_wpl[(size_t)y * 320];
            if (!html_view_bg_fix_row(g_bufA, row, y, 0, left, o, 0)) wp_key(row, row, left, wp + o, wp);
            if (!html_view_bg_fix_row(g_bufB, row + left, y, left, o, -left, 0)) wp_key(row + left, row + left, o, wp, wp + left);
        }
    }
    tx_wait();
    html_view_bg_drop(d->fb);
    for (int y = SBAR_H; y < H; y++) fb_put_row(d, y, 0, &g_next[(size_t)y * W], W);
    /* Only the content area below the status bar changes during a horizontal swipe. */
    tx_send(d, SBAR_H, H - 1);
    maybe_dump_fb(d);
}

/* Render the page pair for a drag direction into A(left)/B(right). dir>0 = next.
 * The current page keeps its scroll; the target page comes in at the top. */
static int render_page_to_pair_buf(uint16_t *buf, const char *path, const char *html, int scroll)
{
    if (!html) return 0;
    season_capture(0);
    season_next(path, g_lock_state == 1, g_st_home_open);
    int h = html_view_render_to_scroll(buf, html, scroll);
    season_capture(1);
    html_view_target_begin(buf, scroll);
    draw_carriers();
    draw_charts();
    draw_dials();
    draw_func_icons();
    if (!g_lock_state && (path_is_speedtest(path) || g_st_home_open)) draw_speedtest_widgets();
    draw_native_statusbar();
    draw_sms_icon();
    html_view_target_end();
    return h;
}

/* render() while the clip plays: the page off screen, then handed over. */
static void live_render(const char *path)
{
    const char *html = page_html(path);
    if (!html) return;
    int scroll = strstr(path, "menu.html") || strstr(path, "lockscreen.html") ? 0 : g_scroll;
    g_scrollbuf_ok = 0;
    html_view_set_scroll(scroll);
    g_page_h = render_page_to_pair_buf(g_live_back, path, html, scroll);
    html_view_target_begin(g_live_back, scroll);
    if (strstr(path, "menu.html")) draw_power_menu();
    if (g_lock_state == 1) draw_lock_icon();
    html_view_target_end();
    invalidate_render_html_cache();
    pthread_mutex_lock(&g_lp_mu);
    uint16_t *t = g_live_next;
    g_live_next = g_live_back;
    g_live_back = t;
    html_view_live_snap(g_live_next);
    g_lp_new = 1;
    pthread_cond_broadcast(&g_lp_cv);
    pthread_mutex_unlock(&g_lp_mu);
}

/* The current page for a swipe is the frame on screen (unrotated), unless a
 * dialog or toast covers it; only the target page needs rendering, so the
 * page follows the finger sooner. */
static void prep_current(const drm_disp_t *d, uint16_t *buf)
{
    const int W = d->width, H = d->height;
    if (modal_visible() || sms_dialog_visible() || g_toast[0] || W * H > 320 * 480) {
        html_view_set_scroll(g_scroll);
        render_page_to_pair_buf(buf, g_pages[g_cur], page_html(g_pages[g_cur]), g_scroll);
        return;
    }
    for (int y = 0; y < H; y++) {
        uint16_t *dp = buf + (size_t)y * W;
        for (int x = 0; x < W; x++) dp[x] = fb_get(d, x, y);
    }
    html_view_bg_copy(buf, d->fb);   /* and what of the ground shows in it */
}

/* The target page as it shows once it is current (its page dot lit). */
static int g_pair_h;   /* page height of the target prep_target rendered */

static void prep_target(uint16_t *buf, int target)
{
    int cur = g_cur;
    g_cur = target;
    html_view_set_scroll(0);
    g_pair_h = render_page_to_pair_buf(buf, g_pages[target], page_html(g_pages[target]), 0);
    g_cur = cur;
}

static void prep_pair(const drm_disp_t *d, int target, int dir)
{
    if (dir > 0) {   /* next: left=current, right=target */
        prep_current(d, g_bufA);
        prep_target(g_bufB, target);
    } else {         /* prev: left=target, right=current */
        prep_current(d, g_bufB);
        prep_target(g_bufA, target);
    }
    html_view_set_scroll(g_scroll);
}

/* A committed swipe ends with the target page full on screen, just as
 * prep_target rendered it into buf (the page rendered last, so taps already
 * hit it): keep that frame rather than render the page again, so a quick run
 * of swipes is not held up. The next refresh brings newer data. */
static void swipe_land(drm_disp_t *d, const uint16_t *buf, int target)
{
    g_scrollbuf_ok = 0;
    g_cur = target;
    g_scroll = 0;
    if (g_pair_h > 0) g_page_h = g_pair_h;
    html_view_set_scroll(0);
    html_view_bg_copy(d->fb, buf);
    invalidate_render_html_cache();
}

/* Settle the offset from o0 to o1, eased out; the panel paces the frames. */
static void anim_o(drm_disp_t *d, int o0, int o1)
{
    int dist = o1 > o0 ? o1 - o0 : o0 - o1;
    uint32_t dur = 90 + (uint32_t)dist / 4, t0 = millis();
    for (;;) {
        float t = (float)(millis() - t0) / (float)dur;
        if (t >= 1.f) break;
        float e = 1.f - (1.f - t) * (1.f - t) * (1.f - t);
        compose_frame(d, o0 + (int)((float)(o1 - o0) * e + (o1 > o0 ? .5f : -.5f)));
    }
    compose_frame(d, o1);
}

/* Smooth vertical scrolling: the full page is pre-rendered once into g_scrollbuf
 * (logical, unrotated); each drag frame just blits the visible window + scrollbar
 * without re-parsing/re-layout, so it keeps up like the horizontal swipe. */
#define SCROLLMAX 2048
static uint16_t g_scrollbuf[320 * SCROLLMAX];
static int g_scroll_h;

/* The page in g_scrollbuf is kept for the next scroll of the same page as
 * long as nothing rendered the page meanwhile, so a run of flicks starts
 * each one at once instead of rendering the whole page again. */
static char g_scrollbuf_path[200];
static int g_scrollbuf_bufh, g_scrollbuf_rh;

/* Render path into g_scrollbuf (bufh rows) unless it is there already;
 * returns its content height. */
static int scrollbuf_prepare(const char *path, int bufh)
{
    if (g_scrollbuf_ok && g_scrollbuf_bufh == bufh && !strcmp(g_scrollbuf_path, path)) return g_scrollbuf_rh;
    const char *hp = page_html(path);
    if (!hp) return g_page_h;
    season_capture(0);
    season_next(path, g_lock_state == 1, g_st_home_open);
    g_scrollbuf_rh = html_view_render_tall(g_scrollbuf, hp, bufh);
    season_capture(1);
    snprintf(g_scrollbuf_path, sizeof g_scrollbuf_path, "%s", path);
    g_scrollbuf_bufh = bufh;
    g_scrollbuf_ok = 1;
    return g_scrollbuf_rh;
}

static void scroll_blit(drm_disp_t *d, int scroll)
{
    const int W = d->width, Hh = d->height;
    if (W * Hh > 320 * 480) return;
    int pin = wp_pinned(d);
    for (int y = SBAR_H; y < Hh; y++) {   /* into g_next while the last frame is sent */
        int sy = y + scroll;
        uint16_t *row = &g_next[(size_t)y * W];
        if (sy < 0 || sy >= g_scroll_h) { memset(row, 0, (size_t)W * sizeof *row); continue; }
        memcpy(row, &g_scrollbuf[(size_t)sy * W], (size_t)W * sizeof *row);
        if (pin && !html_view_bg_fix_row(g_scrollbuf, row, y, 0, W, 0, scroll))   /* the wallpaper stays */
            wp_key(row, row, W, html_view_wallpaper_row(sy), &g_wpl[(size_t)y * 320]);
    }
    html_view_set_scroll(scroll);
    /* the page buffer has no native drawings: add them for this window, into
     * g_next too (still while the last frame is sent), below the pinned
     * status bar */
    html_view_target_begin(g_next, scroll);
    html_view_set_clip_top(SBAR_H);
    draw_carriers();
    draw_charts();
    draw_dials();
    draw_func_icons();
    if (!g_lock_state && (path_is_speedtest(active_page_path()) || g_st_home_open)) draw_speedtest_widgets();
    html_view_set_clip_top(0);
    html_view_target_end();
    tx_wait();
    html_view_bg_drop(d->fb);
    for (int y = SBAR_H; y < Hh; y++) fb_put_row(d, y, 0, &g_next[(size_t)y * W], W);
    /* The native status bar is pinned; dragging only changes the content below it. */
    tx_send(d, SBAR_H, Hh - 1);
}

/* fb snapshot for fast overlay refresh (modal toggles, segmented-control drag):
 * avoids re-laying-out the whole page on every interaction. */
static uint16_t g_overbg[320 * 480];
static void capture_fb(drm_disp_t *d)
{
    memcpy(g_overbg, d->fb, (size_t)d->pitch_px * d->height * sizeof(uint16_t));
    html_view_bg_copy(g_overbg, d->fb);
}
static void restore_fb(drm_disp_t *d)
{
    tx_wait();
    memcpy(d->fb, g_overbg, (size_t)d->pitch_px * d->height * sizeof(uint16_t));
    html_view_bg_copy(d->fb, g_overbg);
}

static int sms_scroll_metrics(void)
{
    int bx, by, bw, bh;
    int vx, vy, vw, vh;
    int old_scroll = g_sms_scroll;

    if (html_view_rect("#smsview", &vx, &vy, &vw, &vh) &&
        html_view_rect("#smsbody", &bx, &by, &bw, &bh)) {
        g_sms_view_x = vx;
        g_sms_view_y = vy;
        g_sms_view_w = vw;
        g_sms_view_h = vh;
        g_sms_scroll_max = bh > vh ? bh - vh : 0;
    } else {
        g_sms_view_x = g_sms_view_y = g_sms_view_w = g_sms_view_h = 0;
        g_sms_scroll_max = 0;
    }
    g_sms_scroll = clampi(g_sms_scroll, 0, g_sms_scroll_max);
    return g_sms_scroll != old_scroll;
}

static int sms_point_in_view(int x, int y)
{
    return g_sms_view_w > 0 && g_sms_view_h > 0 &&
           x >= g_sms_view_x && x < g_sms_view_x + g_sms_view_w &&
           y >= g_sms_view_y && y < g_sms_view_y + g_sms_view_h;
}

/* Redraw only the SMS dialog while dragging; the dimmed page remains cached. */
static void render_sms_overlay(drm_disp_t *d, int restore_background);

/* A tap in the message dialog: close; on plain OpenWrt also reply (writing a message to its sender) and delete
 * (asked twice). */
static void sms_dialog_act(const char *act, touch_input_t *touch, int *need_render, drm_disp_t *d, uint32_t now)
{
    if (!strcmp(act, "act:smsclose")) { sms_close(touch, need_render); return; }
#ifdef DEVUI_PLAIN_OPENWRT
    if (!strcmp(act, "act:smsdel") && g_sms_open > 0) {
        if (g_sms_del_armed == g_sms_open && now < g_sms_del_until) {
            char p[48];
            snprintf(p, sizeof p, "{\"id\":%ld}", g_sms_open);
            datad_control_async("sms.delete", p, NULL);
            sms_gone_add(g_sms_open, now);
            g_sms_del_armed = -1;
            sms_close(touch, need_render);
        } else {
            g_sms_del_armed = g_sms_open;
            g_sms_del_until = now + 4000;
            render_sms_overlay(d, 1);
            drm_disp_present(d, 0, d->height - 1);
        }
        return;
    }
    if (!strcmp(act, "act:smsreply")) {
        size_t o = 0;
        for (const char *p = g_sms_num; *p && o + 1 < sizeof g_cmp_num; p++)   /* a number to answer, if it is one */
            if (isdigit((unsigned char)*p) || (*p == '+' && !o)) g_cmp_num[o++] = *p;
        g_cmp_num[o] = 0;
        g_cmp_text[0] = 0;
        g_cmp_field = o ? 1 : 0;
        g_cmp_layer = 0;
        sms_close(touch, need_render);
        if (subpage_open("smsnew.html")) invalidate_render_html_cache();
    }
#else
    (void)d; (void)now;
#endif
}

static void render_sms_overlay(drm_disp_t *d, int restore_background)
{
    if (restore_background) restore_fb(d);
    html_view_render_overlay(sms_modal_html());
    if (sms_scroll_metrics()) {
        restore_fb(d);
        html_view_render_overlay(sms_modal_html());
        (void)sms_scroll_metrics();
    }
    if (g_sms_scroll_max > 0 && g_sms_view_h > 0) {
        int content_h = g_sms_view_h + g_sms_scroll_max;
        int thumb_h = g_sms_view_h * g_sms_view_h / content_h;
        int travel, thumb_y;
        if (thumb_h < 18) thumb_h = 18;
        if (thumb_h > g_sms_view_h) thumb_h = g_sms_view_h;
        travel = g_sms_view_h - thumb_h;
        thumb_y = g_sms_view_y + g_sms_scroll * travel / g_sms_scroll_max;
        html_view_fill_round_rect(g_sms_view_x + g_sms_view_w - 3, thumb_y,
                                  3, thumb_h, 2, 0x8a, 0x92, 0x9d, 190);
    }
    drm_disp_dirty(d, 0, 0, d->width - 1, d->height - 1);
}

/* Redraw the modal over the cached dimmed page (fast: no page relayout). */
static void render_modal_overlay(drm_disp_t *d)
{
    restore_fb(d);
    html_view_render_overlay(modal_html());
    drm_disp_dirty(d, 0, 0, d->width - 1, d->height - 1);
}

static void handle_modal_tap(drm_disp_t *disp, int x, int y, uint32_t now,
                             int *need_render, int *animating)
{
    const char *act = html_view_click((float)x, (float)y);

    if (g_modal == 4) {
        if (strncmp(act, "act:", 4)) return;
        const char *a = act + 4;
        if (!SIG_SETTINGS && (!strcmp(a, "sigread") || !strcmp(a, "sigparse"))) {
            g_modal = 0;                 /* never opened there (modal_for); nothing to switch */
            *need_render = 1;
        } else if (!strcmp(a, "sigread")) {
            g_sig_read = !g_sig_read;
            (void)datad_set_signal_read(g_sig_read);
            signal_async_publish(NULL, 0);
            save_settings();
            snprintf(g_toast, sizeof g_toast, "信令读取已%s", g_sig_read ? "开启" : "关闭");
            g_toast_until = now + 1600;
            invalidate_render_html_cache();
            *need_render = 1;
        } else if (!strcmp(a, "sigparse")) {
            g_sig_parse = !g_sig_parse;
            (void)datad_set_signal_parse(g_sig_parse);
            signal_async_publish(NULL, 0);
            save_settings();
            rescan_pages_keep_current();
            invalidate_render_html_cache();
            snprintf(g_toast, sizeof g_toast, "信令解析已%s", g_sig_parse ? "开启" : "关闭");
            g_toast_until = now + 1600;
            *need_render = 1;
        } else if (!strcmp(a, "closemodal")) {
            g_modal = 0;
            *need_render = 1;
        }
        return;
    }

    char *sel = g_modal == 1 ? g_sel_sa : g_modal == 2 ? g_sel_nsa : g_sel_lte;
    const char *uni = g_modal == 1 ? g_uni_sa : g_modal == 2 ? g_uni_nsa : g_uni_lte;
    if (!strncmp(act, "act:", 4)) {
        const char *a = act + 4;
        if (!strncmp(a, "bsa:", 4) || !strncmp(a, "bnsa:", 5) || !strncmp(a, "blte:", 5)) {
            band_toggle(sel, 256, strchr(a, ':') + 1);
            render_modal_overlay(disp);
            *animating = 1;
        } else if (!strcmp(a, "mall")) {
            if (!strcmp(sel, uni)) sel[0] = 0;
            else snprintf(sel, 256, "%s", uni);
            render_modal_overlay(disp);
            *animating = 1;
        } else if (!strcmp(a, "minv")) {
            char u[256], out[256];
            int o = 0;
            snprintf(u, sizeof u, "%s", uni);
            for (char *tk = strtok(u, ","); tk; tk = strtok(NULL, ","))
                if (!band_in(sel, tk))
                    o += snprintf(out + o, sizeof out - o, "%s%s", o ? "," : "", tk);
            out[o] = 0;
            snprintf(sel, 256, "%s", out);
            render_modal_overlay(disp);
            *animating = 1;
        } else if (!strcmp(a, "mapply")) {
            if (sel[0]) {
                char params[300], cmd[360];
                snprintf(params, sizeof params, "{\"bands\":\"%s\"}", sel);
                if (g_modal == 3)
                    snprintf(cmd, sizeof cmd,
                             "ubus call zte_nwinfo_api nwinfo_set_lte_ext_band '{\"lte_band\":\"%s\"}' >/dev/null 2>&1",
                             sel);
                else
                    snprintf(cmd, sizeof cmd,
                             "ubus call zte_nwinfo_api nwinfo_set_nrbandlock '{\"nr5g_type\":\"%s\",\"nr5g_band\":\"%s\"}' >/dev/null 2>&1",
                             g_modal == 1 ? "0" : "1", sel);
                datad_control_async(g_modal == 3 ? "band.set_lte" :
                                    g_modal == 1 ? "band.set_nr_sa" : "band.set_nr_nsa",
                                    params, cmd);
            }
            snprintf(g_toast, sizeof g_toast, "锁频成功");
            g_toast_until = now + 1600;
            g_modal = 0;
            *need_render = 1;
        }
    } else {
        g_modal = 0;   /* band-lock dialogs keep their existing tap-outside behavior */
        *need_render = 1;
    }
}

/* Draw the sliding segmented-control highlight box at the finger, over cached fb.
 * n = number of cells. */
/* The segmented control under a landing finger, which is then only armed (r53): which (1 net mode, 2 auto-off, 3 refresh,
 * SEG_ST_SRC.. the speed test's source, direction, duration, sources; SEG_SEASON), its cell count and its box; the hit band reaches 4 px
 * above and below it.  The speed test's are not armed while a run is on (their taps say 测速进行中).  1 when one is hit. */
static int seg_arm_at(int x, int y, int *which, int *n, int *bx, int *by, int *bw, int *bh)
{
    static const struct { const char *sel; int which; } segs[] = {
        { "#netseg", 1 }, { "#autoseg", 2 }, { "#refreshseg", 3 }, { "#seasonseg", SEG_SEASON },
        { "#stsrcseg", SEG_ST_SRC }, { "#stdirseg", SEG_ST_DIR }, { "#stdurseg", SEG_ST_DUR }, { "#stmultiseg", SEG_ST_MULTI },
    };
    for (size_t i = 0; i < sizeof segs / sizeof segs[0]; i++) {
        if (segs[i].which >= SEG_ST_SRC && speedtest_locked()) continue;
#ifdef DEVUI_PLAIN_OPENWRT
        if (segs[i].which == 1 && (g_nm_pend[0] || !g_nm_n)) continue;      /* a change is on its way */
#endif
        if (!html_view_rect(segs[i].sel, bx, by, bw, bh)) continue;
        if (x < *bx || x >= *bx + *bw || y < *by - 4 || y >= *by + *bh + 4) continue;
        *which = segs[i].which;
        if (*which == 1) *n = netmode_count();
        else if (*which == 2) *n = 6;
        else if (*which == 3) *n = 5;
        else if (*which == SEG_SEASON) *n = NSEASON_MODES;
        else (void)speedtest_seg_opts(*which, n);
        return 1;
    }
    return 0;
}

static void seg_box(drm_disp_t *d, int sx, int sy, int sw, int sh, int n, int fx)
{
    restore_fb(d);
    int cw = sw / n, bx = fx - cw / 2;
    if (bx < sx) bx = sx; if (bx > sx + sw - cw) bx = sx + sw - cw;
    html_view_fill_rect(bx, sy, cw, sh, 0x2f, 0x6f, 0xe0, 150);
    drm_disp_dirty(d, 0, 0, d->width - 1, d->height - 1);
}

static void als_close(void);

/* Set backlight from a tap/drag x within the brightness bar [bx, bx+bw). */
static void set_bright_x(int x, int bx, int bw)
{
    if (bw <= 0) return;
    if (g_auto_bright) { g_auto_bright = 0; als_close(); }   /* a hand on the slider wins */
    int f = (x - bx) * 100 / bw; if (f < 3) f = 3; if (f > 100) f = 100;
    int m = backlight_max(); if (m <= 0) m = 255;
    backlight_set(f * m / 100);
}

/* Glass transparency from a tap/drag x within its bar, in steps of 5; the
 * page re-renders with it while dragging, the conf is written on release. */
static void set_glass_x(int x, int bx, int bw)
{
    if (bw <= 0) return;
    g_glass = clampi(((x - bx) * 100 / bw + 2) / 5 * 5, 0, 100);
    apply_glass();
    invalidate_render_html_cache();
}

/* Glass blur from a tap/drag x within its bar, stepless (0..100). */
static void set_blur_x(int x, int bx, int bw)
{
    if (bw <= 0) return;
    g_glass_blur = clampi((x - bx) * 100 / bw, 0, 100);
    html_view_set_glass_blur(g_glass_blur);
    invalidate_render_html_cache();
}

/* ---- auto brightness (TopFlow): the ambient light sensor, through datad ----
 * datad switches the sensor (ambient_light.set) and reports its level in
 * /state.ambient_light, refreshed with every snapshot. The sensor runs only
 * while the screen is on and the setting is on. The reading is smoothed,
 * mapped to a level on a log scale, and the backlight steps toward it only
 * once the gap is noticeable, so it settles instead of hunting. */
#define ALS_STEP_MS    80        /* one backlight step per this many ms */
#define ALS_START_PCT  6         /* start moving when this far off (percent) */
#define ALS_RESEND_MS  3000      /* re-send when datad still reports the other state */
static int g_als_want = -1;      /* last state sent to datad, -1 none yet */
static uint32_t g_als_sent_at;
static float g_als_lux = -1.f;
static int g_als_moving;
static uint32_t g_als_step_at;

static int als_supported(void) { return dev_is_tf(); }

static void als_set(int on)
{
    datad_control_async("ambient_light.set", on ? "{\"enabled\":true}" : "{\"enabled\":false}", NULL);
    g_als_want = on;
    g_als_sent_at = millis();
    g_als_lux = -1.f;
    g_als_moving = 0;
}

static void als_close(void)
{
    if (g_als_want == 1) als_set(0);
}

/* Sensor on exactly when it is wanted; also corrects datad after a restart. */
static void als_sync(void)
{
    if (!als_supported()) return;
    int want = g_auto_bright && backlight_is_on(), on;
    (void)data_ambient_light(&on);
    if (want != g_als_want ||
        (on >= 0 && on != want && (uint32_t)(millis() - g_als_sent_at) >= ALS_RESEND_MS))
        als_set(want);
}

/* Backlight percent for a reading, interpolated on log10(lux). */
static int als_percent(float lux)
{
    static const float pt_lux[] = { 1.f, 10.f, 50.f, 200.f, 800.f, 3000.f };
    static const float pt_pct[] = { 6.f, 15.f, 30.f, 55.f, 80.f, 100.f };
    const int n = (int)(sizeof pt_lux / sizeof pt_lux[0]);
    if (lux <= pt_lux[0]) return (int)pt_pct[0];
    if (lux >= pt_lux[n - 1]) return (int)pt_pct[n - 1];
    for (int i = 1; i < n; i++) {
        if (lux > pt_lux[i]) continue;
        float a = log10f(pt_lux[i - 1]), b = log10f(pt_lux[i]);
        float t = (log10f(lux) - a) / (b - a);
        return (int)(pt_pct[i - 1] + (pt_pct[i] - pt_pct[i - 1]) * t + .5f);
    }
    return (int)pt_pct[n - 1];
}

/* Smooth the reading and step the backlight. Called every loop pass. */
static void als_poll(uint32_t now)
{
    int on;
    long raw;
    if (g_als_want != 1 || (int32_t)(now - g_als_step_at) < ALS_STEP_MS) return;
    g_als_step_at = now;
    raw = data_ambient_light(&on);
    if (on != 1 || raw < 0) return;
    g_als_lux = g_als_lux < 0.f ? (float)raw : g_als_lux * .9f + (float)raw * .1f;   /* ~0.8 s */
    int m = backlight_max(); if (m <= 0) m = 255;
    int target = als_percent(g_als_lux) * m / 100, cur = backlight_get();
    int gap = target - cur, agap = gap < 0 ? -gap : gap;
    if (!g_als_moving && agap * 100 < ALS_START_PCT * m) return;
    g_als_moving = agap > m / 100;
    if (!g_als_moving) return;
    int step = agap / 6; if (step < 1) step = 1;
    backlight_set(cur + (gap > 0 ? step : -step));
}

/* Panel and touch power while dark.  The touch controller shares the display
 * driver chip: with the panel asleep (DPMS off) and the touch driver still
 * running, its ESD monitor resets the LCD and finally reboots.  So the touch
 * driver is suspended first (sitronix ts_suspend=1 with gesture wake off: smart
 * wake-up off, IRQ off, controller powered down, the ESD monitor stopped), then
 * the panel; waking goes the other way round (DPMS on, ts_suspend=0, a frame,
 * then the backlight).  DEVUI_PANEL_SLEEP: 0 the old way (backlight off, a black
 * frame, panel and touch awake); 1 (the default) the touch controller asleep and
 * the panel awake (lights as fast as before: DPMS on alone takes ~0.67 s in the
 * panel driver, 12-01); 2 the panel asleep as well.  Without ts_suspend (6.12:
 * no sitronix driver) the touch screen's own input device is inhibited instead,
 * the panel awake as on 5.15 (DEVUI_PANEL_DPMS=1 or DEVUI_PANEL_SLEEP=2 for DPMS
 * off)
 * (/sys/class/input/eventN/device/inhibited of the device touch_input opened: 1
 * dark, 0 lit - only that device, never the keys); with neither the panel stays
 * awake. */
static int  g_panel_sleep = -1;       /* -1: not decided yet; 0 none, 1 touch, 2 touch + panel */
static int  g_panel_asleep;
static char g_ts_suspend[192];
static char g_touch_inhibit[96];      /* the touch device's inhibited (touch_input, main loop) */
static int  g_panel_dpms_auto;        /* 2 asked by DEVUI_PANEL_DPMS=1 without the sitronix driver (not DEVUI_PANEL_SLEEP) */
static void panel_sleep_init(void)
{
    const char *e = getenv("DEVUI_PANEL_SLEEP");
    int have_ts = 0;
    glob_t g;
    g_ts_suspend[0] = 0;
    if (glob("/sys/bus/i2c/devices/*/sitronix_ts_i2c.*/ts_suspend", 0, NULL, &g) == 0) {
        if (g.gl_pathc > 0) { snprintf(g_ts_suspend, sizeof g_ts_suspend, "%s", g.gl_pathv[0]); have_ts = 1; }
        globfree(&g);
    }
    /* panel_policy.h: 1 with the sitronix driver (5.15) and without it (6.12: inhibited, the panel awake) */
    g_panel_sleep = panel_sleep_mode(e, getenv("DEVUI_PANEL_DPMS"), have_ts, g_touch_inhibit[0] != 0);
    g_panel_dpms_auto = !have_ts && g_panel_sleep == 2 && !(e && e[0] >= '0' && e[0] <= '2');
    if (!have_ts && g_touch_inhibit[0]) {
        snprintf(g_ts_suspend, sizeof g_ts_suspend, "%s", g_touch_inhibit);
        fprintf(stderr, "panel: no touch ts_suspend, the touch input %s is inhibited while dark%s\n", g_ts_suspend,
                g_panel_sleep == 2 ? ", the panel DPMS off" : "");
    }
    if (!g_ts_suspend[0]) {
        if (g_panel_sleep) fprintf(stderr, "panel: no touch ts_suspend, the panel stays awake while dark\n");
        g_panel_sleep = 0;
    }
}
static int ts_suspend_write(int v)
{
    int fd = open(g_ts_suspend, O_WRONLY | O_CLOEXEC), ok;
    if (fd < 0) return -1;
    ok = write(fd, v ? "1" : "0", 1) == 1;
    close(fd);
    return ok ? 0 : -1;
}
/* Waking the touch controller (ts_suspend=0) is a hardware reset of 0.4-0.8 s
 * inside the write: done by a thread, so the first frame and the backlight do
 * not wait for it (measured 12-01: backlight 0.8 s after the key with the
 * write in line).  Going dark waits for that thread first. */
static pthread_t g_ts_wake_thr;
static int       g_ts_wake_running;
static void *ts_wake_main(void *arg)
{
    (void)arg;
    (void)ts_suspend_write(0);
    return NULL;
}
static void ts_wake_join(void)
{
    if (g_ts_wake_running) { pthread_join(g_ts_wake_thr, NULL); g_ts_wake_running = 0; }
}
static void panel_power(drm_disp_t *d, int on)
{
    if (g_panel_sleep < 0) panel_sleep_init();
    if (!g_panel_sleep) return;
    if (!on && !g_panel_asleep) {
        ts_wake_join();
        if (ts_suspend_write(1) != 0) { fprintf(stderr, "panel: ts_suspend 1 failed, the panel stays awake\n"); return; }
        if (g_panel_sleep == 2 && drm_disp_dpms(d, 0) != 0) {
            if (g_panel_dpms_auto) {
                /* DEVUI_PANEL_DPMS=1 and the panel refuses DPMS off: touch only from now on */
                fprintf(stderr, "panel: DPMS off refused, the panel stays awake while dark (touch input inhibited)\n");
                g_panel_sleep = 1;
                g_panel_dpms_auto = 0;
            } else {
                (void)ts_suspend_write(0);
                return;
            }
        }
        g_panel_asleep = 1;
    } else if (on && g_panel_asleep) {
        if (g_panel_sleep == 2) (void)drm_disp_dpms(d, 1);
        ts_wake_join();
        if (pthread_create(&g_ts_wake_thr, NULL, ts_wake_main, NULL) == 0) g_ts_wake_running = 1;
        else (void)ts_suspend_write(0);
        g_panel_asleep = 0;
    }
}

/* Screen off: backlight to 0, a black frame, then the touch controller and the
 * panel to sleep (panel_power). */
static void screen_off(drm_disp_t *d)
{
    als_close();
    backlight_fade_off();
    tx_wait();
    memset(d->fb, 0, (size_t)d->pitch_px * d->height * sizeof(uint16_t));
    html_view_bg_drop(d->fb);
    drm_disp_dirty(d, 0, 0, d->width - 1, d->height - 1);
    tx_wait();
    panel_power(d, 0);
}

/* Dark and nothing to draw: wait for the power key, a /tmp/u60-wake written
 * (inotify on /tmp), the external display socket, or the timeout, instead of
 * waking every 30 ms. */
static int g_wake_ifd = -2;
static int g_wake_event;   /* something was written in /tmp while dark: the wake file is looked at at once */
static void dark_wait(key_input_t *k, int ext_fd, int timeout_ms)
{
    struct pollfd p[3];
    int n = 0;
    if (g_wake_ifd == -2) {
        g_wake_ifd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (g_wake_ifd >= 0 && inotify_add_watch(g_wake_ifd, "/tmp", IN_CLOSE_WRITE | IN_MOVED_TO) < 0) {
            close(g_wake_ifd);
            g_wake_ifd = -1;
        }
    }
    if (k->pressed) timeout_ms = 20;          /* a key held: the long press is timed by the loop */
    if (k->fd >= 0) { p[n].fd = k->fd; p[n].events = POLLIN; n++; }
    if (g_wake_ifd >= 0) { p[n].fd = g_wake_ifd; p[n].events = POLLIN; n++; }
    if (ext_fd >= 0) { p[n].fd = ext_fd; p[n].events = POLLIN; n++; }
    if (g_wake_ifd < 0 && timeout_ms > 150) timeout_ms = 150;   /* the wake file is looked at by the loop */
    if (poll(p, (nfds_t)n, timeout_ms) > 0 && g_wake_ifd >= 0) {
        char buf[1024];
        while (read(g_wake_ifd, buf, sizeof buf) > 0) g_wake_event = 1;
    }
}
/* Screen on: render, then "warm up" the command-mode panel with a few more
 * frame pushes while the backlight is still 0; this drives it past the
 * idle-exit transient invisibly, then fades the backlight up from 0. Each push
 * waits for the panel (~33 ms), so the pushes pace themselves. */
#define SCREEN_ON_WARM_PUSHES 2
static void screen_warm_up(drm_disp_t *d)
{
    int rc = 0;
    panel_power(d, 1);
    for (int k = 0; k < SCREEN_ON_WARM_PUSHES; k++)
        rc = drm_disp_dirty(d, 0, 0, d->width - 1, d->height - 1);
    /* the last push refused or as slow as the QPIC's BAM timeout (r103 dmesg: qpic_lcdc_send_pkt_bam timeout 0): the
     * panel may still hold the black frame of going dark, so once more before the backlight comes up */
    if (rc != 0) {
        fprintf(stderr, "screen on: frame push %s, sent again\n", rc < 0 ? "refused" : "timed out");
        if (drm_disp_dirty(d, 0, 0, d->width - 1, d->height - 1) != 0)
            fprintf(stderr, "screen on: frame push failed again\n");
    }
}

static void screen_on(drm_disp_t *d, const char *path)
{
    panel_power(d, 1);
    g_pages_scan_at = 0;                      /* pages, wallpaper and light looked at again at once */
    if (g_charge_boot) render_charge_boot(d);
    else               render(d, path);       /* backlight still 0 from screen_off */
    screen_warm_up(d);
    backlight_fade_on();   /* 0 -> user level */
    als_sync();
}

static void screen_on_ext(drm_disp_t *d, devui_ext_t *ext)
{
    panel_power(d, 1);
    g_pages_scan_at = 0;
    render_ext_view(d, ext);                  /* backlight still 0 from screen_off */
    screen_warm_up(d);
    backlight_fade_on();
    als_sync();
}

#ifdef DEVUI_PLAIN_OPENWRT
/* the SIM keypad */
static void sim_key(const char *k, uint32_t now)
{
    size_t n = strlen(g_sim_entry);
    int puk = !strcmp(g_sim_seen, "puk");
    if (now < g_sim_busy_until) { /* a check under way */ }
    else if (!strcmp(k, "del")) { if (n) g_sim_entry[n - 1] = 0; }
    else if (!strcmp(k, "ok")) {
        char params[96];
        if (puk && !g_sim_stage) {
            if (n == 8) { memcpy(g_sim_puk, g_sim_entry, sizeof g_sim_puk); memset(g_sim_entry, 0, sizeof g_sim_entry); g_sim_stage = 1; }
            else { snprintf(g_toast, sizeof g_toast, "PUK 是 8 位数字"); g_toast_until = now + 1600; }
        } else if (n < 4) {
            snprintf(g_toast, sizeof g_toast, "PIN 是 4 到 8 位数字"); g_toast_until = now + 1600;
        } else {
            if (puk) snprintf(params, sizeof params, "{\"puk\":\"%s\",\"pin\":\"%s\"}", g_sim_puk, g_sim_entry);
            else     snprintf(params, sizeof params, "{\"pin\":\"%s\"}", g_sim_entry);
            datad_control_async(puk ? "sim.unblock" : "sim.verify_pin", params, NULL);
            memset(params, 0, sizeof params);
            sim_entry_clear();
            g_sim_busy_until = now + 32000;
        }
    } else if (k[0] >= '0' && k[0] <= '9' && !k[1] && n < 8) g_sim_entry[n] = k[0];
}

/* the keyboard of a new message */
static void cmp_key(const char *k, uint32_t now)
{
    char *f = g_cmp_field ? g_cmp_text : g_cmp_num;
    size_t cap = g_cmp_field ? sizeof g_cmp_text : sizeof g_cmp_num, n = strlen(f);
    if (now < g_cmp_sending_until) { /* sending */ }
    else if (!strcmp(k, "del")) {
        while (n && ((unsigned char)f[n - 1] & 0xC0) == 0x80) n--;   /* a whole character */
        if (n) f[n - 1] = 0; else f[0] = 0;
    }
    else if (kbd_layer_key(k, &g_cmp_layer)) { }
    else if (!strcmp(k, "next")) g_cmp_field = 1;
    else if (!strcmp(k, "send")) {
        if (!g_cmp_num[0]) { g_cmp_field = 0; snprintf(g_toast, sizeof g_toast, "请输入号码"); g_toast_until = now + 1600; }
        else if (!g_cmp_text[0]) { g_cmp_field = 1; snprintf(g_toast, sizeof g_toast, "请输入内容"); g_toast_until = now + 1600; }
        else {
            char num[64], txt[1400], params[1500];
            json_body(num, sizeof num, g_cmp_num);
            json_body(txt, sizeof txt, g_cmp_text);
            snprintf(params, sizeof params, "{\"number\":\"%s\",\"text\":\"%s\"}", num, txt);
            datad_control_async("sms.send", params, NULL);
            g_cmp_sending_until = now + 32000;
        }
    } else if (kbd_char(k, g_cmp_layer) && n + 1 < cap) {
        int c = kbd_char(k, g_cmp_layer);
        if (g_cmp_field == 0 ? (isdigit(c) || c == '+') : (c >= 0x20 && c < 0x7f)) {
            f[n] = (char)c; f[n + 1] = 0;
            if (g_cmp_layer == 1) g_cmp_layer = 0;   /* a capital for one letter */
        }
    }
}

/* the keyboard of the Wi-Fi name and password */
static void wf_key(const char *k, uint32_t now)
{
    int is_key = g_wf_field == 1 && !wifi_enc_keyless(g_wf_enc);
    char *f = is_key ? g_wf_key : g_wf_ssid;
    size_t max_len = is_key ? 63 : 32;
    size_t n = strlen(f);
    if (strcmp(k, "save")) arm_clear();
    if (now < g_wf_saving_until) { /* saving */ }
    else if (!strcmp(k, "del")) {
        while (n && ((unsigned char)f[n - 1] & 0xC0) == 0x80) n--;
        if (n) f[n - 1] = 0; else f[0] = 0;
    }
    else if (kbd_layer_key(k, &g_wf_layer)) { }
    else if (!strcmp(k, "save")) {
        size_t sn = strlen(g_wf_ssid), kn = strlen(g_wf_key);
        /* what stays as the service has it and is not sent: OWE, a security not known here, and with it an untouched password */
        const char *enc = g_wf_enc;
        int kept = !enc[0] && !strcmp(g_wf_key, g_wf_key0);
        if (!sn) { g_wf_field = 0; snprintf(g_toast, sizeof g_toast, "请输入名称"); g_toast_until = now + 1800; }
        else if (sn > 32) { g_wf_field = 0; snprintf(g_toast, sizeof g_toast, "名称不能超过 32 字节"); g_toast_until = now + 1800; }
        else if (!wifi_enc_keyless(enc) && !kept && (kn < 8 || kn > 63)) {
            g_wf_field = 1; snprintf(g_toast, sizeof g_toast, "密码需 8-63 位字符"); g_toast_until = now + 1800;
        } else if (!strcmp(enc, "none") && strcmp(g_wf_enc0, "none") && !arm_ask("wfkb:save", now)) {
            /* the hotspot would be open: once more */
        } else {
            char es[128], ek[256], params[512];
            json_body(es, sizeof es, g_wf_ssid);
            if (!strcmp(enc, "owe") || kept) {
                snprintf(params, sizeof params, "{\"ssid\":\"%s\"}", es);
            } else if (!enc[0]) {
                json_body(ek, sizeof ek, g_wf_key);
                snprintf(params, sizeof params, "{\"ssid\":\"%s\",\"key\":\"%s\"}", es, ek);
            } else if (!strcmp(enc, "none")) {
                snprintf(params, sizeof params, "{\"ssid\":\"%s\",\"encryption\":\"none\"}", es);
            } else if (kn == 63 && !strcmp(g_wf_key, g_wf_key0)) {
                /* untouched, and maybe the start of a longer WPA3 one set on the web page: the service keeps its own */
                snprintf(params, sizeof params, "{\"ssid\":\"%s\",\"encryption\":\"%s\"}", es, enc);
            } else {
                json_body(ek, sizeof ek, g_wf_key);
                snprintf(params, sizeof params, "{\"ssid\":\"%s\",\"encryption\":\"%s\",\"key\":\"%s\"}", es, enc, ek);
            }
            datad_control_async("wifi.config.set", params, NULL);
            g_wf_saving_until = now + 15000;
            snprintf(g_toast, sizeof g_toast, "正在保存，已连设备会断开");
            g_toast_until = now + 2500;
        }
    } else if (kbd_char(k, g_wf_layer) && n < max_len) {
        f[n] = (char)kbd_char(k, g_wf_layer); f[n + 1] = 0;
        if (g_wf_layer == KBD_UPPER) g_wf_layer = KBD_LOWER;
        if (is_key) g_wf_peek_until = (now + 1200) | 1;
    }
}

/* the edit page above its keyboard: the security (wfenc:), the field to type in (wff:), a random password (wfrand).
 * A hotspot without a password has no field for one: open, a tap there asks for one; OWE stays as it is. */
static void wifi_edit_tap(const char *a, uint32_t now)
{
    if (!strncmp(a, "wfenc:", 6)) {
        const char *enc = a + 6;
        if (!wifi_enc_settable(enc) && (strcmp(enc, "owe") || strcmp(g_wf_enc0, "owe"))) return;
        snprintf(g_wf_enc, sizeof g_wf_enc, "%s", enc);
        if (wifi_enc_keyless(enc)) g_wf_field = 0;
        else if (strlen(g_wf_key) < 8) g_wf_field = 1;
    } else if (!strncmp(a, "wff:", 4)) {
        g_wf_field = a[4] == '1' && strcmp(g_wf_enc, "owe");
        if (g_wf_field && !strcmp(g_wf_enc, "none")) snprintf(g_wf_enc, sizeof g_wf_enc, "sae-mixed");
    } else {
        wifi_gen_pass(g_wf_key, sizeof g_wf_key);
        if (wifi_enc_keyless(g_wf_enc)) snprintf(g_wf_enc, sizeof g_wf_enc, "sae-mixed");
        g_wf_field = 1;
        g_wf_show = 1;       /* to be read or written down */
        snprintf(g_toast, sizeof g_toast, "已生成随机密码");
        g_toast_until = now + 1600;
    }
}

/* the security on the Wi-Fi page: sent at once, except open, which asks for a second tap; to one with a password from a
 * hotspot that has none long enough, the edit page first */
static void wifi_enc_tap(const char *enc, uint32_t now)
{
    static devui_data_t snap;
    size_t kn;
    if (!wifi_enc_settable(enc)) return;
    if (!data_refresh(&snap)) memset(&snap, 0, sizeof snap);
    if (now < g_wf_saving_until || !strcmp(enc, wifi_enc_norm(snap.wifi_enc))) { arm_clear(); return; }
    if (!strcmp(enc, "none") && !arm_ask("wifienc:none", now)) return;
    kn = strlen(snap.wifi_key);
    if (!strcmp(enc, "none") || (kn >= 8 && (kn <= 63 || !strcmp(enc, "sae")))) {
        char params[64];
        snprintf(params, sizeof params, "{\"encryption\":\"%s\"}", enc);
        datad_control_async("wifi.config.set", params, NULL);
        g_wf_saving_until = now + 15000;
        snprintf(g_toast, sizeof g_toast, "正在保存");
        g_toast_until = now + 1600;
    } else {
        wifi_edit_load(&snap, enc, 1);
        if (subpage_open("wifiedit.html")) { g_modal = 0; g_sms_open = -1; invalidate_render_html_cache(); }
        snprintf(g_toast, sizeof g_toast, "请先设置 8 位以上密码");
        g_toast_until = now + 2200;
    }
}

/* the other SIM card, on the control center: two taps, the link goes with it */
static void sim_slot_tap(int slot, uint32_t now)
{
    int cur = g_simslot_pending ? g_simslot_pending : (g_sim_slot == 2 ? 2 : 1);
    char a[16], params[32];
    if (!g_sim_dual || (slot != 1 && slot != 2) || slot == cur || (g_simslot_pending && now < g_simslot_until)) { arm_clear(); return; }
    snprintf(a, sizeof a, "simslot:%d", slot);
    if (!arm_ask(a, now)) return;
    snprintf(params, sizeof params, "{\"slot\":%d}", slot);
    datad_control_async("sim.set_slot", params, NULL);
    g_simslot_pending = slot;
    g_simslot_until = now + 25000;
    snprintf(g_toast, sizeof g_toast, "正在切换至卡 %d", slot);
    g_toast_until = now + 3000;
}

/* the devices on the home page: the QR code to join with, or the Wi-Fi page while Wi-Fi is off */
static void home_wifi_tap(void)
{
    static devui_data_t snap;
    if (g_lock_state) return;
    if (!data_refresh(&snap)) snap.wifi_waking = 0;
    if (wifi_known_off() && !snap.wifi_waking ? subpage_open("wifi.html") : wifi_qr_open()) {
        g_modal = 0; g_sms_open = -1;
        invalidate_render_html_cache();
    }
}

/* A tap on a key of a typing page (act: what the page says is under the finger): 1 when it was one. */
static int key_act(const char *act, uint32_t now)
{
    if (!strncmp(act, "act:kb:", 7)) cmp_key(act + 7, now);
    else if (!strncmp(act, "act:wfkb:", 9)) wf_key(act + 9, now);
    else if (!strncmp(act, "act:spin:", 9)) sim_key(act + 9, now);
    else return 0;
    return 1;
}

/* Keys tapped while a frame was drawn wait in the queue; only the newest tap of a queue counts elsewhere, which lost letters of
 * a quick word.  Here each one is typed, in order, and the page is drawn once after the last.  The page is drawn in between
 * only when a key puts other keys on screen (letters <-> signs, the next field).  Stops at a tap that is not a key (left
 * queued) and returns how many were typed. */
static int keys_drain(drm_disp_t *disp, touch_input_t *touch, uint32_t now)
{
    int n = 0;
    if (strcmp(g_subpage, "wifiedit.html") && strcmp(g_subpage, "smsnew.html") && strcmp(g_subpage, "simpin.html")) return 0;
    while (touch->tapq_head != touch->tapq_tail) {
        int tx = touch->tapq_x[touch->tapq_head], ty = touch->tapq_y[touch->tapq_head];
        int l0 = g_wf_layer >= KBD_SYM ? g_wf_layer : 0, m0 = g_cmp_layer >= KBD_SYM ? g_cmp_layer : 0, f0 = g_cmp_field;
        if (!key_act(html_view_click((float)tx, (float)ty), now)) break;
        touch_input_drop_replayed_release(touch, 1);
        n++;
        if (l0 != (g_wf_layer >= KBD_SYM ? g_wf_layer : 0) || m0 != (g_cmp_layer >= KBD_SYM ? g_cmp_layer : 0) || f0 != g_cmp_field)
            render(disp, active_page_path());
    }
    return n;
}

/* ---- factory reset (factory.html) ---- */
static hold_confirm_t g_fr;

static const char *factory_refusal(const char *code)
{
    static const struct { const char *code, *zh; } k[] = {
        { "update", "正在更新固件，稍后再试" }, { "confirm", "新固件尚未确认，稍后再试" }, { "trial", "新固件试运行中，稍后再试" },
        { "efs", "正在写入基带数据，稍后再试" }, { "slot", "启动分区状态不明，未执行" }, { "memory", "内存不足，未执行" },
        { "busy", "系统正忙，稍后再试" } };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) if (!strcmp(code, k[i].code)) return k[i].zh;
    return "恢复出厂未执行";
}

/* Why it cannot be done now, NULL when it can.  The hardware service checks the firmware side again by itself. */
static const char *factory_blocked(const devui_data_t *d)
{
    if (!d->valid) return "正在读取设备状态";
    if (!strcmp(d->ota_state, "downloading") || !strcmp(d->ota_state, "installing") || !strcmp(d->ota_state, "rebooting"))
        return "正在更新固件，暂不可用";
    if (d->ota_pending[0]) return "更新待重启，暂不可用";
    if (d->bat_percent < 20 && !d->charger_connect) return "电量低于 20%，请先充电";
    return NULL;
}

/* The page's body.  The buttons of the last step lie above the place that was held. */
static const char *factory_html(const devui_data_t *d)
{
    static char b[900];
    const char *no = factory_blocked(d);
    if (g_fr.st >= HC_SENT)
        snprintf(b, sizeof b, "<div class=\"card frcard\"><div class=\"frbig\">正在恢复出厂设置</div><div class=\"muted\">设备即将重启，请勿断电</div></div>");
    else if (g_fr.st == HC_CONFIRM)
        snprintf(b, sizeof b, "<div class=\"card frcard\"><div class=\"frbig\">确定恢复出厂设置？</div>"
                 "<div class=\"frbtns\"><a href=\"act:frno\" class=\"frb\">取消</a><a href=\"act:fryes\" class=\"frb frgo\">确定清除</a></div></div>");
    else {
        int p = hc_percent(&g_fr) / 2 * 2, left = (int)((HC_HOLD_MS - g_fr.held + 999) / 1000);
        char lab[48];
        if (g_fr.st == HC_LIFT) snprintf(lab, sizeof lab, "松开手指");
        else if (g_fr.st == HC_HOLD) snprintf(lab, sizeof lab, "继续按住 %d 秒", left);
        else snprintf(lab, sizeof lab, "按住 %d 秒", HC_HOLD_MS / 1000);
        snprintf(b, sizeof b, "<div class=\"card frcard\"><div class=\"frbig\">清除全部设置</div>"
                 "<div class=\"muted\">Wi-Fi 与登录密码、已装插件都会清除</div></div>"
                 "<div class=\"frgap\"></div>");
        size_t o = strlen(b);
        if (no) snprintf(b + o, sizeof b - o, "<div class=\"frhold off\">%s</div>", no);
        else snprintf(b + o, sizeof b - o, "<div id=\"frhold\" class=\"frhold%s\">%s</div><div class=\"frtrack\"><div class=\"frfill\" style=\"width:%d%%\"></div></div>",
                      g_fr.st == HC_IDLE ? "" : " on", lab, p);
    }
    return b;
}

/* The factory page has the touch screen to itself: no page swipe, no sheet, no scroll.  Taps come from the stroke queue, so a
 * quick one is not missed and a touch in the middle of a hold (the loop was busy) is seen. */
static void factory_touch(touch_input_t *touch, int x, int y, int pressed, int prev, uint32_t now, int *need_render)
{
    static devui_data_t d;
    int bx, by, bw, bh, sx, sy, ex, ey, st = g_fr.st, pc = hc_percent(&g_fr);
    const char *no = data_refresh(&d) ? factory_blocked(&d) : "";
    if (no) {
        if (hc_cancel(&g_fr)) { snprintf(g_toast, sizeof g_toast, "已取消"); g_toast_until = now + 1600; *need_render = 1; }
    }
    if (g_fr.st == HC_HOLD || g_fr.st == HC_LIFT) {
        int inside = html_view_rect("#frhold", &bx, &by, &bw, &bh) && x >= bx && x < bx + bw && y >= by && y < by + bh;
        if (touch_input_take_stroke(touch, &sx, &sy, &ex, &ey) && !(g_fr.st == HC_LIFT && !pressed)) hc_cancel(&g_fr);
        else hc_finger(&g_fr, pressed, inside, now);
        touch->tapq_head = touch->tapq_tail; touch->strokeq_head = touch->strokeq_tail;
    } else if (pressed && !prev && g_fr.st == HC_IDLE && !no &&
               html_view_rect("#frhold", &bx, &by, &bw, &bh) && x >= bx && x < bx + bw && y >= by && y < by + bh) {
        touch->tapq_head = touch->tapq_tail; touch->strokeq_head = touch->strokeq_tail;
        hc_press(&g_fr, now);
    } else {
        while (touch_input_take_stroke(touch, &sx, &sy, &ex, &ey)) {
            const char *act;
            if ((ex - sx) * (ex - sx) + (ey - sy) * (ey - sy) > 14 * 14) {
                if (g_fr.st == HC_IDLE && sx <= BACK_EDGE_PX && ex - sx > 60) { subpage_close(); *need_render = 1; break; }
                continue;
            }
            act = tap_action(sx, sy);
            if (!strcmp(act, "act:fryes")) {
                if (hc_confirm(&g_fr, now)) datad_control_async("device.factory_reset", NULL, NULL);
            } else if (!strcmp(act, "act:frno")) hc_cancel(&g_fr);
            else if (!strcmp(act, "act:backfunc") && g_fr.st < HC_SENT) { hc_cancel(&g_fr); subpage_close(); *need_render = 1; break; }
        }
        touch->tapq_head = touch->tapq_tail;
    }
    if (g_fr.st != st || hc_percent(&g_fr) / 2 != pc / 2) *need_render = 1;
}

/* Every loop.  live: the page is in front, unlocked, lit, nothing over it; else a hold or a question stops. */
static void factory_tick(int live, uint32_t now, int *need_render)
{
    int st;
    if (!live && hc_cancel(&g_fr)) *need_render = 1;
    st = hc_tick(&g_fr, now);
    if (!st) return;
    if (st != HC_CONFIRM) { snprintf(g_toast, sizeof g_toast, "恢复出厂未执行"); g_toast_until = now + 3000; }
    *need_render = 1;
}
#endif

/* The Wi-Fi switches.  Off asks for a second tap while devices are on the Wi-Fi and it takes all of it down (the master,
 * the last band that is on); on never asks.  One waiting for its second tap when the Wi-Fi went off some other way is
 * dropped: that tap is not to switch it on.  1: go on. */
static int wifi_off_ok(const char *a, int on, int last, uint32_t now)
{
    if (arm_bounce(a, now)) return 0;
    if (!on) {
        int waited = arm_held(a);
        arm_clear();
        return !waited;
    }
    if (arm_is(a, now) || (last && wifi_devices() > 0)) return arm_ask(a, now);
    return 1;
}

static void wifi_master_tap(uint32_t now)   /* both main bands (wlan0+wlan2) */
{
    int on = (g_w24 == 1 || g_w5 == 1 || g_w6 == 1);
    const char *ic = on ? "down" : "up";
    char cmd[160];
    if (!wifi_off_ok("wifi", on, 1, now)) return;
    if (dev_is_tf())   /* TopFlow: wlan0 is the only main AP netdev */
        snprintf(cmd, sizeof cmd, "ifconfig wlan0 %s >/dev/null 2>&1", ic);
    else
        snprintf(cmd, sizeof cmd,
            "(ifconfig wlan0 %s; ifconfig wlan2 %s) >/dev/null 2>&1", ic, ic);
    datad_control_async("wifi.set_module",
                        on ? "{\"enabled\":false}" : "{\"enabled\":true}", cmd);
#ifdef DEVUI_PLAIN_OPENWRT
    if (g_w24 >= 0) g_w24 = !on;
    if (g_w5 >= 0) g_w5 = !on;
#else
    g_w24 = g_w5 = !on;
#endif
    if (g_w6 >= 0) g_w6 = !on;
    g_wifi_hold_until = now + 8000;
}

static void wifi_band_tap(const char *a, uint32_t now)   /* wifi24, wifi5, wifi6 */
{
    int *w = !strcmp(a, "wifi24") ? &g_w24 : !strcmp(a, "wifi5") ? &g_w5 : &g_w6;
    int on = *w == 1;
    if (!wifi_off_ok(a, on, (g_w24 == 1) + (g_w5 == 1) + (g_w6 == 1) == 1, now)) return;
    if (w == &g_w6) {          /* a radio on 6 GHz: no netdev to fall back on */
        datad_control_async("wifi.radio.set", on ? "{\"band\":\"6g\",\"enabled\":false}"
                                                 : "{\"band\":\"6g\",\"enabled\":true}", NULL);
    } else {
        int is24 = w == &g_w24;
        char cmd[120], params[48];
        snprintf(cmd, sizeof cmd, "ifconfig %s %s >/dev/null 2>&1",
                 dev_is_tf() ? "wlan0" : is24 ? "wlan0" : "wlan2", on ? "down" : "up");
        snprintf(params, sizeof params, "{\"band\":\"%s\",\"enabled\":%s}",
                 is24 ? "2g" : "5g", on ? "false" : "true");
        /* datad refuses layouts the firmware cannot start (last band,
         * three APs on U60 Pro); the next wifi.state read shows that. */
        /* no netdev to fall back on for the TopFlow 2.4G radio */
        datad_control_async("wifi.radio.set", params,
                            dev_is_tf() && is24 ? NULL : cmd);
    }
    *w = !on;
    g_wifi_hold_until = now + 8000;
}

int main(void)
{
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    paths_init();
    g_charge_boot = boot_is_charge_mode();
    device_init();
    if (!g_charge_boot) {
        scan_pages();
        if (g_npages == 0) { fprintf(stderr, "no pages in %s\n", UI_DIR); return 1; }
    }

    drm_disp_t disp;
    if (drm_disp_init(&disp) != 0) { fprintf(stderr, "drm init failed\n"); return 1; }
    html_view_init(disp.fb, disp.width, disp.height, disp.pitch_px, g_panel_rot, resolve_ui_font());
    html_view_set_uidir(UI_DIR);

    touch_input_t touch;
    long long touch_dir_stamp = file_mtime_ns("/dev/input");   /* taken first: a device added from here on changes it */
    int touch_ok = touch_input_init(&touch, disp.width, disp.height) == 0;
    if (touch_ok) snprintf(g_touch_inhibit, sizeof g_touch_inhibit, "%s", touch.inhibit_path);
    key_input_t key;     key_input_init(&key);
    backlight_init();
    (void)data_backend_init();
    (void)data_backend_commit_latest();
    (void)device_update(data_model_tag());   /* pages are rescanned below */
    apply_panel_rotation(&disp, &touch);

#ifndef DEVUI_PLAIN_OPENWRT
    if (!g_charge_boot && !touch_ok && boot_has_external_power()) {
        fprintf(stderr, "boot: forcing charge UI (touch missing, external power present)\n");
        g_charge_boot = 1;
    }
    (void)touch_dir_stamp;
#else
    /* No power-off charging here: a touch screen missing at start (its driver late or not probed this boot) is
     * looked for again below, and the pages run meanwhile with the power key. */
    (void)touch_ok;
#endif

    int menu = 0, prev_press = 0, prev_lock = 0, was_on = 1, down_x = 0, down_y = 0;
    int dragging = 0, drag_dir = 0, drag_target = 0;
    int scroll_dir = 0, scroll_start = 0;
    int sms_dragging = 0, sms_scroll_start = 0;
    int scroll_inertia = 0, scroll_track_valid = 0;
    int scroll_track_pos = 0;
    uint32_t drag_down_ms = 0;
    uint32_t scroll_track_ms = 0;
    uint32_t last_motion_frame = 0;
    float scroll_v = 0.0f, scroll_pos = 0.0f;
    int sliding = 0, bar_x = 0, bar_w = 0;   /* brightness slider drag */
    int edge_pull = 0;                       /* vertical drag that pulls a sheet */
    int back_pull = 0;                       /* drag from the left edge back out of a subpage */
    int lock_holding = 0;                    /* finger down on the locked preview */
    uint32_t lock_down_ms = 0;
    int segging = 0, seg_x = 0, seg_y = 0, seg_w = 0, seg_h = 0;   /* segmented control drag */
    int seg_which = 0, seg_n = 4;   /* 1 = net mode, 2 = auto-off, 3 = refresh, SEG_SEASON, SEG_ST_SRC.. the speed test options */
    int armed = 0;   /* pressed on a control (1..3 slider, 4 segmented), not yet taken */
    const int W = disp.width, H = disp.height;
    devui_ext_t ext;
    memset(&ext, 0, sizeof ext);
    ext.srv_fd = -1;
    int ext_ok = 0;
    if (!g_charge_boot) {
        ext_ok = devui_ext_init(&ext, W, H) == 0;
        if (!ext_ok) fprintf(stderr, "warning: external display socket disabled\n");
    }
    char menu_path[300], lock_path[300];
    snprintf(menu_path, sizeof menu_path, "%s/menu.html", UI_DIR);
    snprintf(lock_path, sizeof lock_path, "%s/lockscreen.html", UI_DIR);

    /* lock pad takes priority over the power menu and the normal pages */
    /* lock states: 1=preview (page 1), 2=setup pad, 3=unlock pad */
    #define CUR_PATH (g_lock_state == 1 ? g_pages[0] : g_lock_state ? lock_path : menu ? menu_path : active_page_path())

    load_conf();                          /* restore persisted UI settings */
    html_view_set_text_adapt(g_text_adapt);
    (void)wallpaper_poll();
    mkdir(FUNCTIONS_DIR, 0755);
    speedtest_apply_saved_prefs();
    speedtest_poll(millis());
    if (!g_charge_boot) rescan_pages_keep_current();
    g_pages_dir_mtime = ui_scan_mtime_ns();
    g_pages_scan_at = millis();
    (void)datad_set_refresh_ms(g_refresh_ms);
    (void)datad_set_signal_read(g_sig_read);
    (void)datad_set_signal_parse(g_sig_parse);
    if (!g_charge_boot)
        signal_async_start();
    if (g_saved_bright >= 0) backlight_set(g_saved_bright);   /* restore brightness */
    if (!g_charge_boot) als_sync();
    if (!g_charge_boot) {
        load_pin();
        aux_start();                          /* page-2 switch states etc., off this thread */
        if (!dev_is_tf() && (usb_pid_is("9057") || usb_pid_is("90b1") || usb_pid_is("90B1")))
            usb_net_watchdog_start();
        enter_lock(0);                        /* boot into the locked preview */
        render(&disp, CUR_PATH);
    } else {
        screen_settings_pull();
        render_charge_boot(&disp);
        if (!backlight_is_on()) {
            screen_warm_up(&disp);
            backlight_fade_on();
        }
    }
    uint32_t last_data = millis(), last_act = millis();
    unsigned datad_generation = data_backend_generation();
    int state_pending = 0;

    /* stuck for 20 s: log where, exit, and start.sh runs the UI again */
    char check_log[200];
    snprintf(check_log, sizeof check_log, "%s/selfcheck.log", g_app_dir);
    selfcheck_start(check_log, 20000);

    while (g_run) {
        selfcheck_beat();
        selfcheck_stage("poll");
        uint32_t now = millis();
        int need_render = 0, animating = 0;
#ifdef DEVUI_PLAIN_OPENWRT
        {   /* no touch screen yet: probed again when /dev/input changes (looked at once a second) */
            static uint32_t touch_chk;
            if (touch.fd < 0 && now - touch_chk >= 1000) {
                long long st = file_mtime_ns("/dev/input");
                touch_chk = now;
                if (st != touch_dir_stamp) {
                    touch_dir_stamp = st;
                    if (touch_input_init(&touch, W, H) == 0) {
                        touch.rot180 = g_panel_rot;
                        fprintf(stderr, "touch: found after start\n");
                        /* the dark-screen touch handling decided without it: decided again (not while asleep) */
                        snprintf(g_touch_inhibit, sizeof g_touch_inhibit, "%s", touch.inhibit_path);
                        if (!g_panel_asleep && !g_ts_wake_running && g_panel_sleep == 0 && g_touch_inhibit[0]) g_panel_sleep = -1;
                    }
                }
            }
        }
#endif
        int live_changed = data_backend_poll(now);
        if (live_changed) screen_settings_pull();
        {   /* a still or dark screen: the dump asked for does not wait for the next frame (looked at twice a second) */
            static uint32_t dump_chk;
            if (now - dump_chk >= 500) {
                dump_chk = now;
                if (access("/tmp/fb.dump", F_OK) != 0 && access("/tmp/u60-dumpfb", F_OK) == 0) {
                    if (!backlight_is_on() && !g_charge_boot) {
                        /* dark (the frame is black): what lighting up shows - the lock screen, or the page it wakes
                         * to - drawn behind the backlight at 0 (no live wallpaper), dumped, and the black frame put
                         * back; lighting up draws it anew (screen_on).  The web page's mirror of the screen. */
                        int quiet = g_render_quiet;
                        g_render_quiet = 1;
                        render(&disp, CUR_PATH);
                        g_render_quiet = quiet;
                        maybe_dump_fb(&disp);
                        tx_wait();
                        memset(disp.fb, 0, (size_t)disp.pitch_px * disp.height * sizeof(uint16_t));
                        html_view_bg_drop(disp.fb);
                        drm_disp_dirty(&disp, 0, 0, disp.width - 1, disp.height - 1);
                    } else
                        maybe_dump_fb(&disp);
                }
            }
        }
        if (live_changed) state_pending = 1;

        if (ext_ok && g_lock_state && devui_ext_active(&ext)) {
            devui_ext_deactivate(&ext);
            touch_input_clear_taps(&touch);
            need_render = 1;
        }
        if (ext_ok && !g_lock_state) {
            int ext_changed = devui_ext_poll(&ext, now);
            if (ext_changed) {
                dragging = 0; drag_dir = 0; scroll_dir = 0; sliding = 0; segging = 0; armed = 0;
                scroll_inertia = 0; scroll_track_valid = 0; scroll_v = 0.0f;
                menu = 0; g_modal = 0; g_sms_open = -1; subpage_close();
                touch_input_clear_taps(&touch);
                if (devui_ext_active(&ext)) {
                    refresh_status_cache();
                    if (backlight_is_on()) {
                        render_ext_view(&disp, &ext);
                        animating = 1;
                    }
                } else {
                    need_render = 1;
                }
            }
        }

        /* power key */
        int ev = key_input_poll(&key, now);
        if (ev == KEY_EV_SHORT || ev == KEY_EV_LONG) last_act = now;
        if (ev == KEY_EV_SHORT) {
            scroll_inertia = 0; scroll_track_valid = 0; scroll_v = 0.0f;
            if (backlight_is_on()) {
                screen_off(&disp);
                if (!g_charge_boot) {
                    if (ext_ok) devui_ext_deactivate(&ext);
                    menu = 0;
                    enter_lock(0);   /* power key locks the screen */
                }
            } else {
                if (ext_ok && devui_ext_active(&ext) && !g_lock_state)
                    screen_on_ext(&disp, &ext);
                else
                    screen_on(&disp, g_charge_boot ? NULL : CUR_PATH);
            }
        } else if (ev == KEY_EV_LONG) {
            arm_clear();
            scroll_inertia = 0; scroll_track_valid = 0; scroll_v = 0.0f;
            if (ext_ok && devui_ext_active(&ext) && !g_lock_state) {
                if (!backlight_is_on()) screen_on_ext(&disp, &ext);
                else { devui_ext_deactivate(&ext); need_render = 1; }
            } else if (g_charge_boot) {
                if (!backlight_is_on()) {
                    screen_warm_up(&disp);
                    backlight_fade_on();
                }
                html_view_fill_rect(0, 0, W, H, 0x09, 0x0d, 0x14, 255);
                draw_center_text_px(W / 2, H / 2 - 8, "正在开机...", 22, 1, 0xf5, 0xf7, 0xfa, 255);
                drm_disp_dirty(&disp, 0, 0, W - 1, H - 1);
                tx_wait();
#ifdef DEVUI_PLAIN_OPENWRT
                {
                    const char *cc = getenv("DEVUI_CHARGE_CMD");
                    char shcmd[256];
                    snprintf(shcmd, sizeof shcmd, "'%s' boot >/dev/null 2>&1 &",
                             cc && cc[0] ? cc : "/usr/sbin/u60pro-charge");
                    if (system(shcmd) < 0) {}
                }
#endif
            } else if (g_lock_state == 1 && !lock_enabled()) {   /* no PIN: the key unlocks */
                g_lock_state = 0; g_lock_hold = 0;
                menu = 1; g_pwr_confirm = 0;
                if (!backlight_is_on()) screen_on(&disp, CUR_PATH);
                else need_render = 1;
            } else if (g_lock_state) {               /* no power menu while locked */
                if (!backlight_is_on()) screen_on(&disp, CUR_PATH);
            } else {
                menu = !menu; g_pwr_confirm = 0;
                if (!backlight_is_on()) screen_on(&disp, CUR_PATH);
                else need_render = 1;
            }
        }

#ifdef DEVUI_PLAIN_OPENWRT
        {   /* the answer to a message, SIM, or Wi-Fi action: said in a toast */
            char ra[32], re[128];
            int rok = 0;
            if (datad_job_result(ra, sizeof ra, &rok, re, sizeof re)) {
                if (!strcmp(ra, "sms.send")) {
                    g_cmp_sending_until = 0;
                    snprintf(g_toast, sizeof g_toast, "%s", rok ? "已发送" : "发送失败");
                    if (rok) {
                        g_cmp_text[0] = 0;
                        if (!strcmp(g_subpage, "smsnew.html")) { subpage_open("sms.html"); invalidate_render_html_cache(); }
                    }
                } else if (!strcmp(ra, "sms.delete")) {
                    snprintf(g_toast, sizeof g_toast, "%s", rok ? "已删除" : "删除失败");
                } else if (!strcmp(ra, "tf.card.set")) {
                    /* refused (a switch already under way, no module): the line comes back at once */
                    if (!rok) {
                        g_tfcard_pend[1] = g_tfcard_pend[2] = -1;
                        snprintf(g_toast, sizeof g_toast, "切卡失败");
                    }
                } else if (!strcmp(ra, "tf.mode.set")) {
                    if (!rok) {
                        g_tfmode_pend[1] = g_tfmode_pend[2] = -1;
                        snprintf(g_toast, sizeof g_toast, "切换模式失败");
                    }
                } else if (!strcmp(ra, "sim.set_slot")) {
                    int target = g_simslot_pending;
                    if (!rok) g_simslot_pending = 0;
                    snprintf(g_toast, sizeof g_toast, "%s",
                             rok ? (target == 2 ? "已切换至卡 2" : target == 1 ? "已切换至卡 1" : "已切换 SIM 卡")
                                 : "切卡失败");
                } else if (!strcmp(ra, "wifi.config.set")) {
                    g_wf_saving_until = 0;
                    if (rok) {
                        snprintf(g_toast, sizeof g_toast, "已保存，设备需重新连接");
                        if (!strcmp(g_subpage, "wifiedit.html")) {
                            subpage_open("wifi.html");
                            invalidate_render_html_cache();
                        }
                    } else {
                        wifi_err_zh(g_toast, sizeof g_toast, re, "保存失败");
                    }
                } else if (!strcmp(ra, "network.set_mode")) {
                    g_nm_pend[0] = 0;
                    snprintf(g_toast, sizeof g_toast, "切换失败");
                } else if (!strcmp(ra, "nfc.set")) {
                    g_nfc_pending = -1;
                    snprintf(g_toast, sizeof g_toast, "NFC 切换失败");
                } else if (!strcmp(ra, "device.factory_reset")) {
                    hc_answer(&g_fr, rok, now);
                    snprintf(g_toast, sizeof g_toast, "%s", rok ? "即将重启" : factory_refusal(re));
                } else if (!strcmp(ra, "wifi.set_module") || !strcmp(ra, "wifi.radio.set")) {
                    g_wifi_hold_until = 0;
                    wifi_err_zh(g_toast, sizeof g_toast, re, "切换失败");
                } else {
                    g_sim_busy_until = 0;
                    /* a wrong code only when the SIM said so (IncorrectPin, a PIN now blocked); anything else
                     * (no answer, a check of the service) did not use a try */
                    int wrong = !rok && (strcasestr(re, "incorrect") || strcasestr(re, "blocked"));
                    snprintf(g_toast, sizeof g_toast, "%s", rok ? "SIM 卡已解锁" :
                             wrong ? (!strcmp(ra, "sim.unblock") ? "PUK 不正确" : "PIN 不正确") : "未能验证，请重试");
                }
                g_toast_until = now + 2000;
                last_act = now;
                need_render = 1;
            }
        }
        {   /* A wake-up asked for through a file (looked at twice a second), for looking at the screen from a
             * shell without touching the power key: /tmp/u60-wake lights the screen as a short press does and
             * draws the page again; with "unlock" in it a screen locked without a PIN is unlocked as well. */
            static uint32_t wake_chk;
            /* a write in /tmp seen while dark is looked at at once: the 150 ms step skipped a wake file written right
             * after another file and left it for the next dark wait (up to 5 s) */
            if (g_wake_event || now - wake_chk >= 150) {
                FILE *wf;
                g_wake_event = 0;
                wake_chk = now;
                if ((wf = fopen("/tmp/u60-wake", "r")) != NULL) {
                    char buf[128] = "";
                    size_t n = fread(buf, 1, sizeof buf - 1, wf);
                    buf[n] = 0;
                    fclose(wf);
                    unlink("/tmp/u60-wake");
                    int want_on = 0, want_off = 0, want_unlock = 0, want_bright = -1, any_tok = 0;
                    char *sp = NULL;
                    for (char *tok = strtok_r(buf, " \t\r\n", &sp); tok; tok = strtok_r(NULL, " \t\r\n", &sp)) {
                        any_tok = 1;
                        if (!strcmp(tok, "off")) { want_off = 1; want_on = 0; }
                        else if (!strcmp(tok, "on")) { want_on = 1; want_off = 0; }
                        else if (!strcmp(tok, "unlock")) { want_on = 1; want_off = 0; want_unlock = 1; }
                        else if (!strncmp(tok, "bright:", 7)) {
                            int pct = atoi(tok + 7);
                            if (pct >= 1 && pct <= 100) want_bright = pct;
                        }
                    }
                    if (!any_tok) want_on = 1;
                    if (want_bright >= 1) {
                        int sb = 0, st = 0;
                        if (g_sys_bright < 0 && data_screen_settings(&sb, &st) && sb >= 1) g_sys_bright = sb;
                        int bmax = backlight_max(); if (bmax <= 0) bmax = 255;
                        int lvl = (bmax * want_bright + 50) / 100;
                        if (lvl < 1) lvl = 1;
                        if (lvl > bmax) lvl = bmax;
                        if (backlight_is_on() && !want_off) { backlight_set(lvl); need_render = 1; }
                        else backlight_set_saved(lvl);
                    }
                    if (want_off) {
                        scroll_inertia = 0; scroll_track_valid = 0; scroll_v = 0.0f;
                        if (backlight_is_on()) {
                            screen_off(&disp);
                            if (!g_charge_boot) {
                                if (ext_ok) devui_ext_deactivate(&ext);
                                menu = 0;
                                enter_lock(0);
                            }
                        }
                    } else if (want_on) {
                        last_act = now;
                        if (want_unlock && g_lock_state == 1 && !lock_enabled()) { g_lock_state = 0; g_lock_hold = 0; }
                        if (!backlight_is_on()) {
                            if (ext_ok && devui_ext_active(&ext) && !g_lock_state) screen_on_ext(&disp, &ext);
                            else screen_on(&disp, g_charge_boot ? NULL : CUR_PATH);
                        } else need_render = 1;
                    }
                }
            }
        }
        {   /* The backlight lit by someone else while this program is dark (u60pro-hw r23 and older with screen.manager hwd,
             * a shell): the panel holds the black frame left going dark (5.15 r103: lit, grey and empty for 69 s), so the
             * page is drawn and the screen taken as lit.  Looked at on dark wake-ups, at most once a second (the dark
             * wait is 5 s at most, 0.5 s in power-off charging). */
            static uint32_t bl_chk;
            if (!backlight_is_on() && now - bl_chk >= 1000) {
                bl_chk = now;
                if (backlight_hw_level() > 0) {
                    fprintf(stderr, "backlight lit from outside while dark (%d): drawing the page\n", backlight_hw_level());
                    last_act = now;
                    if (!g_charge_boot && ext_ok && devui_ext_active(&ext) && !g_lock_state) screen_on_ext(&disp, &ext);
                    else screen_on(&disp, g_charge_boot ? NULL : CUR_PATH);
                }
            }
        }
#endif

        {   /* the device is sampled only while the screen is lit (data_backend_set_awake) */
            static int data_awake = 1;
            if (backlight_is_on() != data_awake) data_backend_set_awake(data_awake = backlight_is_on());
        }
        if (g_charge_boot) {
#ifdef DEVUI_PLAIN_OPENWRT
            static uint32_t chg_file_chk;
            if (now - chg_file_chk >= 500) {
                chg_file_chk = now;
                if (!boot_is_charge_mode()) { g_run = 0; break; }
            }
#endif
            if (live_changed && data_backend_commit_latest()) {
                state_pending = 0;
                need_render = 1;
            }
            int ctx = 0, cty = 0, ctp = 0;
            /* a touch only keeps a lit screen on: the power key alone lights it */
            if (backlight_is_on()) touch_input_read(&touch, &ctx, &cty, &ctp);
            touch_input_clear_taps(&touch);
            if (ctp && backlight_is_on()) last_act = now;
            prev_press = ctp;
            uint32_t coff = (g_autooff_ms > 0 && g_autooff_ms < 20000) ? (uint32_t)g_autooff_ms : 20000;
            if (backlight_is_on() && now - last_act >= coff)
                screen_off(&disp);
            if (now - last_data >= 120) { need_render = 1; last_data = now; }
            if (need_render && backlight_is_on()) render_charge_boot(&disp);
            was_on = backlight_is_on();
            if (!animating) {
                if (backlight_is_on()) usleep(IDLE_SLEEP_ON_US);
                else dark_wait(&key, -1, 500);   /* the charge-mode file is looked at twice a second */
            }
            continue;
        }

        /* touch: follow-finger swipe (pages) / drag (scroll) + tap actions */
        int x, y, pressed;
        int replay_release = 0;
        selfcheck_stage("touch");
        x = y = pressed = 0;
        if (backlight_is_on()) touch_input_read(&touch, &x, &y, &pressed);

        int on_now = backlight_is_on();
        if (on_now && !was_on) {          /* first frame after waking: drop the wake touch */
            touch_input_clear_taps(&touch);
            pressed = 0;
        }
        if (pressed && on_now) last_act = now;
        if (g_live_run && (pressed || !on_now || !html_view_live_on()))
            live_stop();   /* a touch takes the frame on screen as it is */

        if (!on_now) {
            /* screen off: ignore touch entirely and discard any taps the panel
             * reported while dark, so they can't replay on wake. Power key is the
             * only way to wake (double-tap-to-wake removed). */
            touch_input_clear_taps(&touch);
            pressed = 0;
            scroll_inertia = 0; scroll_track_valid = 0; scroll_v = 0.0f;
        } else if (g_lock_state == 1) {
            /* locked preview: page 1 with live data, no actions (see enter_lock) */
            if (pressed && !prev_press) {
                down_x = x; down_y = y; lock_down_ms = now; lock_holding = 1;
            } else if (pressed && prev_press && lock_holding) {
                int dx = x - down_x, dy = y - down_y;
                uint32_t need = lock_enabled() ? LOCK_PAD_HOLD_MS : LOCK_HOLD_MS;
                uint32_t held = now - lock_down_ms;
                if (dx * dx + dy * dy > 22 * 22) {
                    lock_holding = 0;                /* a swipe: opens the pad, never unlocks */
                    g_lock_hold = 0;
                    if (lock_enabled()) { g_lock_state = 3; g_pin_entry[0] = 0; g_lock_err = 0; g_scroll = 0; }
                    need_render = 1;
                } else if (held >= need) {
                    lock_holding = 0;
                    g_lock_hold = 0;
                    if (lock_enabled()) { g_lock_state = 3; g_pin_entry[0] = 0; g_lock_err = 0; }
                    else g_lock_state = 0;
                    g_scroll = 0;
                    touch_input_clear_taps(&touch);  /* the holding finger must not tap on release */
                    need_render = 1;
                } else if (motion_frame_due(now, &last_motion_frame)) {
                    g_lock_hold = (int)(held * 100 / need);
                    render(&disp, CUR_PATH);
                    animating = 1;
                }
            } else if (!pressed && prev_press) {
                lock_holding = 0;
                if (g_lock_hold) { g_lock_hold = 0; need_render = 1; }
                touch_input_clear_taps(&touch);
            }
        } else if (g_lock_state) {
            /* PIN pad (3=unlock / 2=setup): tap only, no confirm key; a 4th digit
             * auto-submits. Drain the tap queue so a fast burst of taps all land
             * (the per-digit re-render would otherwise let polls miss presses). */
            int tx, ty;
            while (g_lock_state && touch_input_take_tap(&touch, &tx, &ty)) {
                const char *act = html_view_click((float)tx, (float)ty);
                if (strncmp(act, "act:", 4)) continue;
                const char *a = act + 4;
                if (!strncmp(a, "pin:", 4)) {
                    need_render = 1;
                    if (pin_key(a + 4, now)) { touch_input_clear_taps(&touch); break; }
                } else if (!strcmp(a, "lockcancel")) {        /* abort PIN setup */
                    pin_drop(); g_lock_state = 0; need_render = 1;
                }
            }
#ifdef DEVUI_PLAIN_OPENWRT
        } else if (!menu && !(ext_ok && devui_ext_active(&ext)) && !sms_dialog_visible() && !modal_visible() && !strcmp(g_subpage, "factory.html")) {
            factory_touch(&touch, x, y, pressed, prev_press, now, &need_render);
            dragging = 0; drag_dir = 0; scroll_dir = 0; sliding = 0; segging = 0; armed = 0;
            scroll_inertia = 0; scroll_track_valid = 0; scroll_v = 0.0f;
#endif
        } else if (ext_ok && devui_ext_active(&ext)) {
            if (!pressed) {
                int sx, sy, ex, ey;
                while (devui_ext_active(&ext) &&
                       touch_input_take_stroke(&touch, &sx, &sy, &ex, &ey)) {
                    int dx = ex - sx, dy = ey - sy;
                    int ady = dy < 0 ? -dy : dy;
                    if (sx <= EXT_BACK_EDGE_PX && sy >= ext.content_y &&
                        dx > EXT_BACK_COMMIT_PX && ady <= EXT_BACK_MAX_DY) {
                        devui_ext_deactivate(&ext);
                        touch_input_clear_taps(&touch);
                        need_render = 1;
                        break;
                    }
                }
            }

            if (devui_ext_active(&ext) && !pressed) {
                int tx, ty, cx, cy;
                while (touch_input_take_tap(&touch, &tx, &ty))
                    if (devui_ext_content_point(&ext, tx, ty, &cx, &cy))
                        devui_ext_handle_tap(&ext, cx, cy, now);
            }
            dragging = 0; drag_dir = 0; scroll_dir = 0; sliding = 0; segging = 0; armed = 0;
            scroll_inertia = 0; scroll_track_valid = 0; scroll_v = 0.0f;
        } else if (sms_dialog_visible()) {
            if (pressed && !prev_press) {
                down_x = x;
                down_y = y;
                sms_scroll_start = g_sms_scroll;
                sms_dragging = 0;
            } else if (pressed && prev_press) {
                int dy = y - down_y;
                int ady = dy < 0 ? -dy : dy;
                int next = clampi(sms_scroll_start - dy, 0, g_sms_scroll_max);
                if (!sms_dragging && ady > 6 && next != g_sms_scroll &&
                    sms_point_in_view(down_x, down_y))
                    sms_dragging = 1;
                if (sms_dragging) {
                    if (next != g_sms_scroll && motion_frame_due(now, &last_motion_frame)) {
                        g_sms_scroll = next;
                        render_sms_overlay(&disp, 1);
                        animating = 1;
                    }
                }
            } else if (!pressed && prev_press) {
                int dx = x - down_x, dy = y - down_y;
                int release_was_tap = dx * dx + dy * dy <= 14 * 14;
                if (sms_dragging) {
                    int next = clampi(sms_scroll_start - dy, 0, g_sms_scroll_max);
                    if (next != g_sms_scroll) {
                        g_sms_scroll = next;
                        render_sms_overlay(&disp, 1);
                        animating = 1;
                    }
                } else if (release_was_tap) {
                    const char *act = html_view_click((float)down_x, (float)down_y);
                    sms_dialog_act(act, &touch, &need_render, &disp, now);
                }
                if (g_sms_open >= 0)
                    touch_input_drop_replayed_release(&touch, release_was_tap);
                sms_dragging = 0;
            } else if (!pressed) {
                /* A complete gesture can land while layout is busy. Collapse queued
                 * input to its newest stroke so it cannot replay below the dialog. */
                int sx, sy, ex, ey;
                if (touch_input_take_latest_stroke(&touch, &sx, &sy, &ex, &ey)) {
                    int tx = sx, ty = sy;
                    int dx = ex - sx, dy = ey - sy;
                    int was_tap = dx * dx + dy * dy <= 14 * 14;
                    int have_tap = touch_input_take_latest_tap(&touch, &tx, &ty);
                    if (was_tap) {
                        const char *act = html_view_click((float)(have_tap ? tx : sx),
                                                          (float)(have_tap ? ty : sy));
                        sms_dialog_act(act, &touch, &need_render, &disp, now);
                    } else if (sms_point_in_view(sx, sy) && g_sms_scroll_max > 0) {
                        int next = clampi(g_sms_scroll - dy, 0, g_sms_scroll_max);
                        if (next != g_sms_scroll) {
                            g_sms_scroll = next;
                            render_sms_overlay(&disp, 1);
                            animating = 1;
                        }
                    }
                } else {
                    int tx, ty;
                    if (touch_input_take_latest_tap(&touch, &tx, &ty)) {
                        const char *act = html_view_click((float)tx, (float)ty);
                        sms_dialog_act(act, &touch, &need_render, &disp, now);
                    }
                }
            }
        } else if (modal_visible()) {
            /* second-level band-lock dialog: tap only (level-1 is disabled) */
            if (pressed && !prev_press) {
                down_x = x;
                down_y = y;
            } else if (!pressed && prev_press) {
                int mdx = x - down_x, mdy = y - down_y;
                int modal_was_tap = mdx * mdx + mdy * mdy <= 14 * 14;
                if (modal_was_tap)
                    handle_modal_tap(&disp, x, y, now, &need_render, &animating);
                /* The renderer has already handled this release. Remove its matching
                 * queue entries before a closed modal exposes the button underneath. */
                touch_input_drop_replayed_release(&touch, modal_was_tap);
            } else if (!pressed) {
                int sx, sy, ex, ey, tx, ty;
                int have_stroke = touch_input_take_latest_stroke(&touch, &sx, &sy, &ex, &ey);
                int have_tap = touch_input_take_latest_tap(&touch, &tx, &ty);
                if (have_tap && (!have_stroke ||
                    (ex - sx) * (ex - sx) + (ey - sy) * (ey - sy) <= 14 * 14))
                    handle_modal_tap(&disp, tx, ty, now, &need_render, &animating);
            }
        } else {
            int maxs = g_page_h > H ? g_page_h - H : 0;
#ifdef DEVUI_PLAIN_OPENWRT
            if (!menu && !drag_dir && !scroll_dir && !edge_pull && !back_pull && !sliding && !segging &&
                keys_drain(&disp, &touch, now) > 0) {
                /* those presses are done with: a finger down now is a new one */
                dragging = 0; armed = 0; prev_press = 0;
                last_act = now;
                need_render = 1;
            }
#endif
            if (pressed && scroll_inertia) {
                scroll_inertia = 0;
                scroll_track_valid = 0;
                scroll_v = 0.0f;
            }
            if (scroll_inertia && !pressed && !dragging && !menu && maxs > 0) {
                uint32_t dtm = now > scroll_track_ms ? now - scroll_track_ms : 0;
                if (dtm > 64) dtm = 64;          /* a slow loop slows the glide, never jumps it */
                if (dtm > 0) {
                    float dt = dtm / 1000.0f;
                    float dv = SCROLL_INERTIA_DECEL * dt;
                    if (scroll_v > 0.0f) {
                        scroll_v -= dv;
                        if (scroll_v < 0.0f) scroll_v = 0.0f;
                    } else if (scroll_v < 0.0f) {
                        scroll_v += dv;
                        if (scroll_v > 0.0f) scroll_v = 0.0f;
                    }
                    scroll_pos += scroll_v * dt;
                    int ns = (int)(scroll_pos + (scroll_pos >= 0.0f ? 0.5f : -0.5f));
                    if (ns < 0) { ns = 0; scroll_pos = 0.0f; scroll_v = 0.0f; }
                    if (ns > maxs) { ns = maxs; scroll_pos = (float)maxs; scroll_v = 0.0f; }
                    if (ns != g_scroll) {
                        g_scroll = ns;
                        if (motion_frame_due(now, &last_motion_frame)) {
                            scroll_blit(&disp, g_scroll);
                            animating = 1;
                        }
                    }
                    if (scroll_v == 0.0f || ns == 0 || ns == maxs) {
                        scroll_inertia = 0;
                        need_render = 1;         /* settled: the full page once, at rest */
                    }
                    scroll_track_ms = now;
                }
            }
            if (!pressed && !prev_press && !dragging && !menu) {
                int sx, sy, ex, ey, queued_motion = 0;
                if (touch_input_take_latest_stroke(&touch, &sx, &sy, &ex, &ey)) {
                    int qdx = ex - sx, qdy = ey - sy;
                    int qadx = qdx < 0 ? -qdx : qdx;
                    int qady = qdy < 0 ? -qdy : qdy;
                    if (sheet_edge_pull(&disp, sy, qdx, qdy, maxs)) {
                        queued_motion = 1;
                        animating = 1;
                        touch_input_clear_taps(&touch);
                    } else if (qdx >= QUEUED_SWIPE_PX && qadx > qady && back_pull_ok(sx) && back_pull_begin(&disp)) {
                        back_pull_end(&disp, qdx, 1);
                        queued_motion = 1;
                        animating = 1;
                        last_act = now;
                        touch_input_clear_taps(&touch);
                    } else if (!g_subpage[0] && g_npages > 1 && qadx >= QUEUED_SWIPE_PX && qadx > qady) {
                        int dir = qdx < 0 ? 1 : -1;
                        int target = (g_cur + (dir > 0 ? 1 : g_npages - 1)) % g_npages;
                        int o_now = dir > 0 ? -qdx : (W - qdx);
                        if (o_now < 0) o_now = 0;
                        if (o_now > W) o_now = W;
                        scroll_inertia = 0;
                        scroll_track_valid = 0;
                        scroll_v = 0.0f;
                        prep_pair(&disp, target, dir);
                        anim_o(&disp, o_now, dir > 0 ? W : 0);
                        swipe_land(&disp, dir > 0 ? g_bufB : g_bufA, target);
                        animating = 1;
                        last_motion_frame = now;
                        queued_motion = 1;
                        touch_input_clear_taps(&touch);
                    } else if (qady >= QUEUED_SCROLL_PX && qady >= qadx && maxs > 0) {
                        int bufh = g_page_h > SCROLLMAX ? SCROLLMAX : g_page_h;
                        int rh = scrollbuf_prepare(CUR_PATH, bufh);
                        int ns;
                        g_scroll_h = rh > bufh ? bufh : rh;
                        maxs = g_scroll_h > H ? g_scroll_h - H : 0;
                        ns = g_scroll - qdy;
                        if (ns < 0) ns = 0;
                        if (ns > maxs) ns = maxs;
                        scroll_inertia = 0;
                        scroll_track_valid = 0;
                        scroll_v = 0.0f;
                        if (ns != g_scroll) {
                            g_scroll = ns;
                            scroll_pos = (float)g_scroll;
                            scroll_blit(&disp, g_scroll);
                            animating = 1;
                            last_motion_frame = now;
                        }
                        queued_motion = 1;
                        touch_input_clear_taps(&touch);
                    }
                }
                if (!queued_motion) {
                    int tx, ty;
                    if (touch_input_take_latest_tap(&touch, &tx, &ty)) {
                        x = tx; y = ty;
                        down_x = tx; down_y = ty;
                        dragging = 1; drag_dir = 0; scroll_dir = 0; scroll_start = g_scroll; sliding = 0; segging = 0; armed = 0;
                        drag_down_ms = now;
                        scroll_inertia = 0;
                        scroll_track_valid = 0;
                        scroll_v = 0.0f;
                        last_motion_frame = 0;
                        replay_release = 1;
                        prev_press = 1;  /* reuse the normal release/action path below */
                    }
                }
            }
            if (pressed && !prev_press) {
                down_x = x; down_y = y; dragging = 1; drag_dir = 0; scroll_dir = 0; scroll_start = g_scroll; sliding = 0; segging = 0; armed = 0;
                last_motion_frame = 0;
                drag_down_ms = now;
                scroll_track_valid = 0; scroll_v = 0.0f;
                armed = 0;
                int bx, by, bw, bh;   /* a slider / segmented control under the finger is only armed */
                if (html_view_rect("#bright-bar", &bx, &by, &bw, &bh) &&
                    x >= bx && x < bx + bw && y >= by - CTRL_HIT_PX && y < by + bh + CTRL_HIT_PX) {
                    armed = 1; bar_x = bx; bar_w = bw;
                } else if (html_view_rect("#glass-bar", &bx, &by, &bw, &bh) &&
                           x >= bx && x < bx + bw && y >= by - CTRL_HIT_PX && y < by + bh + CTRL_HIT_PX) {
                    armed = 2; bar_x = bx; bar_w = bw;   /* glass transparency */
                } else if (html_view_rect("#blur-bar", &bx, &by, &bw, &bh) &&
                           x >= bx && x < bx + bw && y >= by - CTRL_HIT_PX && y < by + bh + CTRL_HIT_PX) {
                    armed = 3; bar_x = bx; bar_w = bw;   /* glass blur */
                } else {   /* segmented controls: net mode / auto-off / refresh / the speed test's options */
                    int which = 0, n = 4;
                    if (seg_arm_at(x, y, &which, &n, &bx, &by, &bw, &bh)) {
                        armed = 4; seg_which = which; seg_n = n;
                        seg_x = bx; seg_y = by; seg_w = bw; seg_h = bh;
                    }
                }
            }
            else if (pressed && dragging && !menu) {
                if (armed && !sliding && !segging) {
                    /* An armed control takes a horizontal drag; a vertical one
                     * goes on as a scroll or a pull, the value untouched. */
                    switch (ctrl_arm_decide(x - down_x, y - down_y)) {
                    case CTRL_TAKE:
                        arm_clear();
                        if (armed == 4) {
                            segging = 1;
                            g_segdrag = seg_which;
                            render(&disp, CUR_PATH);          /* plain seg (no cell highlight) */
                            capture_fb(&disp);
                            seg_box(&disp, seg_x, seg_y, seg_w, seg_h, seg_n, x);
                        } else {
                            sliding = armed;
                            if (sliding == 3)      set_blur_x(x, bar_x, bar_w);
                            else if (sliding == 2) set_glass_x(x, bar_x, bar_w);
                            else                   set_bright_x(x, bar_x, bar_w);
                            render(&disp, CUR_PATH);
                        }
                        armed = 0;
                        last_motion_frame = now;
                        animating = 1;
                        break;
                    case CTRL_RELEASE:
                        armed = 0;
                        break;
                    default:
                        break;
                    }
                }
                if (armed) {
                    /* still inside the slop: wait */
                }
                else if (sliding) {
                    if (sliding == 3)      set_blur_x(x, bar_x, bar_w);
                    else if (sliding == 2) set_glass_x(x, bar_x, bar_w);
                    else                   set_bright_x(x, bar_x, bar_w);
                    if (motion_frame_due(now, &last_motion_frame)) {
                        render(&disp, CUR_PATH);
                        animating = 1;
                    }
                }
                else if (segging) {
                    if (motion_frame_due(now, &last_motion_frame)) {
                        seg_box(&disp, seg_x, seg_y, seg_w, seg_h, seg_n, x);
                        animating = 1;
                    }
                }
                else {
                int dx = x - down_x, dy = y - down_y;
                int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
                if (drag_dir == 0 && scroll_dir == 0 && !edge_pull && !back_pull) {
                    struct gesture_ctx gc = { H, g_sheet, g_subpage[0] != 0, g_scroll, maxs, g_npages,
                                              back_pull_ok(down_x) };
                    switch (gesture_classify(down_y, dx, dy, &gc)) {
                    case GES_PENDING:
                        break;
                    case GES_SHEET:
                        if (sheet_pull_begin(&disp, dy > 0 ? 1 : -1, down_y, maxs))
                            edge_pull = 1;          /* the sheet follows the finger from here */
                        else
                            dragging = 0;
                        break;
                    case GES_BACK:
                        if (back_pull_begin(&disp)) back_pull = 1;   /* the page follows the finger off to the right */
                        else dragging = 0;
                        break;
                    case GES_PAGE:
                        drag_dir = dx < 0 ? 1 : -1;
                        drag_target = (g_cur + (drag_dir > 0 ? 1 : g_npages - 1)) % g_npages;
                        prep_pair(&disp, drag_target, drag_dir);
                        break;
                    case GES_SCROLL: {
                        scroll_dir = 1; scroll_start = g_scroll;
                        int bufh = g_page_h > SCROLLMAX ? SCROLLMAX : g_page_h;  /* prerender once */
                        int rh = scrollbuf_prepare(CUR_PATH, bufh);
                        g_scroll_h = rh > bufh ? bufh : rh;
                        maxs = g_scroll_h > H ? g_scroll_h - H : 0;
                        scroll_track_pos = g_scroll;
                        scroll_track_ms = now;
                        scroll_track_valid = 0;
                        scroll_v = 0.0f;
                        break;
                    }
                    default:
                        /* nothing to drag here (a diagonal, a sideways drag on a
                         * second-level page, a vertical one on a page that does not
                         * scroll): still a tap until the finger leaves the tap radius,
                         * as in r52 - a key or a toggle pressed with a wobble works */
                        if (!tap_still_possible(dx, dy)) dragging = 0;
                        break;
                    }
                }
                if (drag_dir != 0) {
                    if (motion_frame_due(now, &last_motion_frame)) {
                        compose_frame(&disp, drag_dir > 0 ? -dx : (W - dx));
                        animating = 1;
                    }
                } else if (edge_pull && g_pull.active) {
                    int due = motion_frame_due(now, &last_motion_frame);
                    sheet_pull_track(&disp, dy, now, due);
                    if (due) animating = 1;
                } else if (back_pull) {
                    if (motion_frame_due(now, &last_motion_frame)) {
                        back_draw(&disp, dx);
                        animating = 1;
                    }
                } else if (scroll_dir != 0) {
                    int ns = scroll_start - dy;
                    if (ns < 0) ns = 0;
                    if (ns > maxs) ns = maxs;
                    if (ns != g_scroll) {
                        if (scroll_track_ms && now > scroll_track_ms) {
                            float inst = (ns - scroll_track_pos) * 1000.0f / (float)(now - scroll_track_ms);
                            scroll_v = scroll_track_valid ? (scroll_v * 0.65f + inst * 0.35f) : inst;
                            scroll_v = clamp_scroll_v(scroll_v);
                            scroll_track_valid = 1;
                        }
                        g_scroll = ns;
                        scroll_pos = (float)g_scroll;
                        scroll_track_pos = g_scroll;
                        scroll_track_ms = now;
                        if (motion_frame_due(now, &last_motion_frame)) {
                            scroll_blit(&disp, g_scroll);
                            animating = 1;
                        }
                    }
                }
                }
            }
            else if (!pressed && prev_press) {
                int rel_dx = x - down_x, rel_dy = y - down_y;
                if (armed && dragging && rel_dx * rel_dx + rel_dy * rel_dy <= 14 * 14) {
                    /* a tap on an armed control sets it where the finger was */
                    arm_clear();
                    if (armed == 4) {
                        segging = 1;
                    } else {
                        sliding = armed;
                        if (sliding == 3)      set_blur_x(x, bar_x, bar_w);
                        else if (sliding == 2) set_glass_x(x, bar_x, bar_w);
                        else                   set_bright_x(x, bar_x, bar_w);
                        need_render = 1;
                    }
                }
                armed = 0;
                int release_was_tap = dragging && !sliding && !segging && !edge_pull && !back_pull &&
                                      drag_dir == 0 && scroll_dir == 0 &&
                                      rel_dx * rel_dx + rel_dy * rel_dy <= 14 * 14;
                int dx = rel_dx;
                if (back_pull) {
                    back_pull_end(&disp, rel_dx, now - drag_down_ms < BACK_FLICK_MS);
                    touch_input_clear_taps(&touch);
                    animating = 1;
                    last_act = now;
                }
                else if (edge_pull) {
                    if (g_pull.active) {
                        sheet_pull_end(&disp, rel_dy, now);
                        touch_input_clear_taps(&touch);
                        animating = 1;
                    } else if (dragging && !menu && sheet_edge_pull(&disp, down_y, rel_dx, rel_dy, maxs)) {
                        touch_input_clear_taps(&touch);
                        animating = 1;
                    }
                }
                else if (sliding >= 2) wallpaper_save();   /* persist glass after drag */
                else if (sliding) { save_settings(); /* persist brightness after drag */ }
                else if (segging) {   /* snap to nearest cell + apply */
                    int c = clampi((x - seg_x) * seg_n / (seg_w > 0 ? seg_w : 1), 0, seg_n - 1);
                    if (seg_which == 1) {
#ifdef DEVUI_PLAIN_OPENWRT
                        netmode_pick(g_nm[c].id, now);
#else
                        net_mode_apply(netmode_value(c));
                        snprintf(g_net_pending, sizeof g_net_pending, "%s", netmode_value(c));
#endif
                    } else if (seg_which == 2) {
                        g_autooff_ms = g_autooffs[c].ms; last_act = now; save_settings();
                    } else if (seg_which >= SEG_ST_SRC) {
                        (void)speedtest_seg_apply(seg_which, c, now);   /* refused with a toast while a run is on */
                        last_act = now;
                    } else if (seg_which == SEG_SEASON) {
                        season_set(c); aux_kick(); last_act = now;
                    } else if (seg_which == 3) {
                        g_refresh_ms = normalize_refresh_ms(g_refresh_rates[c].ms);
                        (void)datad_set_refresh_ms(g_refresh_ms);
                        if (g_refresh_ms > 0) {
                            if (data_backend_commit_latest()) need_render = 1;
                            state_pending = 0;
                        }
                        last_data = 0;
                        save_settings();
                    }
                    g_segdrag = 0; need_render = 1;
                }
                else if (dragging && drag_dir != 0) {            /* finish or snap back */
                    int adx = dx < 0 ? -dx : dx;
                    uint32_t held = now - drag_down_ms;
                    /* far enough, or a quick flick the way the drag went */
                    int commit = adx > W * 30 / 100 ||
                                 (adx >= 24 && held < 300 && (dx < 0) == (drag_dir > 0));
                    int o_now = drag_dir > 0 ? -dx : (W - dx);
                    if (o_now < 0) o_now = 0; if (o_now > W) o_now = W;
                    anim_o(&disp, o_now, drag_dir > 0 ? (commit ? W : 0) : (commit ? 0 : W));
                    if (commit) {
                        swipe_land(&disp, drag_dir > 0 ? g_bufB : g_bufA, drag_target);
                    } else {
                        /* After a snap-back the on-screen pixels no longer match the
                         * cached HTML of the current page. Force a full re-render so
                         * native-drawn content from the neighbor page (for example
                         * charts) cannot leak onto the restored page. */
                        invalidate_render_html_cache();
                        need_render = 1;
                    }
                } else if (dragging && scroll_dir != 0) {   /* scroll settled */
                    uint32_t gdt = (drag_down_ms && now > drag_down_ms) ? (now - drag_down_ms) : 0;
                    if (gdt > 0) {
                        float rel_v = (-(float)(y - down_y)) * 1000.0f / (float)gdt;
                        if (scroll_track_valid) scroll_v = clamp_scroll_v(scroll_v * 0.55f + rel_v * 0.45f);
                        else                    scroll_v = clamp_scroll_v(rel_v);
                    }
                    if (fabsf(scroll_v) >= SCROLL_INERTIA_MIN_V && maxs > 0) {
                        scroll_inertia = 1;          /* glides on from the page buffer; renders once it stops */
                        scroll_pos = (float)g_scroll;
                        scroll_track_ms = now;
                    } else {
                        scroll_inertia = 0;
                        scroll_v = 0.0f;
                        need_render = 1;
                    }
                } else if (dragging) {                      /* tap -> action */
                    const char *act = tap_action(x, y);
                    if (!strncmp(act, "act:", 4)) {
                        const char *a = act + 4;
                        if (!arm_held(a)) arm_clear();   /* another control: the one that waited does not any more */
#ifdef DEVUI_PLAIN_OPENWRT
                        /* On plain OpenWrt reverse charging, the network function of the USB port and NFC go
                         * to the system's own services; the vendor firmware's ADB, tethering and Wi-Fi
                         * power-save switches have no counterpart (their rows are not shown), and none of
                         * them runs the vendor's scripts. */
                        if (!strcmp(a, "nfc")) {
                            if (g_nfc_on >= 0 && !(g_nfc_pending >= 0 && now < g_nfc_until)) {
                                int target = !(g_nfc_pending >= 0 ? g_nfc_pending : g_nfc_on);
                                datad_control_async("nfc.set", target ? "{\"enabled\":true}" : "{\"enabled\":false}", NULL);
                                g_nfc_pending = target;
                                g_nfc_until = now + 6000;
                            }
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strcmp(a, "usbpower")) {
                            int cur = g_pb_pending >= 0 ? g_pb_pending : g_pb_on;
                            if (g_pb_on >= 0 && !(g_pb_pending >= 0 && now < g_pb_until) && !g_pb_busy && !(g_pb_blocked && !cur)) {
                                int target = !cur;
                                datad_control_async("powerbank.set", target ? "{\"enabled\":true}" : "{\"enabled\":false}", NULL);
                                g_pb_pending = target;
                                g_pb_until = now + 12000;    /* the service may take some 8 s (a power role swap) */
                                g_pb_tap = now;
                            }
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strcmp(a, "otaupdate")) {    /* installs and restarts at once: asked twice */
                            if (g_ota_wipe) {             /* a page drawn before the offer changed: web page only */
                                snprintf(g_toast, sizeof g_toast, "请前往网页端确认更新");
                                g_toast_until = now + 4000;
                                g_ota_confirm_until = 0;
                            } else if (now < g_ota_confirm_until) {
                                datad_control_async("ota.update", NULL, NULL);
                                g_ota_confirm_until = 0;
                                g_ota_hold_until = now + 8000;
                            } else g_ota_confirm_until = now + 4000;
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strcmp(a, "otaapply")) {     /* a restart: asked twice */
                            if (now < g_ota_confirm_until) {
                                datad_control_async("ota.apply", NULL, NULL);
                                g_ota_confirm_until = 0;
                                snprintf(g_toast, sizeof g_toast, "正在重启");
                                g_toast_until = now + 4000;
                            } else g_ota_confirm_until = now + 4000;
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strncmp(a, "usbdir:", 7)) {
                            const char *m = a + 7;
                            if (g_usbdir[0] && strcmp(m, g_usbdir_pending[0] ? g_usbdir_pending : g_usbdir) &&
                                (!strcmp(m, "in") || !strcmp(m, "out"))) {
                                char params[32];
                                snprintf(params, sizeof params, "{\"dir\":\"%s\"}", m);
                                datad_control_async("usb.dir.set", params, NULL);
                                snprintf(g_usbdir_pending, sizeof g_usbdir_pending, "%s", m);
                                g_usbdir_until = now + 10000;
                            }
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strncmp(a, "usbmode:", 8)) {
                            const char *m = a + 8;
                            if (g_usbmode[0] && strcmp(m, g_usbmode_pending[0] ? g_usbmode_pending : g_usbmode) &&
                                (!strcmp(m, "ncm") || !strcmp(m, "rndis") || !strcmp(m, "ecm"))) {
                                char params[40];
                                snprintf(params, sizeof params, "{\"mode\":\"%s\"}", m);
                                datad_control_async("usb.net.set", params, NULL);
                                snprintf(g_usbmode_pending, sizeof g_usbmode_pending, "%s", m);
                                g_usbmode_until = now + 15000;
                            }
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strncmp(a, "tfcard:", 7)) {   /* the MU5252 page: asked twice, then sent */
                            int line = a[7] - '0', v = a[8] == ':' ? atoi(a + 9) : -1;
                            int ok_v = line == 0 ? (v == 1 || v == 2) : (v == 0 || v == 1);
                            if (line >= 0 && line <= 2 && ok_v && !g_tfcard_dis[line] && v != g_tfcard_cur[line]) {
                                char key[8];
                                g_tfmode_arm[0] = 0;
                                snprintf(key, sizeof key, "%d:%d", line, v);
                                if (!strcmp(g_tfcard_arm, key) && now < g_tfcard_arm_until) {
                                    char params[48];
                                    g_tfcard_arm[0] = 0;
                                    if (line == 0) {
                                        snprintf(params, sizeof params, "{\"slot\":%d}", v);
                                        datad_control_async("sim.set_slot", params, NULL);
                                        g_simslot_pending = v;
                                        g_simslot_until = now + 25000;
                                        snprintf(g_toast, sizeof g_toast, "正在切换至卡 %d", v);
                                    } else {
                                        snprintf(params, sizeof params, "{\"id\":%d,\"slot\":%d}", line, v);
                                        datad_control_async("tf.card.set", params, NULL);
                                        g_tfcard_pend[line] = v;
                                        g_tfcard_pend_at[line] = now;
                                        g_tfcard_dis[line] = 1;
                                        snprintf(g_toast, sizeof g_toast, "正在切卡，约一分钟");
                                    }
                                } else {
                                    snprintf(g_tfcard_arm, sizeof g_tfcard_arm, "%s", key);
                                    g_tfcard_arm_until = now + 4000;
                                    snprintf(g_toast, sizeof g_toast, "再点一次确认切卡");
                                }
                                g_toast_until = now + 3000;
                            }
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strncmp(a, "tfmode:", 7)) {   /* the MU5252 page: 4G1/4G2 mode (data/sms/off), asked twice */
                            int line = a[7] - '0', v = a[8] == ':' ? atoi(a + 9) : -1;
                            if ((line == 1 || line == 2) && v >= 0 && v <= 2 && !g_tfmode_dis[line] && v != g_tfmode_cur[line]) {
                                char key[8];
                                g_tfcard_arm[0] = 0;
                                snprintf(key, sizeof key, "%d:%d", line, v);
                                if (!strcmp(g_tfmode_arm, key) && now < g_tfmode_arm_until) {
                                    char params[48];
                                    int gnum = 3 - line;   /* line 2 = 4G1, line 1 = 4G2 */
                                    g_tfmode_arm[0] = 0;
                                    snprintf(params, sizeof params, "{\"id\":%d,\"mode\":%d}", line, v);
                                    datad_control_async("tf.mode.set", params, NULL);
                                    g_tfmode_pend[line] = v;
                                    g_tfmode_pend_at[line] = now;
                                    g_tfmode_dis[line] = 1;
                                    g_tfcard_dis[line] = 1;
                                    snprintf(g_toast, sizeof g_toast, "%s 4G%d%s",
                                             v == 2 ? "正在关闭" : v == 1 ? "正在切换" : "正在开启",
                                             gnum, v == 1 ? " 至仅短信" : v == 0 ? " 数据模式" : "");
                                } else {
                                    snprintf(g_tfmode_arm, sizeof g_tfmode_arm, "%s", key);
                                    g_tfmode_arm_until = now + 4000;
                                    snprintf(g_toast, sizeof g_toast, "再点一次确认切换");
                                }
                                g_toast_until = now + 3000;
                            }
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strncmp(a, "simslot:", 8)) {
                            sim_slot_tap(atoi(a + 8), now);
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strcmp(a, "homewifi")) {
                            home_wifi_tap();
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strcmp(a, "smsnew")) {        /* writing a new message */
                            g_cmp_num[0] = g_cmp_text[0] = 0;
                            g_cmp_field = g_cmp_layer = 0;
                            if (subpage_open("smsnew.html")) { g_modal = 0; g_sms_open = -1; invalidate_render_html_cache(); }
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strncmp(a, "cmpf:", 5)) {     /* the field the keyboard writes to */
                            g_cmp_field = a[5] == '1';
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strcmp(a, "wifiqr") || !strncmp(a, "wifiqr:", 7)) {   /* the code; another network's */
                            if (a[6]) g_qr_sel = atoi(a + 7);
                            else if (wifi_qr_open()) { g_modal = 0; g_sms_open = -1; invalidate_render_html_cache(); }
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strcmp(a, "wifiedit")) {
                            devui_data_t snap;
                            if (!data_refresh(&snap)) memset(&snap, 0, sizeof snap);
                            wifi_edit_load(&snap, NULL, wifi_enc_keyless(wifi_enc_norm(snap.wifi_enc)) ? 0 : 1);
                            if (subpage_open("wifiedit.html")) { g_modal = 0; g_sms_open = -1; invalidate_render_html_cache(); }
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strncmp(a, "wifienc:", 8)) {
                            wifi_enc_tap(a + 8, now);
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strncmp(a, "wfenc:", 6) || !strncmp(a, "wff:", 4) || !strcmp(a, "wfrand")) {
                            wifi_edit_tap(a, now);
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strcmp(a, "wfeye")) {
                            g_wf_show = !g_wf_show;
                            need_render = 1;
                            goto action_done;
                        }
                        if (key_act(act, now)) {
                            need_render = 1;
                            goto action_done;
                        }
                        if (!strcmp(a, "adb") || !strcmp(a, "usbnet") || !strcmp(a, "psm")) {
                            need_render = 1;
                            goto action_done;
                        }
#endif
                        if (!strcmp(a, "poweroff")) {
                            if (g_pwr_confirm == 1) {        /* confirmed: blank first (instant feedback), then power off */
                                screen_off(&disp); datad_control_async("device.poweroff", NULL, "poweroff");
                            } else { g_pwr_confirm = 1; g_pwr_until = now + 4000; need_render = 1; }
                        }
                        else if (!strcmp(a, "reboot")) {
                            if (g_pwr_confirm == 2) { screen_off(&disp); datad_control_async("device.reboot", NULL, "reboot"); }
                            else { g_pwr_confirm = 2; g_pwr_until = now + 4000; need_render = 1; }
                        }
                        else if (!strcmp(a, "close"))     { menu = 0; g_pwr_confirm = 0; need_render = 1; }
                        else if (!strcmp(a, "menu"))      { backlight_on(); menu = 1; g_pwr_confirm = 0; need_render = 1; }
                        else if (!strcmp(a, "update")) {
                            menu = 0;
                            update_card_open(&disp);
                            last_act = now;
                            need_render = 1;
                        }
                        else if (!strncmp(a, "sub:", 4)) {
                            if (subpage_open(a + 4)) {
                                menu = 0;
                                g_modal = 0;
                                g_sms_open = -1;
                                invalidate_render_html_cache();
                            } else {
                                snprintf(g_toast, sizeof g_toast, "页面不可用");
                                g_toast_until = now + 1600;
                            }
                            last_act = now;
                            need_render = 1;
                        }
                        else if (!strncmp(a, "func:", 5)) {
                            if (function_page_open(a + 5)) {
                                menu = 0;
                                g_modal = 0;
                                g_sms_open = -1;
                                invalidate_render_html_cache();
                            } else {
                                snprintf(g_toast, sizeof g_toast, "页面不可用");
                                g_toast_until = now + 1600;
                            }
                            last_act = now;
                            need_render = 1;
                        }
                        else if (!strcmp(a, "backfunc")) {
#ifdef DEVUI_PLAIN_OPENWRT
                            if (!strcmp(g_subpage, "smsnew.html") && subpage_open("sms.html")) { /* back to the list */ }
                            else if (!strcmp(g_subpage, "wifiedit.html") && subpage_open("wifi.html")) { /* back to wifi */ }
                            else if (!strcmp(g_subpage, "wifiqr.html") && g_qr_from_wifi && subpage_open("wifi.html")) { } else
#endif
                            subpage_back();
                            menu = 0;
                            g_modal = 0;
                            g_sms_open = -1;
                            invalidate_render_html_cache();
                            last_act = now;
                            need_render = 1;
                        }
                        else if (!strcmp(a, "theme")) {
                            g_theme = (g_theme + 1) % NTHEMES;
                            save_settings();
                            apply_glass();                    /* the "主题" glass colour follows */
                            snprintf(g_toast, sizeof g_toast, "主题：%s", g_themes[g_theme].name);
                            g_toast_until = now + 1600;
                            need_render = 1;
                        }
                        else if (!strncmp(a, "theme:", 6)) {   /* one of the four, on the system page */
                            int k = a[6] >= '0' && a[6] <= '9' && !a[7] ? a[6] - '0' : -1;
                            if (k >= 0 && k < NTHEMES && k != g_theme) {
                                g_theme = k;
                                save_settings();
                                apply_glass();
                            }
                            need_render = 1;
                        }
                        else if (!strncmp(a, "season:", 7)) {   /* holiday decorations: on, off */
                            season_set(atoi(a + 7));
                            aux_kick();
                            need_render = 1;
                        }
                        else if (!strcmp(a, "revealkey")) { g_show_key = !g_show_key; need_render = 1; }
                        else if (!strcmp(a, "revealcell")) { g_show_cellid = !g_show_cellid; need_render = 1; }
                        else if (!strcmp(a, "revealimei")) { g_show_imei = !g_show_imei; need_render = 1; }
                        else if (!strcmp(a, "refreshambr")) {
                            datad_control_async("qos.reload", NULL, NULL);
                            snprintf(g_toast, sizeof g_toast, "已请求刷新 AMBR");
                            g_toast_until = now + 1600;
                            need_render = 1;
                        }
                        else if (!strcmp(a, "neighbors")) {
                            g_neighbor_open = !g_neighbor_open;
                            invalidate_render_html_cache();
                            last_act = now;
                            need_render = 1;
                        }
                        else if (!strcmp(a, "spunit"))    { g_speed_bits = !g_speed_bits; save_settings(); need_render = 1; }
                        else if (!strcmp(a, "spunit:1") || !strcmp(a, "spunit:0")) {
                            int bits = a[7] == '1';
                            if (bits != g_speed_bits) { g_speed_bits = bits; save_settings(); }
                            need_render = 1;
                        }
                        else if (!strcmp(a, "batpct"))    { g_show_batpct = !g_show_batpct; save_settings(); need_render = 1; }
                        else if (!strcmp(a, "sbspeed"))   { g_show_sbspeed = !g_show_sbspeed; save_settings(); need_render = 1; }
                        else if (!strcmp(a, "textadapt")) {
                            g_text_adapt = !g_text_adapt;
                            html_view_set_text_adapt(g_text_adapt);
                            save_settings();
                            invalidate_render_html_cache();
                            need_render = 1;
                        }
                        else if (!strcmp(a, "glass")) {     /* tap position on the bar = transparency */
                            int bx, by, bw, bh;
                            if (html_view_rect("#glass-bar", &bx, &by, &bw, &bh) && bw > 0) {
                                set_glass_x(x, bx, bw);
                                wallpaper_save();
                            }
                            invalidate_render_html_cache();
                            need_render = 1;
                        }
                        else if (!strcmp(a, "glassblur")) { /* tap position on the bar = blur */
                            int bx, by, bw, bh;
                            if (html_view_rect("#blur-bar", &bx, &by, &bw, &bh) && bw > 0) {
                                set_blur_x(x, bx, bw);
                                wallpaper_save();
                            }
                            need_render = 1;
                        }
                        else if (!strncmp(a, "glasstint:", 10)) {
                            g_glass_tint = clampi(atoi(a + 10), 0, NTINTS - 1);
                            wallpaper_save();
                            invalidate_render_html_cache();
                            need_render = 1;
                        }
                        else if (!strcmp(a, "nfc")) {
                            static devui_data_t dd; char cmd[120];
                            int on = (data_refresh_live(&dd) && dd.nfc_switch) ? 0 : 1;
                            snprintf(cmd, sizeof cmd,
                                "ubus call zwrt_nfc zwrt_nfc_wifi_set '{\"switch\":%d,\"flag\":2}' >/dev/null 2>&1", on);
                            /* without flag datad keeps the vendor's current NFC Wi-Fi target */
                            datad_control_async("nfc.set", on ? "{\"enabled\":true}" : "{\"enabled\":false}", cmd);
                            need_render = 1;
                        }
                        else if (!strcmp(a, "wifi")) { wifi_master_tap(now); need_render = 1; }
                        else if (!strcmp(a, "wifi24") || !strcmp(a, "wifi5") || !strcmp(a, "wifi6")) {
                            wifi_band_tap(a, now);
                            need_render = 1;
                        }
                        else if (dev_is_tf() && !strcmp(a, "agg")) {
                            /* aggregation on: one tap; off drops the bonded link, so arm first */
                            if (g_agg_on == 1 && (int32_t)(now - g_agg_armed_until) >= 0) {
                                g_agg_armed_until = now + 4000;
                                snprintf(g_toast, sizeof g_toast, "再点一次关闭聚合");
                                g_toast_until = now + 2000;
                            } else {
                                int on = g_agg_on != 1;
                                datad_control_async("aggregation.set",
                                                    on ? "{\"enabled\":true}" : "{\"enabled\":false}", NULL);
                                g_agg_on = on;
                                g_agg_armed_until = 0;
                                g_agg_hold_until = now + 15000;
                                snprintf(g_toast, sizeof g_toast, on ? "正在开启聚合" : "正在关闭聚合");
                                g_toast_until = now + 1600;
                            }
                            need_render = 1;
                        }
                        else if (dev_is_tf() && (!strncmp(a, "fan:", 4) || !strcmp(a, "fanon"))) {
                            /* fanon: control-center toggle between always-on and the curve */
                            const char *m = a[3] == ':' ? a + 4 :
                                            !strcmp(g_fan_mode, "always_on") ? "custom" : "always_on";
                            if (!strcmp(m, "automatic") || !strcmp(m, "custom") || !strcmp(m, "always_on")) {
                                char params[48];
                                snprintf(params, sizeof params, "{\"mode\":\"%s\"}", m);
                                datad_control_async("cooling.fan.set_mode", params, NULL);
                                snprintf(g_fan_mode, sizeof g_fan_mode, "%s", m);
                                g_fan_hold_until = now + 5000;
                            }
                            need_render = 1;
                        }
                        else if (dev_is_tf() && (!strncmp(a, "liq:", 4) || !strcmp(a, "liqon"))) {
                            /* liqon: control-center toggle between high and automatic */
                            const char *m = a[3] == ':' ? a + 4 :
                                            (!strcmp(g_liq_mode, "low") || !strcmp(g_liq_mode, "high")) ? "automatic" : "high";
                            if (!strcmp(m, "automatic") || !strcmp(m, "low") || !strcmp(m, "high")) {
                                char params[48];
                                snprintf(params, sizeof params, "{\"mode\":\"%s\"}", m);
                                datad_control_async("cooling.liquid.set_mode", params, NULL);
                                snprintf(g_liq_mode, sizeof g_liq_mode, "%s", m);
                                g_liq_hold_until = now + 5000;
                            }
                            need_render = 1;
                        }
                        else if (!strcmp(a, "dps")) {   /* power direct-supply mode */
                            int on = (g_dps == 1);
                            char cmd[160];
                            snprintf(cmd, sizeof cmd,
                                "ubus call zwrt_bsp.charger set '{\"direct_power_supply_mode\":\"%s\"}' >/dev/null 2>&1",
                                on ? "disable" : "enable");
                            datad_control_async("power.direct_supply.set",
                                                on ? "{\"enabled\":false}" : "{\"enabled\":true}", cmd);
                            g_dps = !on;
                            g_dps_hold_until = now + 5000;
                            need_render = 1;
                        }
                        else if (!strcmp(a, "psm")) {
                            int turn_on = g_wpsm == 1 ? 0 : 1;   /* power_save on = battery saving */
                            const char *m = turn_on ? "on" : "off";
                            /* The switch owns /etc/hotplug.d/iface/99-disable-powersave: it writes
                             * the script itself (re-applying the chosen mode on every ifup) and
                             * applies it now, so the feature is self-contained; nothing needs to be
                             * pre-installed. (Also drop the legacy "psm" file from older builds, which
                             * sorts later and would otherwise override this one.) */
                            char cmd[700];
                            snprintf(cmd, sizeof cmd,
                                "(mkdir -p /etc/hotplug.d/iface; rm -f /etc/hotplug.d/iface/psm; "
                                "{ echo '#!/bin/sh'; echo '[ \"$ACTION\" = ifup ] && {'; "
                                "echo '  iw dev wlan0 set power_save %s 2>/dev/null'; "
                                "echo '  iw dev wlan1 set power_save %s 2>/dev/null'; "
                                "echo '  iw dev wlan2 set power_save %s 2>/dev/null'; "
                                "echo '  iw dev wlan3 set power_save %s 2>/dev/null'; echo '}'; } "
                                "> /etc/hotplug.d/iface/99-disable-powersave; "
                                "chmod +x /etc/hotplug.d/iface/99-disable-powersave; "
                                "for w in wlan0 wlan1 wlan2 wlan3; do iw dev $w set power_save %s 2>/dev/null; done) "
                                ">/dev/null 2>&1 &",
                                m, m, m, m, m);
                            system(cmd);
                            g_wpsm = turn_on;
                            need_render = 1;
                        }
                        else if (!strcmp(a, "adb")) {
                            static devui_data_t dd;
                            const char *mode = "debug";
                            if (data_refresh_live(&dd) && !strcmp(dd.usb_mode, "debug") &&
                                !usb_pid_is("90b1") && !usb_pid_is("90B1"))
                                mode = "user";
                            g_adb_pending = !strcmp(mode, "debug");
                            char cmd[160];
                            if (g_adb_pending)
                                snprintf(cmd, sizeof cmd,
                                    "/sbin/usb_composition 9059 n n y y >/dev/null 2>&1 &");
                            else
                                snprintf(cmd, sizeof cmd,
                                    "ubus call zwrt_bsp.usb set '{\"mode\":\"user\"}' >/dev/null 2>&1");
                            /* Turning ADB on keeps the existing 9059 composition switch;
                             * datad has no action for it. */
                            if (g_adb_pending) system(cmd);
                            else datad_control_async("usb.set", "{\"mode\":\"user\"}", cmd);
                            need_render = 1;
                        }
                        else if (dev_is_tf() && (!strcmp(a, "usbpower") || !strcmp(a, "usbnet"))) {
                            /* no reverse charging or USB tethering on the TopFlow */
                            need_render = 1;
                        }
                        else if (!strcmp(a, "usbpower")) {
                            if (g_typec_pending >= 0 && now < g_typec_until) {
                                need_render = 1;
                                goto action_done;
                            }
                            int cur = g_typec_source == 1;
                            int target = !cur;
                            int net_active = ((g_usb_net_pending >= 0 ? g_usb_net_pending : g_usb_net) == 1 ||
                                              usb_pid_is("9057") ||
                                              usb_pid_is("90b1") || usb_pid_is("90B1"));
                            if (net_active) {
                                system("touch /tmp/u60-usbnet-switching");
                                if (target) usb_net_apply_source_async();
                                else        usb_net_apply_sink_async();
                                usb_net_watchdog_start();
                                g_usb_net = 1;
                            } else {
                                usb_power_only_apply_async(target);
                            }
                            g_typec_source = target;
                            g_typec_pending = target;
                            g_typec_until = now + 20000;
                            need_render = 1;
                        }
                        else if (!strcmp(a, "usbnet")) {
                            char cmd[900];
                            int cur = g_usb_net_pending >= 0 ? g_usb_net_pending :
                                      ((g_usb_net == 1) || usb_pid_is("9057") ||
                                       usb_pid_is("90b1") || usb_pid_is("90B1"));
                            int target = !cur;
                            if (g_usb_net_pending >= 0 && now < g_usb_net_until) {
                                need_render = 1;
                                goto action_done;
                            }
                            if (!target) {
                                snprintf(cmd, sizeof cmd,
                                    "(rm -f /tmp/u60-usbnet-switching; "
                                    "SER=$(cat /sys/kernel/config/usb_gadget/g1/strings/0x409/serialnumber 2>/dev/null); "
                                    "sh /sbin/usb/compositions/usb_switch 0x19d2 0x1225 mass_storage \"$SER\") >/dev/null 2>&1 &");
                                g_usb_net = 0;
                                g_usb_net_pending = 0;
                                g_usb_net_until = now + 20000;
                                usb_net_watchdog_stop();
                                system(cmd);
                            } else {
                                int want_source = g_typec_pending >= 0 ? g_typec_pending : (g_typec_source == 1);
                                g_usb_net = 1;
                                g_typec_source = want_source;
                                g_usb_net_pending = 1;
                                g_typec_pending = want_source;
                                g_usb_net_until = now + 20000;
                                g_typec_until = now + 20000;
                                system("touch /tmp/u60-usbnet-switching");
                                usb_net_watchdog_start();
                                if (want_source) usb_net_apply_source_async();
                                else             usb_net_apply_sink_async();
                            }
                            need_render = 1;
                        }
                        else if (!strcmp(a, "bright")) {    /* tap position on the bar = level */
                            int bx, by, bw, bh;
                            if (html_view_rect("#bright-bar", &bx, &by, &bw, &bh) && bw > 0) {
                                int frac = (x - bx) * 100 / bw;
                                if (frac < 3) frac = 3; if (frac > 100) frac = 100;
                                int bmax = backlight_max(); if (bmax <= 0) bmax = 255;
                                if (g_auto_bright) { g_auto_bright = 0; als_close(); }
                                backlight_set(frac * bmax / 100);
                                save_settings();   /* persist brightness */
                            }
                            need_render = 1;
                        }
                        else if (!strcmp(a, "autobright") && als_supported()) {
                            g_auto_bright = !g_auto_bright;
                            save_settings();
                            als_sync();
                            snprintf(g_toast, sizeof g_toast, g_auto_bright ? "已开启自动亮度" : "已关闭自动亮度");
                            g_toast_until = now + 1400;
                            need_render = 1;
                        }
                        else if (!strncmp(a, "autooff:", 8)) {   /* preset select */
                            g_autooff_ms = atoi(a + 8); last_act = now; save_settings(); need_render = 1;
                        }
                        else if (!strncmp(a, "refreshms:", 10)) {   /* preset select */
                            g_refresh_ms = normalize_refresh_ms(atoi(a + 10));
                            (void)datad_set_refresh_ms(g_refresh_ms);
                            if (g_refresh_ms > 0) {
                                if (data_backend_commit_latest()) need_render = 1;
                                state_pending = 0;
                            }
                            last_data = 0;
                            save_settings();
                            need_render = 1;
                        }
                        else if (!strcmp(a, "stpage")) {
                            if (subpage_open("speedtest.html")) {
                                menu = 0;
                                g_modal = 0;
                                g_sms_open = -1;
                                g_st_home_open = 0;
                            } else {
                                int pi = speedtest_page_index();
                                if (pi >= 0) {
                                    subpage_close();
                                    g_cur = pi;
                                    g_scroll = 0;
                                    menu = 0;
                                }
                            }
                            last_act = now;
                            need_render = 1;
                        }
                        else if (!strcmp(a, "sttoggle")) {
                            if (speedtest_binary_ready())
                                g_st_home_open = !g_st_home_open;
                            else
                                g_st_home_open = 0;
                            subpage_close();
                            g_cur = 0;
                            g_scroll = 0;
                            menu = 0;
                            last_act = now;
                            need_render = 1;
                        }
                        else if (!strcmp(a, "stclose")) {
                            g_st_home_open = 0;
                            subpage_close();
                            g_cur = 0;
                            g_scroll = 0;
                            menu = 0;
                            last_act = now;
                            need_render = 1;
                        }
                        else if (!strcmp(a, "ststart")) {
                            speedtest_start();
                            last_act = now;
                            need_render = 1;
                        }
                        else if (!strcmp(a, "ststop")) {
                            speedtest_stop();
                            last_act = now;
                            need_render = 1;
                        }
                        else if (speedtest_page_act(a, now)) {     /* stnodes, stnode:<n>, streload, sthist, stabout */
                            invalidate_render_html_cache();
                            last_act = now;
                            need_render = 1;
                        }
                        else if (speedtest_option_act(a, now)) {   /* stsrc: stdir: stdur: stmulti: (locked while running) */
                            last_act = now;
                            need_render = 1;
                        }
                        else if (!strcmp(a, "locktoggle")) {   /* on->off clears PIN; off->on opens setup pad */
                            if (lock_enabled()) clear_pin();
                            else                enter_lock(1);
                            need_render = 1;
                        }
                        else if (!strncmp(a, "net:", 4)) {   /* segmented control tap fallback */
#ifdef DEVUI_PLAIN_OPENWRT
                            netmode_pick(a + 4, now);
                            need_render = 1;
#else
                            net_mode_apply(a + 4);
                            snprintf(g_net_pending, sizeof g_net_pending, "%s", a + 4);
                            snprintf(g_toast, sizeof g_toast, "网络模式已切换"); g_toast_until = now + 1600;
#endif
                        }
                        else if (!strncmp(a, "openmodal:", 10)) {   /* open band-lock dialog */
                            g_modal = modal_for(a + 10);
                            need_render = 1;
                        }
                        else if (!strncmp(a, "sms:", 4)) {   /* open SMS detail + mark read */
                            const char *id_txt = a + 4;
                            char *endp = NULL;
                            long sid = strtol(id_txt, &endp, 10);
                            static devui_data_t sd;
                            g_sms_open = -1;
                            g_sms_scroll = g_sms_scroll_max = 0;
                            g_sms_view_x = g_sms_view_y = g_sms_view_w = g_sms_view_h = 0;
                            g_sms_num[0] = g_sms_date[0] = g_sms_text[0] = 0;
                            need_render = 1;
                            if (id_txt != endp && endp && *endp == '\0' && data_refresh(&sd)) {
                                if (sid > 0) {
                                    for (int i = 0; i < sd.sms_n; i++) {
                                        if (sd.sms[i].id != sid) continue;
                                        snprintf(g_sms_num,  sizeof g_sms_num,  "%s", sd.sms[i].num);
                                        snprintf(g_sms_date, sizeof g_sms_date, "%s", sd.sms[i].date);
                                        snprintf(g_sms_text, sizeof g_sms_text, "%s", sd.sms[i].text);
                                        g_sms_open = sid;
#ifdef DEVUI_PLAIN_OPENWRT
                                        g_sms_del_armed = -1;
#endif
                                        if (sd.sms[i].unread && sd.sms[i].id > 0) {
#ifdef DEVUI_PLAIN_OPENWRT
                                            sms_mark_local_read(sd.sms[i].id, now);
#endif
                                            char cmd[128], params[64];
                                            snprintf(cmd, sizeof cmd,
                                                "ubus call zwrt_wms zwrt_wms_modify_tag '{\"id\":\"%ld;\",\"tag\":0}' >/dev/null 2>&1",
                                                sd.sms[i].id);
                                            snprintf(params, sizeof params,
                                                     "{\"ids\":\"%ld;\",\"tag\":0}", sd.sms[i].id);
                                            datad_control_async("sms.mark_read", params, cmd);
                                        }
                                        need_render = 1;
                                        break;
                                    }
                                }
                            }
                        }
                        else if (!strcmp(a, "cellunlock")) {   /* every cell lock the modem holds */
                            if (!g_cl_pending) {
                                datad_control_async("cell.unlock", "{\"rat\":\"all\"}", NULL);
                                g_cl_pending = 1;
                                g_cl_until = now + 20000;
                            }
                            need_render = 1;
                        }
                        else if (!strcmp(a, "resetband")) {
#ifdef DEVUI_PLAIN_OPENWRT
                            datad_control_async("band.reset", "{}", NULL);   /* the modem service's own */
#else
                            /* no datad action resets bands and cells in one vendor call */
                            datad_ubus_call_async("zte_nwinfo_api", "nwinfo_reset_band_cell_setting", NULL,
                                                  "ubus call zte_nwinfo_api nwinfo_reset_band_cell_setting '{}' >/dev/null 2>&1");
#endif
                            snprintf(g_toast, sizeof g_toast, "锁频已恢复默认"); g_toast_until = now + 1600;
                            need_render = 1;   /* selection re-syncs from the live lock automatically */
                        }
                    }
                }
action_done:
                if (!replay_release)
                    touch_input_drop_replayed_release(&touch, release_was_tap);
                last_motion_frame = 0;
                if (g_pull.active) { g_pull.active = 0; need_render = 1; }
                dragging = 0; drag_dir = 0; scroll_dir = 0; sliding = 0; segging = 0; armed = 0; g_segdrag = 0; edge_pull = 0; back_pull = 0;
                scroll_track_valid = 0;
            }
        }
        prev_press = pressed;
#ifdef DEVUI_PLAIN_OPENWRT
        factory_tick(backlight_is_on() && !g_lock_state && !menu && !modal_visible() && !sms_dialog_visible() &&
                     !(ext_ok && devui_ext_active(&ext)) && !strcmp(g_subpage, "factory.html"), now, &need_render);
        wifi_qr_tick();
        if (netmode_expired(now)) {
            snprintf(g_toast, sizeof g_toast, "切换未生效"); g_toast_until = now + 2000;
            need_render = 1;
        }
        if (g_wf_peek_until && (int32_t)(now - g_wf_peek_until) >= 0) {
            g_wf_peek_until = 0;
            if (!strcmp(g_subpage, "wifiedit.html")) need_render = 1;
        }
#endif

        /* when the lock pad first appears, drop taps that were queued before it
         * (e.g. the toggle tap that opened it) so they don't phantom-press keys */
        if (g_lock_state != prev_lock) touch_input_clear_taps(&touch);
        prev_lock = g_lock_state;

        /* dismiss the toast after its timeout */
        if (g_toast[0] && now >= g_toast_until) { g_toast[0] = 0; need_render = 1; }

        /* no second tap came (while a finger is down the page stays as it is) */
        if (!dragging && !scroll_inertia && arm_tick(now)) need_render = 1;

        /* power-menu armed state auto-reverts if the second tap doesn't come */
        if (g_pwr_confirm && now >= g_pwr_until) { g_pwr_confirm = 0; if (menu) need_render = 1; }

        /* auto screen-off after the configured idle timeout (locks if enabled) */
        if (g_autooff_ms > 0 && backlight_is_on() && now - last_act >= (uint32_t)g_autooff_ms) {
            screen_off(&disp);
            if (ext_ok) devui_ext_deactivate(&ext);
            menu = 0;
            enter_lock(0);
        }
        /* never sleeping: still lock after a minute untouched */
        if (g_autooff_ms == 0 && !g_lock_state && backlight_is_on() &&
            now - last_act >= LOCK_IDLE_MS) {
            if (ext_ok) devui_ext_deactivate(&ext);
            menu = 0;
            enter_lock(0);
            need_render = 1;
        }

        /* periodic clock/state check (not mid-drag). refresh=0 pauses promotion of
         * live backend updates, but the minute clock still ticks once per second. */
        {
            uint32_t poll_ms = g_refresh_ms > 0 ? (uint32_t)g_refresh_ms : 1000;
            /* not right after a touch either: a refresh renders the whole page,
             * which would hold up the next swipe of a quick run */
            if (!dragging && !scroll_inertia && now - last_data >= poll_ms && now - last_act >= TOUCH_QUIET_MS) {
                time_t now_t = time(NULL);
                int state_changed = 0;
                int clock_changed = 0;
                int state_render = 0;
                int cur_min = (int)(now_t / 60);
                if (cur_min != g_last_clock_min) {
                    g_last_clock_min = cur_min;
                    clock_changed = 1;
                    need_render = 1;   /* update HH:MM and any minute-level derived tokens */
                }

                if (g_refresh_ms > 0 && state_pending && data_backend_commit_latest()) {
                    state_changed = 1;
                    state_render = 1;
                    state_pending = 0;
                }
                if (g_refresh_ms > 0 && signal_live_enabled() && path_is_signal_page(CUR_PATH))
                    state_render = 1;
                if (state_render) need_render = 1;
                if (ext_ok && devui_ext_active(&ext) && !g_lock_state &&
                    (clock_changed || (g_refresh_ms > 0 && state_changed)))
                    refresh_status_cache();
                last_data = now;
            }
        }

        /* reconcile page-2 WiFi switch states from uci/iw on a slow throttle */
        if (g_aux_started) {
            aux_apply();
            if (season_changed()) need_render = 1;
            if (backlight_is_on() != g_aux_awake) aux_set_awake(backlight_is_on());
        }
        if (!g_charge_boot && data_backend_generation() != datad_generation) {
            /* new datad connection (first contact or a restarted datad) */
            datad_generation = data_backend_generation();
            g_modem_api = -1;
            g_modem_api_probe_at = 0;
            (void)datad_set_refresh_ms(g_refresh_ms);
            (void)datad_set_signal_read(g_sig_read);
            (void)datad_set_signal_parse(g_sig_parse);
        }

        if (!g_charge_boot && backlight_is_on() && now - g_pages_scan_at >= 1000) {
            g_pages_scan_at = now;
            if (device_update(data_model_tag())) {
                apply_panel_rotation(&disp, &touch);
                rescan_pages_keep_current();
                invalidate_render_html_cache();
                need_render = 1;
            }
            if (rescan_pages_if_changed()) need_render = 1;
            if (wallpaper_poll()) {
                invalidate_render_html_cache();
                need_render = 1;
            }
            als_sync();                       /* picks up a late model detection too */
        }
        if (backlight_is_on()) als_poll(now);

        int st_poll_ms = (g_st_state == ST_STATE_RUNNING || g_st_home_open || g_st_nodes_state == ST_NODES_BUSY) ? 300 : 900;
        if (!dragging && !scroll_inertia && (backlight_is_on() || g_st_state == ST_STATE_RUNNING) &&
            now - g_st_poll_at >= (uint32_t)st_poll_ms) {
            int st_changed = speedtest_poll(now);
            if (!g_lock_state && (path_is_speedtest(CUR_PATH) || g_st_home_open) && (st_changed || speedtest_moving()))
                need_render = 1;
        }

        {
            int season_awake = backlight_is_on() && !g_panel_asleep && backlight_get() > 0 && !g_charge_boot &&
                               g_render_html_cache_len > 0 && !pressed && !dragging && !scroll_inertia &&
                               !sliding && !segging && !edge_pull && !back_pull && !g_pull.active &&
                               !g_live_run && !menu && !modal_visible() && !sms_dialog_visible() &&
                               !(ext_ok && devui_ext_active(&ext)) && !g_st_home_open &&
                               g_lock_state <= 1 && now - last_act >= TOUCH_QUIET_MS;
            if (season_anim_tick(now, season_awake)) need_render = 1;
        }
        if (need_render && backlight_is_on()) {
            selfcheck_stage("render");
            if (ext_ok && devui_ext_active(&ext) && !g_lock_state)
                render_ext_view(&disp, &ext);
            else
                render(&disp, CUR_PATH);
            arm_shown(millis());
        }
        /* the live wallpaper plays on the lock screen (and the home page) left alone */
        int live_ok = g_wp_live && html_view_live_frames() > 0 && backlight_is_on() && !pressed &&
                      !dragging && !scroll_inertia && !sliding && !segging && !edge_pull && !back_pull &&
                      !g_pull.active && now - last_act >= TOUCH_QUIET_MS && !(ext_ok && devui_ext_active(&ext)) &&
                      !menu && !modal_visible() && !sms_dialog_visible() && !g_scroll &&
                      (g_lock_state == 1 || (g_wp_live == 2 && !g_lock_state && !g_subpage[0] && g_cur == 0));
        selfcheck_stage("live");
        if (!live_ok) live_stop();
        else if (!g_live_run) live_begin(&disp);
        selfcheck_stage("idle");

        was_on = backlight_is_on();   /* track for next frame's wake-touch discard */
        if (!animating && (scroll_inertia || (pressed && dragging))) {
            usleep(MOTION_SLEEP_US);   /* mid-motion: back soon for the next frame, no waiting on the send */
        } else if (!animating && g_live_run) {
            usleep(IDLE_SLEEP_ON_US);   /* live_main sends the frames */
        } else if (!animating) {
            tx_wait();   /* nothing writes the fb mid-send */
            if (backlight_is_on()) usleep(IDLE_SLEEP_ON_US);
            else dark_wait(&key, ext_ok ? ext.srv_fd : -1, g_st_state == ST_STATE_RUNNING ? 900 : 5000);
        }
    }

    if (ext_ok) devui_ext_close(&ext);
    if (g_als_want == 1) datad_control("ambient_light.set", "{\"enabled\":false}", NULL, 0, 2000);
    signal_async_stop();
    data_backend_close();
    drm_disp_close(&disp);
    return 0;
}
