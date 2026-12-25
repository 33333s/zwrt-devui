/*
 * data_ubus.c - device state for plain OpenWrt, read over ubus and UCI.
 *
 * The alternative to data.c (the zwrt-datad HTTP/SSE client) for systems that
 * run neither the vendor daemons nor datad, such as the native OpenWrt of the
 * U60 Pro.  Build with scripts/build.sh BACKEND=ubus; the interface (data.h)
 * is the same, so the UI code does not know which one it has.
 *
 * What OpenWrt itself knows is read from its standard objects:
 *   system board / info          model, release, uptime, memory
 *   network.interface dump       the uplink (default route) and the LAN address
 *   network.device status        byte counters of the uplink
 *   network.wireless status      radios, the main access point, its key
 *   iwinfo assoclist             Wi-Fi stations
 *   uci dhcp.lan.*               the DHCP pool
 *   system reboot                restart
 *   network.wireless up / down   Wi-Fi switches
 *   u60pro.wifi status / set / radio   the device's own wireless service (the
 *                                QCA hostapd, which netifd cannot run): when it
 *                                answers, Wi-Fi is read and switched there
 *                                instead of network.wireless
 * and what it has no interface for from the device's own objects:
 *   u60pro.hw status             battery, charger, charging policy, temperatures
 *   u60pro.cell status           the cellular link (optional: without it the
 *                                uplink interface is shown instead)
 *   uci u60pro.screen.*          backlight and screen-off time (shared with LuCI)
 *
 * A sampler thread makes the calls once per interval through the ubus and uci
 * command line tools (DEVUI_UBUS / DEVUI_UCI name other programs, which is how
 * the tests run it), so nothing here links against libubus.
 *
 * SPDX-License-Identifier: MIT
 */
#include "data.h"
#include "psy_path.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef DEVUI_UBUS_MODEL_TAG
#define DEVUI_UBUS_MODEL_TAG "MU5250"
#endif

/* The model: MU5252 (TOPFLOW) when the image says so in /etc/u60pro-model (the
 * TOPFLOW build writes it), the build's default otherwise.  It selects the
 * pages (NN-name.mu5252.html) and the TOPFLOW data below. */
static const char *ubus_model_tag(void)
{
    static char tag[16];
    if (!tag[0]) {
        char line[32] = "";
        const char *mf = getenv("DEVUI_MODEL_FILE");   /* tests */
        FILE *f = fopen(mf && mf[0] ? mf : "/etc/u60pro-model", "r");
        if (f) {
            if (fgets(line, sizeof line, f)) line[strcspn(line, "\r\n")] = 0;
            fclose(f);
        }
        snprintf(tag, sizeof tag, "%s", !strcmp(line, "MU5252") ? "MU5252" : DEVUI_UBUS_MODEL_TAG);
    }
    return tag;
}
#ifndef DEVUI_UBUS_INTERVAL_MS
#define DEVUI_UBUS_INTERVAL_MS 1000
#endif
#ifndef DEVUI_UBUS_TIMEOUT_MS
#define DEVUI_UBUS_TIMEOUT_MS 2500
#endif
#define HW "u60pro.hw"
#define CELL "u60pro.cell"
#define OWNWIFI "u60pro.wifi"
#define REPLY_MAX 262144   /* the modem service lists up to 50 messages */

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static devui_data_t g_live, g_current;
static int g_live_valid, g_current_valid, g_started;
static unsigned long long g_version, g_seen_version, g_committed_version;
static volatile int g_interval_ms = DEVUI_UBUS_INTERVAL_MS;
static volatile int g_stop;
/* how often Wi-Fi is asked (DEVUI_UBUS_WIFI_MS), and until when every round after a switch */
#ifndef DEVUI_UBUS_WIFI_INTERVAL_MS
#define DEVUI_UBUS_WIFI_INTERVAL_MS 2000
#endif
#define DEVUI_UBUS_WIFI_INTERVAL_TF_MS 5000   /* TOPFLOW */
static int g_wifi_ms = DEVUI_UBUS_WIFI_INTERVAL_MS;
static volatile uint32_t g_wifi_fast_until;
static pthread_t g_thread;
/* u60pro.screen as last read: brightness in per cent and the screen-off time in seconds, -1 while unknown */
static int g_scr_brightness = -1, g_scr_timeout = -1;
/* the screen (data_backend_set_awake): while it is dark the sampler waits - nothing needs the data then, the screen
 * lights up for the power key, the wake file or an outside view and never because of the data - and when it lights
 * up again it takes a sample at once */
static pthread_mutex_t g_wake_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_wake_cv = PTHREAD_COND_INITIALIZER;
static int g_asleep;
static volatile int g_wake_kick;
/* TOPFLOW: the ambient light sensor is on (the screen's auto brightness while it is lit): the sampler does not wait
 * longer than ALS_MAX_WAIT_MS then, whatever the refresh setting, since the backlight follows the sampled lux */
#define ALS_MAX_WAIT_MS 1000
static volatile int g_als_on;
/* bumped (under g_lock) whenever the screen switches the sensor: a sample round that began before the switch has read
 * the sensor's old state and does not put it back */
static unsigned g_als_gen;
/* the firmware updater: asked every OTA_MS, every OTA_FAST_MS while it downloads, installs or restarts, and for a
 * while after an update action */
#define OTA_MS 60000
#define OTA_FAST_MS 5000
#define OTA_FAILS_CLEAR 3   /* answers missed in a row before what it said last is dropped */
static volatile uint32_t g_ota_fast_until;

static uint32_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/* ------------------------------------------------------------------ JSON: the members of one object or array level
 * json.c finds a key anywhere below; replies such as network.interface dump
 * repeat the same keys at several depths, so these look at one level only. */
static const char *skip_ws(const char *p)
{
    while (*p && isspace((unsigned char)*p)) p++;
    return p;
}

/* the end of the value at p (one past it), or NULL when it is cut short */
static const char *value_end(const char *p)
{
    p = skip_ws(p);
    if (*p == '"') {
        for (p++; *p; p++) {
            if (*p == '\\' && p[1]) p++;
            else if (*p == '"') return p + 1;
        }
        return NULL;
    }
    if (*p == '{' || *p == '[') {
        int depth = 0;
        for (; *p; p++) {
            if (*p == '"') {
                const char *e = value_end(p);
                if (!e) return NULL;
                p = e - 1;
            } else if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') {
                if (--depth == 0) return p + 1;
            }
        }
        return NULL;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) p++;
    return p;
}

/* the value of `key` among the direct members of the object at obj, or NULL */
static const char *jfind(const char *obj, const char *key)
{
    size_t kl = strlen(key);
    const char *p;
    if (!obj) return NULL;
    p = skip_ws(obj);
    if (*p != '{') return NULL;
    p++;
    for (;;) {
        const char *ke, *v, *ve;
        p = skip_ws(p);
        if (*p != '"') return NULL;
        ke = value_end(p);
        if (!ke) return NULL;
        v = skip_ws(ke);
        if (*v != ':') return NULL;
        v = skip_ws(v + 1);
        if ((size_t)(ke - p) == kl + 2 && !memcmp(p + 1, key, kl)) return v;
        ve = value_end(v);
        if (!ve) return NULL;
        p = skip_ws(ve);
        if (*p != ',') return NULL;
        p++;
    }
}

/* a path of keys ("battery", "capacity", NULL) from obj down */
static const char *jpath(const char *obj, ...)
{
    va_list ap;
    const char *k;
    va_start(ap, obj);
    while (obj && (k = va_arg(ap, const char *)) != NULL) obj = jfind(obj, k);
    va_end(ap);
    return obj;
}

/* four hex digits at p (a \u escape) */
static int hex4ok(const char *p)
{
    for (int i = 0; i < 4; i++)
        if (!isxdigit((unsigned char)p[i])) return 0;
    return 1;
}

static unsigned hex4(const char *p)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        unsigned char c = (unsigned char)p[i];
        v = v * 16 + (unsigned)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
    }
    return v;
}

static int jstr(const char *v, char *dst, size_t n)
{
    size_t o = 0;
    if (n) dst[0] = 0;
    if (!v || !n) return 0;
    v = skip_ws(v);
    if (*v != '"') {
        const char *e = value_end(v);
        if (!e || !strncmp(v, "null", 4)) return 0;
        while (v < e && o + 1 < n) dst[o++] = *v++;
        dst[o] = 0;
        return o > 0;
    }
    for (v++; *v && *v != '"' && o + 1 < n; v++) {
        if (*v == '\\' && v[1]) {
            v++;
            /* every JSON escape: \" \\ \/ as the character, \b \f \n \r \t as control characters (a message's
             * CR LF line ends come as \r\n: a bare 'r' on the page otherwise), \uXXXX as UTF-8 with surrogate
             * pairs joined (an emoji); a lone surrogate or \u0000 becomes U+FFFD */
            if (*v == 'n') dst[o++] = '\n';
            else if (*v == 't') dst[o++] = '\t';
            else if (*v == 'r') dst[o++] = '\r';
            else if (*v == 'b') dst[o++] = '\b';
            else if (*v == 'f') dst[o++] = '\f';
            else if (*v == 'u' && hex4ok(v + 1)) {
                unsigned cp = hex4(v + 1);
                v += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && v[1] == '\\' && v[2] == 'u' && hex4ok(v + 3) &&
                    hex4(v + 3) >= 0xDC00 && hex4(v + 3) <= 0xDFFF) {
                    cp = 0x10000u + ((cp - 0xD800u) << 10) + (hex4(v + 3) - 0xDC00u);
                    v += 6;
                } else if ((cp >= 0xD800 && cp <= 0xDFFF) || cp == 0)
                    cp = 0xFFFD;
                if (cp < 0x80) dst[o++] = (char)cp;
                else if (cp < 0x800) {
                    if (o + 2 >= n) break;
                    dst[o++] = (char)(0xC0 | (cp >> 6));
                    dst[o++] = (char)(0x80 | (cp & 0x3F));
                } else if (cp < 0x10000) {
                    if (o + 3 >= n) break;
                    dst[o++] = (char)(0xE0 | (cp >> 12));
                    dst[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                    dst[o++] = (char)(0x80 | (cp & 0x3F));
                } else {
                    if (o + 4 >= n) break;
                    dst[o++] = (char)(0xF0 | (cp >> 18));
                    dst[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
                    dst[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                    dst[o++] = (char)(0x80 | (cp & 0x3F));
                }
            } else dst[o++] = *v;
        } else dst[o++] = *v;
    }
    dst[o] = 0;
    return 1;
}

static int jnum(const char *v, double *out)
{
    char *end;
    double d;
    if (!v) return 0;
    v = skip_ws(v);
    if (*v == '"') v++;
    d = strtod(v, &end);
    if (end == v) return 0;
    *out = d;
    return 1;
}
static long jlong(const char *v, long def)
{
    double d;
    return jnum(v, &d) ? (long)(d < 0 ? d - 0.5 : d + 0.5) : def;
}
static int jbool(const char *v, int def)
{
    if (!v) return def;
    v = skip_ws(v);
    if (!strncmp(v, "true", 4) || *v == '1') return 1;
    if (!strncmp(v, "false", 5) || *v == '0') return 0;
    return def;
}

/* walk an array or the members of an object: *pp starts at the '[' or '{' and
 * moves on; for an object *key gets the member name (in keybuf).  Returns the
 * element, or NULL at the end. */
static const char *jnext(const char **pp, char *keybuf, size_t kn)
{
    const char *p = skip_ws(*pp), *v, *e;
    if (*p == '[' || *p == '{' || *p == ',') p = skip_ws(p + 1);
    if (!*p || *p == ']' || *p == '}') return NULL;
    v = p;
    if (keybuf) {
        const char *ke = value_end(p);
        if (*p != '"' || !ke) return NULL;
        jstr(p, keybuf, kn);
        v = skip_ws(ke);
        if (*v != ':') return NULL;
        v = skip_ws(v + 1);
    }
    e = value_end(v);
    if (!e) return NULL;
    *pp = skip_ws(e);
    return v;
}

/* str as a JSON string body (no quotes) */
static void jesc(const char *s, char *dst, size_t n)
{
    size_t o = 0;
    for (; *s && o + 7 < n; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { dst[o++] = '\\'; dst[o++] = (char)c; }
        else if (c < 0x20) o += (size_t)snprintf(dst + o, n - o, "\\u%04x", c);
        else dst[o++] = (char)c;
    }
    dst[o] = 0;
}

/* ------------------------------------------------------------------ running ubus and uci */
/* argv's standard output into out; returns the exit status, or -1 (not started, timed out) */
static int run_capture(char *const argv[], char *out, size_t cap, int timeout_ms)
{
    int fds[2], status = -1;
    size_t len = 0;
    pid_t pid;
    uint32_t t0 = mono_ms();

    if (out && cap) out[0] = 0;
    if (pipe(fds) < 0) return -1;
    pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); return -1; }
    if (pid == 0) {
        int nul = open("/dev/null", O_RDWR);
        dup2(fds[1], 1);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 2); }
        close(fds[0]); close(fds[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
    for (;;) {
        struct pollfd pfd = { fds[0], POLLIN, 0 };
        int left = timeout_ms - (int)(mono_ms() - t0), r;
        char tmp[4096];
        ssize_t n;
        if (left <= 0) break;
        r = poll(&pfd, 1, left);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        n = read(fds[0], tmp, sizeof tmp);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { left = -1; status = 0; break; }
        if (out && cap) {
            size_t take = (size_t)n < cap - 1 - len ? (size_t)n : cap - 1 - len;
            memcpy(out + len, tmp, take);
            len += take;
            out[len] = 0;
        }
    }
    close(fds[0]);
    if (status != 0) {   /* timed out: do not leave it behind */
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
        return -1;
    }
    if (waitpid(pid, &status, 0) < 0 || !WIFEXITED(status)) return -1;
    return WEXITSTATUS(status);
}

static const char *ubus_bin(void)
{
    const char *e = getenv("DEVUI_UBUS");
    return e && e[0] ? e : "ubus";
}
static const char *uci_bin(void)
{
    const char *e = getenv("DEVUI_UCI");
    return e && e[0] ? e : "uci";
}

/* ubus call obj method args: 1 when the call succeeded (the reply, JSON, is in out) */
/* a call that may take its time (the modem sending a message, the SIM checking a PIN): up to secs seconds */
static int ubus_call_wait(const char *obj, const char *method, const char *args, char *out, size_t cap, int secs)
{
    char *argv[9], t[8];
    int n = 0;
    snprintf(t, sizeof t, "%d", secs);
    argv[n++] = (char *)ubus_bin();
    argv[n++] = "-S";
    argv[n++] = "-t";
    argv[n++] = t;
    argv[n++] = "call";
    argv[n++] = (char *)obj;
    argv[n++] = (char *)method;
    if (args) argv[n++] = (char *)args;
    argv[n] = NULL;
    return run_capture(argv, out, cap, secs > 2 ? secs * 1000 + 500 : DEVUI_UBUS_TIMEOUT_MS) == 0;
}

static int ubus_call(const char *obj, const char *method, const char *args, char *out, size_t cap)
{
    return ubus_call_wait(obj, method, args, out, cap, 2);
}

static int uci_get(const char *key, char *out, size_t cap)
{
    char *argv[] = { (char *)uci_bin(), "-q", "get", (char *)key, NULL };
    size_t l;
    if (run_capture(argv, out, cap, DEVUI_UBUS_TIMEOUT_MS) != 0) { if (cap) out[0] = 0; return 0; }
    l = strlen(out);
    while (l && (out[l - 1] == '\n' || out[l - 1] == '\r')) out[--l] = 0;
    return l > 0;
}

static int uci_set(const char *key, const char *value)
{
    char kv[256];
    char *argv[] = { (char *)uci_bin(), "-q", "set", kv, NULL };
    snprintf(kv, sizeof kv, "%s=%s", key, value);
    return run_capture(argv, NULL, 0, DEVUI_UBUS_TIMEOUT_MS) == 0;
}

static int uci_commit(const char *config)
{
    char *argv[] = { (char *)uci_bin(), "-q", "commit", (char *)config, NULL };
    return run_capture(argv, NULL, 0, DEVUI_UBUS_TIMEOUT_MS) == 0;
}

/* "3g,4g,sa,nsa" or a JSON list of them -> DEVUI_RAT_* */
static int rats_mask(const char *p)
{
    static const struct { const char *n; int bit; } k[] = {
        { "3g", DEVUI_RAT_3G }, { "4g", DEVUI_RAT_4G }, { "sa", DEVUI_RAT_SA }, { "nsa", DEVUI_RAT_NSA } };
    int m = 0;
    while (*p) {
        size_t l = strspn(p, "0123456789abcdefghijklmnopqrstuvwxyz");
        if (!l) { p++; continue; }
        for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
            if (strlen(k[i].n) == l && !strncmp(p, k[i].n, l)) m |= k[i].bit;
        p += l;
    }
    return m;
}

/* ------------------------------------------------------------------ one sample */
struct sampler {
    char buf[REPLY_MAX], buf2[REPLY_MAX];
    /* fetched once or rarely */
    char model[64], fw[80], kernel[80], build[80];
    int have_board, have_build;
    /* the updater as last asked, when, and how many times in a row it did not answer */
    char ota_state[16], ota_new[48], ota_pending[32];
    uint32_t ota_t;
    int ota_have, ota_fails, ota_wipe, ota_rolled_back;
    /* the USB service as last asked */
    int usb_have, usb_busy, usb_uplink, usb_uplink_up;
    char usb_mode[8], usb_host[12], usb_dir[4], usb_uplink_ip[48];
    char dhcp_start[8], dhcp_limit[8], dhcp_leasetime[12];
    unsigned round;
    /* rates */
    char rate_dev[32];
    long long rate_rx, rate_tx;
    uint32_t rate_t;
    int rate_valid;
    /* TOPFLOW: per-modem rates by netdev (modem_rate) */
    struct { char dev[20]; long long rx, tx; uint32_t t; } mrate[DEVUI_MODEM_MAX];
    int mrate_valid;
    /* Wi-Fi as last asked (see sample_wifi) */
    int wifi_have, wifi_enabled, wifi_stations, wifi_guests, wifi_nfc, wifi_nfc_present;
    uint32_t wifi_t;
    char wifi_ssid[sizeof ((devui_data_t *)0)->wifi_ssid], wifi_key[sizeof ((devui_data_t *)0)->wifi_key],
         wifi_enc[sizeof ((devui_data_t *)0)->wifi_enc];
    struct wifi_share wifi_share[5];
    int wifi_share_n, wifi_on;
    /* the guest network as last asked (share_guest) */
    long long guest_idx[2];
    uint32_t guest_t, guest_wait;
    int guest_on, guest_clients;
    char guest_ssid[64], guest_key[132];
    /* cpu */
    unsigned long long cpu_total, cpu_idle;
    int cpu_valid;
};

static void up_str(char *s)
{
    for (; *s; s++) *s = (char)toupper((unsigned char)*s);
}

static void sample_hw(struct sampler *s, devui_data_t *d)
{
    const char *b, *c, *g, *t;
    char st[24];
    double v;

    d->dps = -1;
    if (!ubus_call(HW, "status", NULL, s->buf, sizeof s->buf)) return;
    b = jfind(s->buf, "battery");
    c = jfind(s->buf, "charger");
    g = jfind(s->buf, "charge");
    t = jfind(s->buf, "thermal");
    if (jbool(jfind(b, "available"), 0)) {
        d->bat_percent = (int)jlong(jfind(b, "capacity"), 0);
        d->bat_temp = (int)jlong(jfind(b, "temp_c"), 0);
        d->bat_uv = jlong(jfind(b, "voltage_mv"), 0) * 1000;
        d->bat_ua = jlong(jfind(b, "current_ma"), 0) * 1000;
        jstr(jfind(b, "status"), st, sizeof st);
        /* the vendor's charge_status codes the pages expect */
        d->charging = !strcmp(st, "Charging") ? 1 : !strcmp(st, "Full") ? 4 : !strcmp(st, "Not charging") ? 3 : 2;
    }
    d->charger_connect = jbool(jfind(c, "online"), 0);
    d->chg_uv = jlong(jfind(c, "voltage_mv"), 0) * 1000;
    d->chg_ua = jlong(jfind(c, "current_ma"), 0) * 1000;
    if (jbool(jfind(g, "policy_available"), 0)) {
        jstr(jfind(g, "mode"), st, sizeof st);
        d->dps = !strcmp(st, "bypass") || jbool(jfind(g, "paused"), 0);
    }
    if (jnum(jfind(t, "soc_c"), &v)) d->cpu_temp = (long)(v + 0.5);
    /* the Wi-Fi idle sleep (power.wifi_sleep.state: off, awake, entering, asleep, waking); a service without it: 0 */
    if (jstr(jpath(s->buf, "power", "wifi_sleep", "state", NULL), st, sizeof st)) d->wifi_waking = !strcmp(st, "waking");
    {
        const char *p = jfind(s->buf, "powerbank");
        d->usb_pb_present = jbool(jfind(p, "available"), 0);
        d->usb_pb_on = d->usb_pb_present && jbool(jfind(p, "enabled"), 0);
        d->usb_pb_blocked = d->usb_pb_present && !d->usb_pb_on && jbool(jfind(p, "blocked"), 0);
        d->usb_pb_busy = d->usb_pb_present && jbool(jfind(p, "busy"), 0);
        d->usb_pb_note[0] = 0;
        if (d->usb_pb_present && !jstr(jfind(p, "error"), d->usb_pb_note, sizeof d->usb_pb_note) && d->usb_pb_blocked)
            jstr(jfind(p, "reason"), d->usb_pb_note, sizeof d->usb_pb_note);
    }
}

/* The network function of the USB port (the device's USB service, every third round): the one in use, the kind
 * of host it is used for, and whether a switch is under way. */
static void sample_usb(struct sampler *s, devui_data_t *d)
{
    /* TOPFLOW: its image has no u60pro.usb object (the USB function is u60usb and /sbin/u60pro-usb only), so the
     * call would only fail every third round */
    if (!strcmp(ubus_model_tag(), "MU5252")) return;
    if (s->round % 3 == 0) {
        s->usb_have = 0;
        if (ubus_call("u60pro.usb", "status", NULL, s->buf, sizeof s->buf)) {
            jstr(jfind(s->buf, "mode"), s->usb_mode, sizeof s->usb_mode);
            if (!s->usb_mode[0]) jstr(jfind(s->buf, "configured"), s->usb_mode, sizeof s->usb_mode);
            jstr(jfind(s->buf, "host"), s->usb_host, sizeof s->usb_host);
            s->usb_busy = jbool(jfind(s->buf, "switching"), 0);
            s->usb_have = s->usb_mode[0] != 0;
            {
                const char *up = jfind(s->buf, "uplink");
                jstr(jfind(s->buf, "dir"), s->usb_dir, sizeof s->usb_dir);
                if (strcmp(s->usb_dir, "in") && strcmp(s->usb_dir, "out")) s->usb_dir[0] = 0;
                s->usb_uplink = up && *up == '{';
                s->usb_uplink_up = s->usb_uplink && jbool(jfind(up, "up"), 0);
                if (!s->usb_uplink || !jstr(jfind(up, "ipv4"), s->usb_uplink_ip, sizeof s->usb_uplink_ip)) s->usb_uplink_ip[0] = 0;
            }
        }
    }
    d->usbnet_present = s->usb_have;
    d->usbnet_busy = s->usb_have && s->usb_busy;
    if (s->usb_have) {
        snprintf(d->usbnet_mode, sizeof d->usbnet_mode, "%s", s->usb_mode);
        snprintf(d->usbnet_host, sizeof d->usbnet_host, "%s", s->usb_host);
        snprintf(d->usbnet_dir, sizeof d->usbnet_dir, "%s", s->usb_dir);
        d->usb_uplink = s->usb_uplink;
        d->usb_uplink_up = s->usb_uplink_up;
        snprintf(d->usb_uplink_ip, sizeof d->usb_uplink_ip, "%s", s->usb_uplink_ip);
    }
}

/* The firmware updater (see OTA_MS): its state, the update on offer and the one that waits for a restart.  An answer
 * that does not come (the call times out while the device is busy) keeps what it said last. */
static int ota_busy(const char *st)
{
    return !strcmp(st, "downloading") || !strcmp(st, "installing") || !strcmp(st, "rebooting");
}

/* How the last update went, kept across the restart: {result, from, to, reason, time} in /etc/u60pro/last-update.json
 * (DEVUI_LAST_UPDATE: another file, for tests).  1 when it failed or was taken back; no file, no answer in it or an
 * update that worked: 0, the pages as without it. */
static int last_update_failed(void)
{
    static const char *const bad[] = { "fail", "roll", "revert", "fallback", "error" };
    const char *path = getenv("DEVUI_LAST_UPDATE");
    char buf[2048], res[32];
    size_t n;
    FILE *fp = fopen(path && path[0] ? path : "/etc/u60pro/last-update.json", "r");
    if (!fp) return 0;
    n = fread(buf, 1, sizeof buf - 1, fp);
    fclose(fp);
    buf[n] = 0;
    if (!jstr(jfind(buf, "result"), res, sizeof res)) return 0;
    for (char *p = res; *p; p++) *p = (char)tolower((unsigned char)*p);
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) if (strstr(res, bad[i])) return 1;
    return 0;
}

static void sample_ota(struct sampler *s, devui_data_t *d)
{
    uint32_t now = mono_ms(), age = now - s->ota_t;
    int tf = !strcmp(ubus_model_tag(), "MU5252");
    int fast = ota_busy(s->ota_state) || (int32_t)(g_ota_fast_until - now) > 0;
    if (!s->ota_have || age >= (uint32_t)(fast ? OTA_FAST_MS : OTA_MS)) {
        s->ota_t = now;
        s->ota_have = 1;
        s->ota_rolled_back = last_update_failed();
        if (tf && ubus_call("topflow", "ota_status", NULL, s->buf, sizeof s->buf)) {
            /* TOPFLOW's own A/B updates (tf-ota status): state while one runs, else on offer / an error / idle;
             * nothing waits for a restart (an update restarts into the other slot at once and commits itself) */
            char st[16] = "", err[8] = "";
            s->ota_state[0] = s->ota_new[0] = s->ota_pending[0] = 0;
            s->ota_fails = 0;
            jstr(jfind(s->buf, "state"), st, sizeof st);
            jstr(jfind(s->buf, "error"), err, sizeof err);
            if (ota_busy(st)) snprintf(s->ota_state, sizeof s->ota_state, "%s", st);
            else if (jbool(jfind(s->buf, "available"), 0)) {
                snprintf(s->ota_state, sizeof s->ota_state, "available");
                jstr(jpath(s->buf, "latest", "tag", NULL), s->ota_new, sizeof s->ota_new);
            } else snprintf(s->ota_state, sizeof s->ota_state, "%s", err[0] ? "error" : "idle");
        } else if (tf) {
            if (++s->ota_fails >= OTA_FAILS_CLEAR) s->ota_state[0] = s->ota_new[0] = s->ota_pending[0] = 0;
        } else if (ubus_call("u60pro.ota", "status", NULL, s->buf, sizeof s->buf)) {
            const char *av = jfind(s->buf, "available");
            s->ota_state[0] = s->ota_new[0] = s->ota_pending[0] = 0;
            s->ota_fails = 0;
            s->ota_wipe = 0;
            jstr(jfind(s->buf, "state"), s->ota_state, sizeof s->ota_state);
            jstr(jfind(s->buf, "pending_reboot"), s->ota_pending, sizeof s->ota_pending);
            if (av) {
                jstr(jfind(av, "version"), s->ota_new, sizeof s->ota_new);
                if (!s->ota_new[0]) jstr(jfind(av, "build"), s->ota_new, sizeof s->ota_new);
                s->ota_wipe = jbool(jfind(av, "wipe_config"), 0);
            }
        } else if (++s->ota_fails >= OTA_FAILS_CLEAR) {
            s->ota_state[0] = s->ota_new[0] = s->ota_pending[0] = 0;   /* no updater (any more) */
            s->ota_wipe = 0;
        }
    }
    d->ota_wipe = s->ota_wipe;
    d->ota_rolled_back = s->ota_rolled_back;
    snprintf(d->ota_state, sizeof d->ota_state, "%s", s->ota_state);
    snprintf(d->ota_new, sizeof d->ota_new, "%s", s->ota_new);
    snprintf(d->ota_pending, sizeof d->ota_pending, "%s", s->ota_pending);
}

/* TOPFLOW: a modem's data rate from its netdev's byte counters, kept per netdev between samples
 * (DEVUI_NET_DIR: another /sys/class/net, for the tests).  The first sample of a netdev, a counter that went
 * back and the first one after a dark spell (mrate_valid 0) give no rate. */
static int read_ll(const char *path, long long *v)
{
    FILE *fp = fopen(path, "r");
    int ok = fp && fscanf(fp, "%lld", v) == 1;
    if (fp) fclose(fp);
    return ok;
}

static void modem_rate(struct sampler *s, const char *dev, devui_modem_t *m)
{
    const char *base = getenv("DEVUI_NET_DIR");
    char path[160];
    long long rx, tx;
    uint32_t now = mono_ms();
    int k, slot = -1;

    if (!dev || !dev[0]) return;
    if (!base || !base[0]) base = "/sys/class/net";
    snprintf(path, sizeof path, "%s/%s/statistics/rx_bytes", base, dev);
    if (!read_ll(path, &rx)) return;
    snprintf(path, sizeof path, "%s/%s/statistics/tx_bytes", base, dev);
    if (!read_ll(path, &tx)) return;
    if (!s->mrate_valid) {
        memset(s->mrate, 0, sizeof s->mrate);
        s->mrate_valid = 1;
    }
    for (k = 0; k < DEVUI_MODEM_MAX && slot < 0; k++)
        if (!strcmp(s->mrate[k].dev, dev)) slot = k;
    if (slot >= 0 && now != s->mrate[slot].t && rx >= s->mrate[slot].rx && tx >= s->mrate[slot].tx) {
        uint32_t dt = now - s->mrate[slot].t;
        m->rx_speed = (long)((rx - s->mrate[slot].rx) * 1000 / dt);
        m->tx_speed = (long)((tx - s->mrate[slot].tx) * 1000 / dt);
    }
    if (slot < 0) {   /* a new netdev: a free entry, else the next one in turn */
        for (k = 0; k < DEVUI_MODEM_MAX && slot < 0; k++)
            if (!s->mrate[k].dev[0]) slot = k;
        if (slot < 0) slot = (int)(s->round % DEVUI_MODEM_MAX);
        snprintf(s->mrate[slot].dev, sizeof s->mrate[slot].dev, "%s", dev);
    }
    s->mrate[slot].rx = rx;
    s->mrate[slot].tx = tx;
    s->mrate[slot].t = now;
}

/* TOPFLOW (MU5252): the two external modules (4G1 / 4G2), aggregation and the fan
 * from the device layer's object "topflow" (tf-hw status).  Its "at" member is a
 * module's cached AT summary (JSON in a string); agg "paths" the aggregation client's
 * paths ({ id, dev, addr, online, rtt_ms, loss_pct, ... }; online and the numbers come
 * from the client's status file and are missing without it). */
static void sample_topflow(struct sampler *s, devui_data_t *d)
{
    const char *arr, *p, *it, *a, *f;
    char at[768], mode[16];

    if (strcmp(ubus_model_tag(), "MU5252")) return;
    if (!ubus_call("topflow", "status", NULL, s->buf, sizeof s->buf)) return;
    arr = jfind(s->buf, "modules");
    for (p = arr; arr && d->modem_n < DEVUI_MODEM_MAX && (it = jnext(&p, NULL, 0)) != NULL; ) {
        devui_modem_t *m = &d->modem[d->modem_n];
        long csq = -1;
        char ip[48], dev[20], name[12], sim[32], bands[24];
        double v;
        int up = jbool(jfind(it, "up"), 0), present = jbool(jfind(it, "present"), 0);
        memset(m, 0, sizeof *m);
        m->card = m->card_sw = m->mode = -1;
        mode[0] = 0;
        if (jstr(jfind(it, "mode"), mode, sizeof mode) && mode[0]) {
            if (!strcmp(mode, "data"))     m->mode = 0;
            else if (!strcmp(mode, "sms")) m->mode = 1;
            else if (!strcmp(mode, "off")) m->mode = 2;
        } else if (jfind(it, "power")) {
            m->mode = jbool(jfind(it, "power"), 1) ? 0 : 2;
        }
        sim[0] = 0;
        /* the device's names: tf-hw's label (V3E2 = 4G1, V3E1 = 4G2, as the stock screen) */
        if (!jstr(jfind(it, "label"), m->id, sizeof m->id) || !m->id[0])
            snprintf(m->id, sizeof m->id, "4G%d", (int)(3 - jlong(jfind(it, "id"), d->modem_n + 1) % 10));
        /* the screen takes a modem for online by the word "connected" (datad's wwan status), not by an address */
        ip[0] = 0;
        jstr(jfind(it, "ipv4"), ip, sizeof ip);
        snprintf(m->wwan, sizeof m->wwan, "%s", up && ip[0] ? "connected" : "disconnected");
        if (jstr(jfind(it, "at"), at, sizeof at)) {
            jstr(jfind(at, "operator"), m->oper, sizeof m->oper);
            jstr(jfind(at, "rat"), m->type, sizeof m->type);
            jstr(jfind(at, "sim"), sim, sizeof sim);
            csq = jlong(jfind(at, "csq"), -1);
            /* tf-hw's AT summary: +CESQ's RSRP / RSRQ, +ZBAND's bands ("3,8": shown "B3+B8") */
            if (jnum(jfind(at, "rsrp_dbm"), &v) && v < 0) m->lte_rsrp = (int)v;
            if (jnum(jfind(at, "rsrq_db"), &v) && v < 0 && v > -100) {
                char q[32];
                snprintf(q, sizeof q, "%g", v);
                snprintf(m->rsrq, sizeof m->rsrq, "%.11s", q);
            }
            if (jstr(jfind(at, "bands"), bands, sizeof bands) && bands[0]) {
                int o = 0;
                char *sp = NULL;
                for (char *t = strtok_r(bands, ", ", &sp); t && o < (int)sizeof m->band; t = strtok_r(NULL, ", ", &sp))
                    o += snprintf(m->band + o, sizeof m->band - o, "%sB%s", o ? "+" : "", t);
            }
            /* the card in use: +ZRCARDSTA's field 10 (0 the tray's SIM, 1 the device's built-in card) */
            if (jfind(at, "card")) {
                long c = jlong(jfind(at, "card"), -1);
                if (c == 0 || c == 1) m->card = (int)c;
            }
        }
        /* a card switch under way (tf-hw card_switch, at most 3 minutes): the card it goes to */
        if (jfind(it, "card_switching")) {
            long c = jlong(jfind(it, "card_switching"), -1);
            if (c == 0 || c == 1) m->card_sw = (int)c;
        }
        /* this month's traffic on the card in use (tf-usage: usage.m<id>.cards["0" | "1"]) */
        {
            char key[8], ck[4];
            double ux, tx;
            const char *mu, *cu;
            snprintf(key, sizeof key, "m%ld", jlong(jfind(it, "id"), 0) % 10);
            mu = jfind(jfind(s->buf, "usage"), key);
            snprintf(ck, sizeof ck, "%s", (m->card >= 0 ? m->card == 1 : jlong(jfind(mu, "card"), 0) == 1) ? "1" : "0");
            cu = jfind(jfind(mu, "cards"), ck);
            if (cu && jnum(jfind(cu, "rx"), &ux) && jnum(jfind(cu, "tx"), &tx)) {
                m->usage_ok = 1;
                m->usage_rx = ux;
                m->usage_tx = tx;
                if (!jnum(jfind(cu, "limit"), &m->plan_limit) || m->plan_limit < 0) m->plan_limit = 0;
                m->plan_warn_pct = (int)jlong(jfind(cu, "warn_pct"), 0);
                m->plan_reset_day = (int)jlong(jfind(cu, "reset_day"), 1);
                jstr(jfind(mu, "interface"), m->iface, sizeof m->iface);
            }
        }
        /* the SIM: tf-hw's +CPIN answer ("READY", "SIM PIN", "NOT INSERTED"), else what the link says */
        if (!present || strstr(sim, "NOT INSERTED") || strstr(sim, "not inserted"))
            snprintf(m->sim_state, sizeof m->sim_state, "absent");
        else if (sim[0]) {
            for (size_t k = 0; sim[k]; k++) sim[k] = (char)(sim[k] >= 'A' && sim[k] <= 'Z' ? sim[k] + 32 : sim[k]);
            snprintf(m->sim_state, sizeof m->sim_state, "%s", sim);
        } else
            snprintf(m->sim_state, sizeof m->sim_state, "%s", up ? "ready" : "searching");
        if (!m->type[0]) snprintf(m->type, sizeof m->type, "LTE");
        if (csq >= 0 && csq != 99)
            m->bars = csq >= 20 ? 4 : csq >= 15 ? 3 : csq >= 10 ? 2 : csq >= 5 ? 1 : 0;
        else if (m->lte_rsrp)
            m->bars = m->lte_rsrp >= -90 ? 4 : m->lte_rsrp >= -100 ? 3 : m->lte_rsrp >= -110 ? 2 : m->lte_rsrp >= -120 ? 1 : 0;
        /* its board temperature (tf-adb over the module's own ADB, as the stock reads it): temp_c when fresh */
        if (jfind(it, "temp_c") && jnum(jfind(it, "temp_c"), &v) && v > -40 && v < 150) {
            m->temp = (int)v;
            m->has_temp = 1;
        }
        /* its data rate: the module's netdev (tf-hw's "dev", else V3E<n>net0 by its name) */
        dev[0] = name[0] = 0;
        if ((!jstr(jfind(it, "dev"), dev, sizeof dev) || !dev[0]) && jbool(jfind(it, "netdev"), 0) &&
            jstr(jfind(it, "name"), name, sizeof name) && name[0])
            snprintf(dev, sizeof dev, "%.11snet0", name);
        modem_rate(s, dev, m);
        d->modem_n++;
    }
    /* 4G1 first, as the stock screen lists them (tf-hw reports by module id) */
    if (d->modem_n == 2 && strcmp(d->modem[0].id, d->modem[1].id) > 0) {
        devui_modem_t t = d->modem[0];
        d->modem[0] = d->modem[1];
        d->modem[1] = t;
    }
    if ((a = jfind(s->buf, "agg")) != NULL) {
        d->agg_present = 1;
        d->agg_enabled = jbool(jfind(a, "enabled"), 0);
        d->agg_online = jbool(jfind(a, "running"), 0);
        /* backend (tf-f68 on): icg-v3 | stock | none; older reports have none and mean the plugin */
        d->agg_backend[0] = 0;
        jstr(jfind(a, "backend"), d->agg_backend, sizeof d->agg_backend);
        snprintf(d->agg_state, sizeof d->agg_state, "%s",
                 (d->agg_backend[0] ? !strcmp(d->agg_backend, "none") : !jbool(jfind(a, "plugin"), 0)) ? "unavailable" :
                 d->agg_online ? "online" : d->agg_enabled ? "connecting" : "disabled");
        /* the stock backend's quota from ZTE's cloud (bytes) */
        d->agg_quota_ok = 0;
        {
            const char *q = jfind(a, "quota");
            double rb, tb;
            if (q && jnum(jfind(q, "residual_bytes"), &rb)) {
                d->agg_quota_ok = 1;
                d->agg_residual = rb;
                d->agg_today = jnum(jfind(q, "today_bytes"), &tb) ? tb : -1.0;
            }
        }
        arr = jfind(a, "paths");
        d->agg_paths_online = 0;
        for (p = arr; arr && d->agg_path_n < DEVUI_AGG_PATH_MAX && (it = jnext(&p, NULL, 0)) != NULL; ) {
            devui_agg_path_t *ap = &d->agg_path[d->agg_path_n];
            char dev[16] = "";
            double v;
            memset(ap, 0, sizeof *ap);
            jstr(jfind(it, "dev"), dev, sizeof dev);
            if (dev[0])
                snprintf(ap->label, sizeof ap->label, "%s", !strcmp(dev, "V3E2net0") ? "4G1" :
                         !strcmp(dev, "V3E1net0") ? "4G2" : !strcmp(dev, "eth0") ? "ETH" :
                         !strcmp(dev, "rmnet_data0") ? "5G" : dev);
            else
                snprintf(ap->label, sizeof ap->label, "#%ld", jlong(jfind(it, "id"), d->agg_path_n + 1) % 1000);
            /* without the client's status file a path has no flag: it is up while the client runs */
            ap->online = jfind(it, "online") ? jbool(jfind(it, "online"), 0) : d->agg_online;
            ap->latency_ms = ap->loss_pct = -1.0;
            if (ap->online && jnum(jfind(it, "rtt_ms"), &v)) ap->latency_ms = v;
            if (ap->online && jnum(jfind(it, "loss_pct"), &v)) ap->loss_pct = v;
            d->agg_paths_online += ap->online != 0;
            d->agg_path_n++;
        }
        d->agg_paths = d->agg_path_n;
    }
    /* this month's traffic through the aggregation (tf-usage: usage.agg) */
    if ((f = jfind(jfind(s->buf, "usage"), "agg")) != NULL) {
        double ux, tx;
        if (jnum(jfind(f, "rx"), &ux) && jnum(jfind(f, "tx"), &tx)) {
            d->agg_usage_ok = 1;
            d->agg_usage_rx = ux;
            d->agg_usage_tx = tx;
        }
    }
    /* the version: the release's tag (TOPFLOW's own updates name it, e.g. tf-f65), and the slot running */
    {
        char tag[32] = "", build[32] = "", run[4] = "";
        jstr(jpath(s->buf, "version", "tag", NULL), tag, sizeof tag);
        jstr(jpath(s->buf, "version", "build", NULL), build, sizeof build);
        jstr(jpath(s->buf, "slot", "running", NULL), run, sizeof run);
        if (!strcmp(run, "a") || !strcmp(run, "b")) snprintf(d->tf_slot, sizeof d->tf_slot, "%s", run);
        if (tag[0] || build[0])
            snprintf(d->sw_version, sizeof d->sw_version, "%s%s%s", tag[0] ? tag : build,
                     d->tf_slot[0] ? (!strcmp(d->tf_slot, "a") ? " · A 槽" : " · B 槽") : "", "");
    }
    /* the ambient light sensor (auto brightness): on only while the screen asks for it, lux while on */
    if ((f = jfind(s->buf, "als")) != NULL && jbool(jfind(f, "present"), 0)) {
        d->als_enabled = jbool(jfind(f, "enabled"), 0);
        d->als_lux = d->als_enabled ? jlong(jfind(f, "lux"), -1) : -1;
    }
    /* the liquid cooling: the piezo pump's cooling device (level 0 off .. max) */
    if ((f = jfind(s->buf, "liquid")) != NULL && jbool(jfind(f, "present"), 0)) {
        long lv = jlong(jfind(f, "level"), 0), mx = jlong(jfind(f, "max"), 0);
        mode[0] = 0;
        jstr(jfind(f, "mode"), mode, sizeof mode);
        snprintf(d->liquid_mode, sizeof d->liquid_mode, "%s", !strcmp(mode, "low") || !strcmp(mode, "high") ? mode : "automatic");
        d->liquid_active = lv > 0;
        d->liquid_pct = mx > 0 ? (int)(lv * 100 / mx) : 0;
        d->cool_present = 1;
    }
    if ((f = jfind(s->buf, "fan")) != NULL && jbool(jfind(f, "present"), 0)) {
        long pwm = jlong(jfind(f, "pwm"), 0);
        const char *t, *tp;
        d->cool_present = 1;
        mode[0] = 0;
        jstr(jfind(f, "mode"), mode, sizeof mode);
        /* auto = the thermal zone's steps (the device tree's) = "automatic"; curve = the user's curve = "custom";
         * manual at full speed = "always_on" (another fixed speed: none of the screen's three) */
        snprintf(d->fan_mode, sizeof d->fan_mode, "%s", !strcmp(mode, "curve") ? "custom" :
                 strcmp(mode, "manual") ? "automatic" : pwm >= 255 ? "always_on" : "manual");
        d->fan_pct = (int)(pwm * 100 / 255);
        /* beside the fan: the sensor that drives it (fan.temp_mc, sys-therm-4), else the hottest zone */
        if (jlong(jfind(f, "temp_mc"), 0) > 0)
            d->fan_temp = (int)((jlong(jfind(f, "temp_mc"), 0) + 500) / 1000);
        else {
            arr = jfind(s->buf, "temps");
            for (tp = arr; arr && (t = jnext(&tp, NULL, 0)) != NULL; ) {
                long mc = jlong(jfind(t, "mc"), 0);
                if (mc / 1000 > d->fan_temp) d->fan_temp = (int)(mc / 1000);
            }
        }
    }
}

static void sample_system(struct sampler *s, devui_data_t *d)
{
    FILE *fp;

    if (!s->have_board && ubus_call("system", "board", NULL, s->buf, sizeof s->buf)) {
        jstr(jfind(s->buf, "model"), s->model, sizeof s->model);
        jstr(jpath(s->buf, "release", "description", NULL), s->fw, sizeof s->fw);
        jstr(jfind(s->buf, "kernel"), s->kernel, sizeof s->kernel);
        s->have_board = s->model[0] || s->fw[0];
    }
    snprintf(d->model, sizeof d->model, "%s", s->model);
    snprintf(d->fw, sizeof d->fw, "%s", s->fw);
    /* the version is the firmware build of the running image (the device's slot service), the kernel where
     * there is none */
    /* (TOPFLOW has no slots and no slot service: the kernel stands for the version there) */
    if (!s->have_build && s->round % 30 == 0 && strcmp(ubus_model_tag(), "MU5252") &&
        ubus_call("u60pro.slot", "status", NULL, s->buf, sizeof s->buf)) {
        /* the name of the release where the image has one, its build id otherwise */
        jstr(jfind(s->buf, "version"), s->build, sizeof s->build);
        if (!s->build[0]) jstr(jfind(s->buf, "build"), s->build, sizeof s->build);
        s->have_build = s->build[0] != 0;
    }
    snprintf(d->sw_version, sizeof d->sw_version, "%s", s->build[0] ? s->build : s->kernel);

    if (ubus_call("system", "info", NULL, s->buf, sizeof s->buf)) {
        const char *m = jfind(s->buf, "memory");
        double total = 0, avail = 0;
        d->uptime = jlong(jfind(s->buf, "uptime"), 0);
        jnum(jfind(m, "total"), &total);
        if (!jnum(jfind(m, "available"), &avail)) jnum(jfind(m, "free"), &avail);
        d->mem_total = (long)total;
        d->mem_avail = (long)avail;
        d->mem_used_pct = total > 0 ? (long)((total - avail) * 100 / total + 0.5) : 0;
    }

    /* the processor's load since the previous sample: no ubus object reports it */
    d->cpu_usage = -1;
    fp = fopen("/proc/stat", "r");
    if (fp) {
        unsigned long long v[8] = { 0 }, total = 0;
        if (fscanf(fp, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) >= 4) {
            for (int i = 0; i < 8; i++) total += v[i];
            if (s->cpu_valid && total > s->cpu_total)
                d->cpu_usage = (long)(100 - (v[3] + v[4] - s->cpu_idle) * 100 / (total - s->cpu_total));
            s->cpu_total = total;
            s->cpu_idle = v[3] + v[4];
            s->cpu_valid = 1;
        }
        fclose(fp);
    }
}

/* the uplink: the interface with the IPv4 default route of the lowest metric */
static void sample_network(struct sampler *s, devui_data_t *d, char *uplink, size_t un, char *proto, size_t pn)
{
    const char *arr, *p, *it;
    long best = -1;
    char dev[32] = "";

    uplink[0] = proto[0] = 0;
    if (!ubus_call("network.interface", "dump", NULL, s->buf, sizeof s->buf)) return;
    arr = jfind(s->buf, "interface");
    if (!arr) return;
    for (p = arr; (it = jnext(&p, NULL, 0)) != NULL; ) {
        char name[32], l3[32];
        const char *routes, *rp, *r;
        jstr(jfind(it, "interface"), name, sizeof name);
        if (!strcmp(name, "lan")) {
            const char *a4 = jfind(it, "ipv4-address"), *ap = a4, *a;
            if (a4 && (a = jnext(&ap, NULL, 0)) != NULL) jstr(jfind(a, "address"), d->dhcp_ip, sizeof d->dhcp_ip);
        }
        if (!jbool(jfind(it, "up"), 0) || !strcmp(name, "loopback")) continue;
        routes = jfind(it, "route");
        for (rp = routes; routes && (r = jnext(&rp, NULL, 0)) != NULL; ) {
            char target[48];
            long metric = jlong(jfind(it, "metric"), 0);
            jstr(jfind(r, "target"), target, sizeof target);
            if (jlong(jfind(r, "mask"), -1) != 0 || strcmp(target, "0.0.0.0")) continue;
            if (best >= 0 && metric >= best) continue;
            best = metric;
            snprintf(uplink, un, "%s", name);
            jstr(jfind(it, "proto"), proto, pn);
            if (!jstr(jfind(it, "l3_device"), l3, sizeof l3)) jstr(jfind(it, "device"), l3, sizeof l3);
            snprintf(dev, sizeof dev, "%s", l3);
        }
    }
    snprintf(d->wan_status, sizeof d->wan_status, "%s", uplink[0] ? "connected" : "idle");

    if (dev[0]) {
        /* Prefer QMI WDS live packet counters when the uplink is a qmicall cellular link:
         * with IPA hardware offload enabled, LAN<->WWAN forwarded bytes bypass rmnet_data*
         * netdev counters completely, whereas qmi-call's WDS stats include all IPA traffic. */
        int got_live = 0;
        if (uplink[0]) {
            char lpath[96];
            FILE *lf;
            snprintf(lpath, sizeof lpath, "/var/run/qmicall-%s.stats.live", uplink);
            lf = fopen(lpath, "r");
            if (lf) {
                long st_ts = 0;
                unsigned long long l_rx = 0, l_tx = 0, l_ms = 0, l_rxs = 0, l_txs = 0;
                if (fscanf(lf, "%ld %llu %llu %llu %llu %llu", &st_ts, &l_rx, &l_tx, &l_ms, &l_rxs, &l_txs) == 6) {
                    uint32_t now = mono_ms();
                    uint32_t age = now - (uint32_t)l_ms;
                    if (age <= 5000u) {
                        d->rx_bytes = (long)l_rx;
                        d->tx_bytes = (long)l_tx;
                        d->rx_speed = (long)l_rxs;
                        d->tx_speed = (long)l_txs;
                        s->rate_valid = 0;
                        got_live = 1;
                    }
                }
                fclose(lf);
            }
        }
        if (!got_live) {
            char args[64], esc[40];
            jesc(dev, esc, sizeof esc);
            snprintf(args, sizeof args, "{\"name\":\"%s\"}", esc);
            if (ubus_call("network.device", "status", args, s->buf, sizeof s->buf)) {
                const char *st = jfind(s->buf, "statistics");
                double rx = 0, tx = 0;
                if (jnum(jfind(st, "rx_bytes"), &rx) && jnum(jfind(st, "tx_bytes"), &tx)) {
                    uint32_t now = mono_ms();
                    d->rx_bytes = (long)rx;
                    d->tx_bytes = (long)tx;
                    if (s->rate_valid && !strcmp(s->rate_dev, dev) && now != s->rate_t &&
                        (long long)rx >= s->rate_rx && (long long)tx >= s->rate_tx) {
                        uint32_t dt = now - s->rate_t;
                        d->rx_speed = (long)(((long long)rx - s->rate_rx) * 1000 / dt);
                        d->tx_speed = (long)(((long long)tx - s->rate_tx) * 1000 / dt);
                    }
                    snprintf(s->rate_dev, sizeof s->rate_dev, "%s", dev);
                    s->rate_rx = (long long)rx;
                    s->rate_tx = (long long)tx;
                    s->rate_t = now;
                    s->rate_valid = 1;
                }
            }
        }
    } else s->rate_valid = 0;
}

/* The device's own wireless service: {enabled, up, ssid, key, encryption, radios: [{name, disabled, up, band, ssid,
 * encryption, stations}, ...]}.  1 when it answered (buf then holds the reply). */
static pthread_mutex_t g_ownw_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_ownw[16384];   /* its last answer, shared by the sampler and the screen's Wi-Fi queries */
static uint32_t g_ownw_t;
static int g_ownw_ok;

/* asked as it is now (the actions: what they switch must be current, and what they read is not kept) */
static int own_wifi_ask(char *buf, size_t cap)
{
    return ubus_call(OWNWIFI, "status", NULL, buf, cap) && jfind(buf, "radios") != NULL;
}

static int own_wifi_status(char *buf, size_t cap)
{
    int ok = own_wifi_ask(buf, cap);
    size_t n = ok ? strlen(buf) : 0;
    pthread_mutex_lock(&g_ownw_mu);
    g_ownw_ok = ok && n < sizeof g_ownw;
    if (g_ownw_ok) {
        memcpy(g_ownw, buf, n + 1);
        g_ownw_t = mono_ms();
    }
    pthread_mutex_unlock(&g_ownw_mu);
    return ok;
}

/* its last answer when that is at most max_ms old, a new one otherwise: the screen asks wifi.state every few seconds
 * and the sampler asks every g_wifi_ms, one call does for both */
static int own_wifi_status_recent(char *buf, size_t cap, uint32_t max_ms)
{
    int hit;
    pthread_mutex_lock(&g_ownw_mu);
    hit = g_ownw_ok && mono_ms() - g_ownw_t <= max_ms && strlen(g_ownw) < cap;
    if (hit) memcpy(buf, g_ownw, strlen(g_ownw) + 1);
    pthread_mutex_unlock(&g_ownw_mu);
    return hit || own_wifi_status(buf, cap);
}

/* how old an answer the screen's queries take: what the sampler keeps (g_wifi_ms), a second after a switch */
static uint32_t own_wifi_max_age(void)
{
    return (int32_t)(g_wifi_fast_until - mono_ms()) > 0 ? 1000u : (uint32_t)g_wifi_ms + 1500u;
}

/* a switch: what it said before no longer holds */
static void own_wifi_forget(void)
{
    pthread_mutex_lock(&g_ownw_mu);
    g_ownw_ok = 0;
    pthread_mutex_unlock(&g_ownw_mu);
}

/* its band names ("2g", "5g", "5gl", "5gh", "6g") as the three bands the pages know: 0, 1, 2, or -1 */
static int own_band_index(const char *band)
{
    return band[0] == '2' ? 0 : band[0] == '5' ? 1 : band[0] == '6' ? 2 : -1;
}

/* which security the one entry of a name takes when its bands differ: a password, then open, then OWE (a phone given no
 * password cannot join the bands that have one; one that does not know OWE joins the open one) */
static int share_rank(const char *enc) { return !strcmp(enc, "owe") ? 0 : !strcmp(enc, "none") ? 1 : 2; }

/* A network for the QR page.  A name that is there already is the same network on another band: it stays one entry.  An
 * open or OWE one has no password here: the service still tells the one set before.
 * The guest network comes last (share_guest). */
static void share_add(devui_data_t *d, const char *band, const char *ssid, const char *key, const char *enc, int hidden)
{
    struct wifi_share *w;
    if (!ssid[0]) return;
    if (share_rank(enc) < 2) key = "";
    for (int i = 0; i < d->wifi_share_n; i++) {
        w = &d->wifi_share[i];
        if (strcmp(w->ssid, ssid)) continue;
        if (share_rank(enc) > share_rank(w->enc)) {
            snprintf(w->enc, sizeof w->enc, "%s", enc);
            snprintf(w->key, sizeof w->key, "%s", key);
        }
        w->hidden = w->hidden && hidden;
        return;
    }
    if (d->wifi_share_n >= (int)(sizeof d->wifi_share / sizeof d->wifi_share[0])) return;
    w = &d->wifi_share[d->wifi_share_n++];
    snprintf(w->band, sizeof w->band, "%s", band);
    snprintf(w->ssid, sizeof w->ssid, "%s", ssid);
    snprintf(w->key, sizeof w->key, "%s", key);
    snprintf(w->enc, sizeof w->enc, "%s", enc);
    w->hidden = hidden;
}

/* The guest network (u60pro.clients, sdx75-clients) while it is on the air.  The service samples faster for whoever asks
 * it often, as for an open web page, so it is asked only where an access point of it is there (guest0 on 5 or 6 GHz, guest1
 * on 2.4 GHz: either or both): when one is new or gone (a changed name or password makes them anew) and every GUEST_MS
 * after, sooner while it says it is not up yet.  No answer: asked again as soon, and what it said last holds - the
 * devices are still on it; its name and password only while its access points are the same. */
#define GUEST_MS      60000
#define GUEST_WAIT_MS 10000
static void share_guest(struct sampler *s, devui_data_t *d)
{
    const char *base = getenv("DEVUI_NET_DIR");
    char path[160];
    long long idx[2];
    uint32_t now = mono_ms();
    int changed;

    for (int i = 0; i < 2; i++) {
        snprintf(path, sizeof path, "%s/guest%d/ifindex", base && base[0] ? base : "/sys/class/net", i);
        if (!read_ll(path, &idx[i])) idx[i] = 0;
    }
    changed = memcmp(idx, s->guest_idx, sizeof idx) != 0;
    memcpy(s->guest_idx, idx, sizeof idx);
    if (!idx[0] && !idx[1]) { s->guest_on = s->guest_clients = 0; return; }
    if (changed || now - s->guest_t >= s->guest_wait) {
        s->guest_t = now;
        s->guest_wait = GUEST_WAIT_MS;
        if (changed) s->guest_on = 0;
        if (ubus_call("u60pro.clients", "guest_get", NULL, s->buf, sizeof s->buf)) {
            s->guest_ssid[0] = s->guest_key[0] = 0;
            jstr(jfind(s->buf, "ssid"), s->guest_ssid, sizeof s->guest_ssid);
            jstr(jfind(s->buf, "key"), s->guest_key, sizeof s->guest_key);
            s->guest_on = jbool(jfind(s->buf, "running"), 0);
            s->guest_clients = s->guest_on ? (int)jlong(jfind(s->buf, "clients"), 0) : 0;
            if (s->guest_clients < 0) s->guest_clients = 0;
            s->guest_on = s->guest_on && s->guest_key[0];
            if (s->guest_on) s->guest_wait = GUEST_MS;
        }
    }
    d->guest_clients = s->guest_clients;
    if (s->guest_on) share_add(d, "访客", s->guest_ssid, s->guest_key, "sae-mixed", 0);
}

/* Wi-Fi from the own service; returns the number of stations, -1 when the service is not there */
static int sample_own_wifi(struct sampler *s, devui_data_t *d)
{
    const char *arr, *ap, *it;
    int stations = 0, first = 1, hidden;
    char mssid[sizeof d->wifi_ssid], mkey[sizeof d->wifi_share[0].key] = "", menc[sizeof d->wifi_enc];

    if (!own_wifi_status_recent(s->buf, sizeof s->buf, 1000)) return -1;
    d->wifi_enabled = jbool(jfind(s->buf, "up"), jbool(jfind(s->buf, "enabled"), 0));
    jstr(jfind(s->buf, "ssid"), d->wifi_ssid, sizeof d->wifi_ssid);
    jstr(jfind(s->buf, "key"), d->wifi_key, sizeof d->wifi_key);
    jstr(jfind(s->buf, "encryption"), d->wifi_enc, sizeof d->wifi_enc);
    snprintf(mssid, sizeof mssid, "%s", d->wifi_ssid);
    snprintf(menc, sizeof menc, "%s", d->wifi_enc);
    jstr(jfind(s->buf, "key"), mkey, sizeof mkey);
    hidden = jbool(jfind(s->buf, "hidden"), 0);
    d->wifi_on = jbool(jfind(s->buf, "enabled"), 0);
    /* the NFC switch, where the service has it (the tag carries the hotspot) */
    if (jfind(s->buf, "nfc")) {
        d->nfc_present = 1;
        d->nfc_switch = jbool(jfind(s->buf, "nfc"), 1);
    }
    arr = jfind(s->buf, "radios");
    for (ap = arr; arr && (it = jnext(&ap, NULL, 0)) != NULL; ) {
        char ssid[sizeof d->wifi_ssid], enc[sizeof d->wifi_enc];
        if (jbool(jfind(it, "disabled"), 0)) continue;
        if (first) {
            /* the first radio in use names the network on the home page */
            if (jstr(jfind(it, "ssid"), ssid, sizeof ssid) && ssid[0]) snprintf(d->wifi_ssid, sizeof d->wifi_ssid, "%s", ssid);
            if (jstr(jfind(it, "encryption"), enc, sizeof enc) && enc[0]) snprintf(d->wifi_enc, sizeof d->wifi_enc, "%s", enc);
            first = 0;
        }
        if (jbool(jfind(it, "up"), 0)) stations += (int)jlong(jfind(it, "stations"), 0);
        if (!jbool(jfind(it, "needs_key"), 0)) {   /* (an open hotspot does not run on 6 GHz) */
            char band[8] = "", key[sizeof mkey];
            jstr(jfind(it, "band"), band, sizeof band);
            if (!jstr(jfind(it, "ssid"), ssid, sizeof ssid) || !ssid[0]) snprintf(ssid, sizeof ssid, "%s", mssid);
            if (!jstr(jfind(it, "encryption"), enc, sizeof enc) || !enc[0]) snprintf(enc, sizeof enc, "%s", menc);
            if (!jstr(jfind(it, "key"), key, sizeof key) || !key[0]) snprintf(key, sizeof key, "%s", mkey);
            share_add(d, band[0] == '2' ? "2.4G" : band[0] == '6' ? "6G" : !strcmp(band, "5gl") ? "5G 低频" :
                         !strcmp(band, "5gh") ? "5G 高频" : "5G", ssid, key, enc, jbool(jfind(it, "hidden"), hidden));
        }
    }
    share_guest(s, d);
    return stations;
}

/* radios and the first access point; returns the number of stations on all access points */
static int sample_wifi_now(struct sampler *s, devui_data_t *d);

/* Wi-Fi changes rarely and asking is not free (the service runs iw for every access point, and the driver logs a
 * line for each station dump of an empty one): asked every g_wifi_ms, every round for a while after a switch from
 * the screen, and kept in between. */
static int sample_wifi(struct sampler *s, devui_data_t *d)
{
    uint32_t now = mono_ms();
    if (!s->wifi_have || (int32_t)(now - s->wifi_t) >= g_wifi_ms || (int32_t)(g_wifi_fast_until - now) > 0) {
        s->wifi_stations = sample_wifi_now(s, d);
        s->wifi_enabled = d->wifi_enabled;
        s->wifi_guests = d->guest_clients;
        s->wifi_nfc_present = d->nfc_present;
        s->wifi_nfc = d->nfc_switch;
        s->wifi_on = d->wifi_on;
        s->wifi_share_n = d->wifi_share_n;
        memcpy(s->wifi_share, d->wifi_share, sizeof s->wifi_share);
        snprintf(s->wifi_ssid, sizeof s->wifi_ssid, "%s", d->wifi_ssid);
        snprintf(s->wifi_key, sizeof s->wifi_key, "%s", d->wifi_key);
        snprintf(s->wifi_enc, sizeof s->wifi_enc, "%s", d->wifi_enc);
        s->wifi_t = now;
        s->wifi_have = 1;
    } else {
        d->wifi_enabled = s->wifi_enabled;
        d->guest_clients = s->wifi_guests;
        d->nfc_present = s->wifi_nfc_present;
        d->nfc_switch = s->wifi_nfc;
        d->wifi_on = s->wifi_on;
        d->wifi_share_n = s->wifi_share_n;
        memcpy(d->wifi_share, s->wifi_share, sizeof d->wifi_share);
        snprintf(d->wifi_ssid, sizeof d->wifi_ssid, "%s", s->wifi_ssid);
        snprintf(d->wifi_key, sizeof d->wifi_key, "%s", s->wifi_key);
        snprintf(d->wifi_enc, sizeof d->wifi_enc, "%s", s->wifi_enc);
    }
    return s->wifi_stations;
}

static int sample_wifi_now(struct sampler *s, devui_data_t *d)
{
    const char *p, *radio;
    char rname[32], ifnames[4][24];
    int nif = 0, any_up = 0, radios = 0, stations = 0;

    d->wifi_enabled = 0;
    if ((stations = sample_own_wifi(s, d)) >= 0) return stations;
    stations = 0;
    if (!ubus_call("network.wireless", "status", NULL, s->buf, sizeof s->buf)) return 0;
    for (p = s->buf; (radio = jnext(&p, rname, sizeof rname)) != NULL; ) {
        const char *ifs = jfind(radio, "interfaces"), *ip = ifs, *it;
        int up = jbool(jfind(radio, "up"), 0);
        radios++;
        if (up) any_up = 1;
        while (ifs && (it = jnext(&ip, NULL, 0)) != NULL) {
            const char *cfg = jfind(it, "config");
            char mode[12];
            jstr(jfind(cfg, "mode"), mode, sizeof mode);
            if (strcmp(mode, "ap")) continue;
            if (!d->wifi_ssid[0] || (up && !nif)) {
                jstr(jfind(cfg, "ssid"), d->wifi_ssid, sizeof d->wifi_ssid);
                jstr(jfind(cfg, "key"), d->wifi_key, sizeof d->wifi_key);
                jstr(jfind(cfg, "encryption"), d->wifi_enc, sizeof d->wifi_enc);
            }
            if (up && nif < 4 && jstr(jfind(it, "ifname"), ifnames[nif], sizeof ifnames[0])) nif++;
        }
    }
    d->wifi_enabled = radios ? any_up : 0;
    for (int i = 0; i < nif; i++) {
        char args[64], esc[40];
        const char *res, *rp;
        jesc(ifnames[i], esc, sizeof esc);
        snprintf(args, sizeof args, "{\"device\":\"%s\"}", esc);
        if (!ubus_call("iwinfo", "assoclist", args, s->buf2, sizeof s->buf2)) continue;
        res = jfind(s->buf2, "results");
        for (rp = res; res && jnext(&rp, NULL, 0) != NULL; ) stations++;
    }
    return stations;
}

/* DHCP leases of dnsmasq (expiry, MAC, address, name, client id per line): the client list */
static void sample_clients(devui_data_t *d, int stations)
{
    const char *path = getenv("DEVUI_DHCP_LEASES");
    FILE *fp = fopen(path && path[0] ? path : "/tmp/dhcp.leases", "r");
    char line[256];

    d->client_n = 0;
    d->clients_total = 0;
    if (fp) {
        while (fgets(line, sizeof line, fp)) {
            char mac[20], ip[48], name[64];
            long exp;
            if (sscanf(line, "%ld %19s %47s %63s", &exp, mac, ip, name) < 3) continue;
            d->clients_total++;
            if (d->client_n >= 16) continue;
            snprintf(d->client[d->client_n].mac, sizeof d->client[0].mac, "%s", mac);
            snprintf(d->client[d->client_n].ip, sizeof d->client[0].ip, "%.23s", ip);
            snprintf(d->client[d->client_n].name, sizeof d->client[0].name, "%.39s", strcmp(name, "*") ? name : "");
            d->client_n++;
        }
        fclose(fp);
    }
    if (stations > d->clients_total) d->clients_total = stations;
    d->clients_wifi = stations;
    d->clients_lan = d->clients_total - stations;
}

/* a signal-to-noise ratio as the pages show it: one decimal, whatever the service printed (a poller in shell gives
 * -6.5999999999999996 for -6.6) */
static void sinr_text(const char *v, char *dst, size_t n)
{
    double x;
    dst[0] = 0;
    if (v && jnum(v, &x)) snprintf(dst, n, "%.1f", x);
}

/* the cellular link from u60pro.cell; returns 0 when no modem service publishes it */
/* The neighbour cells the modem service lists under its lte or nr object: {pci, band "B3", earfcn or arfcn, rsrp, rsrq}. */
static void cell_neighbors(const char *parent, const char *rat, devui_data_t *d)
{
    const char *arr = parent ? jfind(parent, "neighbors") : NULL, *p, *it;
    for (p = arr; arr && (it = jnext(&p, NULL, 0)) != NULL && d->neighbor_n < DEVUI_NEIGHBOR_MAX; ) {
        devui_neighbor_t *c = &d->neighbor[d->neighbor_n];
        const char *v;
        char band[12];
        if (!(v = jfind(it, "pci"))) continue;
        memset(c, 0, sizeof *c);
        snprintf(c->rat, sizeof c->rat, "%s", rat);
        c->pci = (int)jlong(v, 0);
        jstr(jfind(it, "band"), band, sizeof band);
        c->band = atoi(band + strcspn(band, "0123456789"));
        c->has_band = c->band > 0;
        if ((v = jfind(it, "earfcn")) || (v = jfind(it, "arfcn"))) { c->arfcn = jlong(v, 0); c->has_arfcn = 1; }
        if ((v = jfind(it, "rsrp"))) { c->rsrp = (int)jlong(v, 0); c->has_rsrp = 1; }
        if ((v = jfind(it, "rsrq"))) { c->rsrq = (int)jlong(v, 0); c->has_rsrq = 1; }
        d->neighbor_n++;
    }
}

/* The secondary carriers in lte.carriers / nr.carriers ({primary, band, earfcn or arfcn, pci, bw, rsrp, rsrq, sinr}; only band and
 * the channel always there; state "deactivated" without rsrp: -140, which the pages show as standing by; "off" in place of the second "-" where it is deactivated and has one) appended to dst as the pages' CA groups "idx,pci,-,band,arfcn,bw,-,rsrp,rsrq,sinr,-", the field
 * order of the stock lteca / nrca, band as a number, "-" where unknown (the pages split on commas and drop empty fields).
 * The serving cell (primary true, or without that key the serving cell's channel) is shown from its own fields and left
 * out here, as is a carrier without a bandwidth (the pages count and add up only carriers with one). */
static void cell_scells(const char *parent, long serving, char *dst, size_t n, int idx)
{
    const char *arr = parent ? jfind(parent, "carriers") : NULL, *p, *it, *v, *bn;
    size_t o = strlen(dst);
    for (p = arr; arr && *arr == '[' && (it = jnext(&p, NULL, 0)) != NULL; ) {
        char band[12], pci[12] = "-", rp[12] = "-", rq[12] = "-", sn[16] = "-", bw[24] = "-", g[96];
        long ch, mhz;
        int len, off;
        if ((v = jfind(it, "earfcn")) == NULL) v = jfind(it, "arfcn");
        ch = jlong(v, -1);
        if ((v = jfind(it, "primary")) ? jbool(v, 0) : ch == serving) continue;
        jstr(jfind(it, "band"), band, sizeof band);
        bn = band + strcspn(band, "0123456789");
        mhz = jlong(jfind(it, "bw"), 0);              /* "60MHz"; none for a carrier only the band list gives (SA) */
        if (ch < 0 || !*bn) continue;
        if (mhz > 0) snprintf(bw, sizeof bw, "%ld", mhz);
        if ((v = jfind(it, "pci"))) snprintf(pci, sizeof pci, "%ld", jlong(v, 0));
        if ((v = jfind(it, "rsrp"))) snprintf(rp, sizeof rp, "%ld", jlong(v, 0));
        if ((v = jfind(it, "rsrq"))) snprintf(rq, sizeof rq, "%ld", jlong(v, 0));
        if ((v = jfind(it, "sinr"))) { sinr_text(v, sn, sizeof sn); if (!sn[0]) snprintf(sn, sizeof sn, "-"); }
        {   /* switched off by the network until traffic comes: no measurement; the pages mark a carrier at the
             * -140 dBm floor as not active */
            char st[16] = "";
            jstr(jfind(it, "state"), st, sizeof st);
            off = !strcmp(st, "deactivated");
            if (off && !strcmp(rp, "-")) { snprintf(rp, sizeof rp, "-140"); off = 0; }   /* (said by the floor already) */
        }
        len = snprintf(g, sizeof g, "%s%d,%s,-,%.4s,%ld,%s,%s,%s,%s,%s,-", o ? ";" : "", idx, pci, bn, ch, bw, off ? "off" : "-", rp, rq, sn);
        if (len <= 0 || (size_t)len >= sizeof g || o + (size_t)len >= n) break;   /* whole groups only */
        memcpy(dst + o, g, (size_t)len + 1);
        o += (size_t)len;
        idx++;
    }
}

static int sample_cell(struct sampler *s, devui_data_t *d)
{
    const char *nr, *lte;
    char rat[12], mode[12];
    double v;

    if (!ubus_call(CELL, "status", NULL, s->buf, sizeof s->buf) || !jfind(s->buf, "connected")) return 0;
    jstr(jfind(s->buf, "rat"), rat, sizeof rat);
    jstr(jfind(s->buf, "mode"), mode, sizeof mode);
    snprintf(d->net_type, sizeof d->net_type, "%.7s%s%.7s", rat, rat[0] && mode[0] ? " " : "", mode);
    jstr(jfind(s->buf, "rat_badge"), d->rat_badge, sizeof d->rat_badge);
    jstr(jfind(s->buf, "operator"), d->operator_name, sizeof d->operator_name);
    jstr(jfind(s->buf, "band"), d->band, sizeof d->band);
    d->bars = (int)jlong(jfind(s->buf, "bars"), 0);
    d->mcc = (int)jlong(jfind(s->buf, "mcc"), 0);
    d->mnc = (int)jlong(jfind(s->buf, "mnc"), 0);
    jstr(jfind(s->buf, "nrca"), d->nrca, sizeof d->nrca);
    jstr(jfind(s->buf, "lteca"), d->lteca, sizeof d->lteca);
    jstr(jfind(s->buf, "ltecasig"), d->ltecasig, sizeof d->ltecasig);
    {   /* the modem service's names of the network modes, as the pages know them */
        char sel[16];
        jstr(jfind(s->buf, "net_select"), sel, sizeof sel);
        snprintf(d->net_select, sizeof d->net_select, "%s",
                 !strcmp(sel, "auto") ? "WL_AND_5G" : !strcmp(sel, "nr") ? "Only_5G" :
                 !strcmp(sel, "lte") ? "Only_LTE" : !strcmp(sel, "nsa") ? "LTE_AND_5G" : sel);
    }
    {
        char rats[96];
        jstr(jfind(s->buf, "net_rats"), rats, sizeof rats);
        d->net_rats = rats_mask(rats);
        jstr(jfind(s->buf, "net_rats_all"), rats, sizeof rats);
        d->net_rats_all = rats_mask(rats);
    }
    jstr(jfind(s->buf, "sa_bands"), d->sa_bands, sizeof d->sa_bands);
    jstr(jfind(s->buf, "nsa_bands"), d->nsa_bands, sizeof d->nsa_bands);
    jstr(jfind(s->buf, "lte_bands"), d->lte_bands, sizeof d->lte_bands);
    jstr(jfind(s->buf, "sa_bands_all"), d->sa_bands_all, sizeof d->sa_bands_all);
    jstr(jfind(s->buf, "nsa_bands_all"), d->nsa_bands_all, sizeof d->nsa_bands_all);
    jstr(jfind(s->buf, "lte_bands_all"), d->lte_bands_all, sizeof d->lte_bands_all);
    jstr(jfind(s->buf, "imei"), d->imei, sizeof d->imei);
    d->qci = (int)jlong(jfind(s->buf, "qci"), 0);
    if (jnum(jfind(s->buf, "ambr_dl"), &v)) d->ambr_dl = v;
    if (jnum(jfind(s->buf, "ambr_ul"), &v)) d->ambr_ul = v;
    {   /* the modem service's qos {ambr_dl, ambr_ul} in kbit/s (the pages show Mbps) and qci (labelled QCI, also for a 5G flow) */
        const char *q = jfind(s->buf, "qos");
        if (q && *q == '{') {
            if (jnum(jfind(q, "ambr_dl"), &v)) d->ambr_dl = v / 1000;
            if (jnum(jfind(q, "ambr_ul"), &v)) d->ambr_ul = v / 1000;
            if (jlong(jfind(q, "qci"), 0) > 0) d->qci = (int)jlong(jfind(q, "qci"), 0);
        }
    }
    d->sms_unread = (int)jlong(jfind(s->buf, "sms_unread"), 0);
    {   /* the SIM and this month's traffic */
        const char *sim = jfind(s->buf, "sim"), *u = jfind(s->buf, "usage");
        if (sim && *sim == '{') {
            jstr(jfind(sim, "state"), d->sim_state, sizeof d->sim_state);
            d->sim_pin_retries = (int)jlong(jfind(sim, "pin_retries"), -1);
            d->sim_puk_retries = (int)jlong(jfind(sim, "puk_retries"), -1);
            d->sim_dual = jbool(jfind(sim, "dual_sim"), 0);
            d->sim_slot = (int)jlong(jfind(sim, "slot"), 0);
        }
        {
            const char *ss = jfind(s->buf, "sim_slots");
            if (ss && *ss == '{') {
                if (jbool(jfind(ss, "dual_sim"), 0)) d->sim_dual = 1;
                int as = (int)jlong(jfind(ss, "active_slot"), 0);
                if (as == 1 || as == 2) d->sim_slot = as;
                const char *arr = jfind(ss, "slots"), *sp = arr, *sit;
                while (arr && *arr == '[' && (sit = jnext(&sp, NULL, 0)) != NULL) {
                    int sl = (int)jlong(jfind(sit, "slot"), 0);
                    int pr = jbool(jfind(sit, "present"), 0);
                    if (sl == 1) d->sim1_present = pr;
                    else if (sl == 2) d->sim2_present = pr;
                }
            }
        }
        if (u && *u == '{') {
            int a = jnum(jfind(u, "rx"), &d->usage_rx), b = jnum(jfind(u, "tx"), &d->usage_tx);
            d->usage_ok = a || b;
            jstr(jfind(u, "since"), d->usage_since, sizeof d->usage_since);
            a = jnum(jfind(u, "today_rx"), &d->usage_today_rx); b = jnum(jfind(u, "today_tx"), &d->usage_today_tx);
            d->usage_today_ok = d->usage_ok && (a || b);
            if (!jnum(jfind(u, "limit"), &d->usage_limit) || d->usage_limit < 0) d->usage_limit = 0;
            d->usage_warn_pct = (int)jlong(jfind(u, "warn_pct"), 0);
            d->usage_reset_day = (int)jlong(jfind(u, "reset_day"), 1);
            d->usage_data_off = jbool(jfind(u, "data_off"), 0);
        }
    }
    {   /* the messages, newest first: {id, number, date, text, unread} */
        const char *arr = jfind(s->buf, "sms"), *p, *it;
        for (p = arr; arr && *arr == '[' && (it = jnext(&p, NULL, 0)) != NULL && d->sms_n < DEVUI_SMS_MAX; ) {
            char date[32];
            const char *dv = jfind(it, "date");
            d->sms[d->sms_n].id = jlong(jfind(it, "id"), 0);
            jstr(jfind(it, "number"), d->sms[d->sms_n].num, sizeof d->sms[0].num);
            jstr(jfind(it, "text"), d->sms[d->sms_n].text, sizeof d->sms[0].text);
            d->sms[d->sms_n].unread = jbool(jfind(it, "unread"), 0);
            date[0] = 0;
            if (dv && *dv == '"') jstr(dv, date, sizeof date);
            else if (dv) {            /* Unix time */
                time_t t = (time_t)jlong(dv, 0);
                struct tm tm;
                if (t > 0 && localtime_r(&t, &tm)) strftime(date, sizeof date, "%Y-%m-%d %H:%M", &tm);
            }
            /* "2026-11-12 23:18:05": the pages have room for month, day and minute */
            if (strlen(date) >= 16 && date[4] == '-' && date[7] == '-')
                snprintf(d->sms[d->sms_n].date, sizeof d->sms[0].date, "%.11s", date + 5);
            else
                snprintf(d->sms[d->sms_n].date, sizeof d->sms[0].date, "%.15s", date);
            d->sms_n++;
        }
    }
    if (!jbool(jfind(s->buf, "connected"), 0)) snprintf(d->wan_status, sizeof d->wan_status, "idle");
    {   /* the cell lock the modem holds: {lte: [{pci, earfcn}], nr: {pci, arfcn, band, scs} | null} */
        const char *cl = jfind(s->buf, "cell_lock"), *l, *n, *p, *it;
        int o = 0;
        d->cell_lock_present = 0;
        d->cell_lock[0] = 0;
        if (cl && *cl == '{') {
            l = jfind(cl, "lte");
            n = jfind(cl, "nr");
            for (p = l; l && *l == '[' && (it = jnext(&p, NULL, 0)) != NULL; ) {
                if (!d->cell_lock_present && o < (int)sizeof d->cell_lock)
                    o += snprintf(d->cell_lock + o, sizeof d->cell_lock - (size_t)o, "4G PCI %ld", jlong(jfind(it, "pci"), 0));
                d->cell_lock_present = 1;
            }
            if (n && *n == '{') {
                if (o < (int)sizeof d->cell_lock)
                    snprintf(d->cell_lock + o, sizeof d->cell_lock - (size_t)o, "%s5G PCI %ld", o ? " · " : "", jlong(jfind(n, "pci"), 0));
                d->cell_lock_present = 1;
            }
        }
    }

    nr = jfind(s->buf, "nr");
    if (nr) {
        jstr(jfind(nr, "band"), d->nr_band, sizeof d->nr_band);
        d->nr_rsrp = (int)jlong(jfind(nr, "rsrp"), 0);
        d->nr_rsrq = (int)jlong(jfind(nr, "rsrq"), 0);
        d->nr_rssi = (int)jlong(jfind(nr, "rssi"), 0);
        sinr_text(jfind(nr, "sinr"), d->nr_snr, sizeof d->nr_snr);
        d->nr_pci = (int)jlong(jfind(nr, "pci"), 0);
        {   /* a 36-bit NR cell identity comes as a string */
            const char *cid = jfind(nr, "cell_id");
            char t[24];
            if (cid && *cid == '"') {
                jstr(cid, t, sizeof t);
                d->nr_cell_id = strtol(t, NULL, 10);
            } else
                d->nr_cell_id = jlong(cid, 0);
        }
        d->nr_channel = jlong(jfind(nr, "arfcn"), 0);
        jstr(jfind(nr, "bw"), d->nr_bw, sizeof d->nr_bw);
        d->nr_bw[strspn(d->nr_bw, "0123456789")] = 0;   /* "100MHz": the pages take the number of MHz */
        d->rssi = d->nr_rssi;
        if (!d->nrca[0]) cell_scells(nr, d->nr_channel, d->nrca, sizeof d->nrca, 1);   /* the pages' NR SCells */
        cell_neighbors(nr, "NR", d);
    }
    lte = jfind(s->buf, "lte");
    if (lte) {
        if (!d->band[0]) jstr(jfind(lte, "band"), d->band, sizeof d->band);
        d->lte_rsrp = (int)jlong(jfind(lte, "rsrp"), 0);
        d->lte_rsrq = (int)jlong(jfind(lte, "rsrq"), 0);
        d->lte_rssi = (int)jlong(jfind(lte, "rssi"), 0);
        sinr_text(jfind(lte, "sinr"), d->lte_snr, sizeof d->lte_snr);
        if (!nr) d->rssi = d->lte_rssi;
        cell_neighbors(lte, "LTE", d);
        if (!d->lteca[0]) {   /* no carrier list from the service: the serving cell is the one carrier */
            char band[12], bw[12];
            jstr(jfind(lte, "band"), band, sizeof band);
            jstr(jfind(lte, "bw"), bw, sizeof bw);
            bw[strspn(bw, "0123456789")] = 0;   /* "20MHz"; "-" without one */
            if (atoi(bw) <= 0) snprintf(bw, sizeof bw, "-");
            if (band[0])
                snprintf(d->lteca, sizeof d->lteca, "0,%ld,0,%s,%ld,%s,0,%d,%d,%s,%d",
                         jlong(jfind(lte, "pci"), 0), band, jlong(jfind(lte, "arfcn"), 0), bw,
                         d->lte_rsrp, d->lte_rsrq, d->lte_snr[0] ? d->lte_snr : "-", d->lte_rssi);
            if (d->lteca[0]) cell_scells(lte, jlong(jfind(lte, "arfcn"), -1), d->lteca, sizeof d->lteca, 1);   /* its SCells */
        }
    }
    return 1;
}

/* dhcp.lan: the pool as the pages show it (first address, size, lease time) */
static void sample_dhcp(struct sampler *s, devui_data_t *d)
{
    if (s->round % 30 == 0) {
        uci_get("dhcp.lan.start", s->dhcp_start, sizeof s->dhcp_start);
        uci_get("dhcp.lan.limit", s->dhcp_limit, sizeof s->dhcp_limit);
        uci_get("dhcp.lan.leasetime", s->dhcp_leasetime, sizeof s->dhcp_leasetime);
    }
    if (d->dhcp_ip[0] && s->dhcp_start[0]) {
        unsigned a, b, c, e;
        if (sscanf(d->dhcp_ip, "%u.%u.%u.%u", &a, &b, &c, &e) == 4)
            snprintf(d->dhcp_start, sizeof d->dhcp_start, "%u.%u.%u.%d", a, b, c, atoi(s->dhcp_start));
    }
    snprintf(d->dhcp_limit, sizeof d->dhcp_limit, "%s", s->dhcp_limit);
    {   /* the pages take seconds; UCI has "12h", "30m", "2d", plain seconds or "infinite" */
        char *end;
        long n = strtol(s->dhcp_leasetime, &end, 10);
        if (end != s->dhcp_leasetime && n > 0) {
            if (*end == 'h') n *= 3600;
            else if (*end == 'm') n *= 60;
            else if (*end == 'd') n *= 86400;
            else if (*end == 'w') n *= 604800;
            char tmp[24];
            snprintf(tmp, sizeof tmp, "%ld", n);
            snprintf(d->dhcp_leasetime, sizeof d->dhcp_leasetime, "%.11s", tmp);
        } else snprintf(d->dhcp_leasetime, sizeof d->dhcp_leasetime, "%.11s", s->dhcp_leasetime);
    }
}

static void sample_screen(struct sampler *s)
{
    char v[16];
    int b = -1, t = -1;
    if (s->round % 5) return;
    if (uci_get("u60pro.screen.brightness", v, sizeof v)) b = atoi(v);
    if (uci_get("u60pro.screen.timeout", v, sizeof v)) t = atoi(v);
    pthread_mutex_lock(&g_lock);
    g_scr_brightness = b;
    g_scr_timeout = t;
    pthread_mutex_unlock(&g_lock);
}

/* TOPFLOW: the built-in modem (u60pro.cell, filled into the top-level fields by sample_cell) is the
 * device's "5G", listed before the external modules 4G1 / 4G2 as on the stock screen */
static void topflow_cell_modem(struct sampler *s, devui_data_t *d)
{
    devui_modem_t *m = &d->modem[0];
    const char *a, *p, *it;

    if (strcmp(ubus_model_tag(), "MU5252") || d->modem_n >= DEVUI_MODEM_MAX) return;
    memmove(&d->modem[1], &d->modem[0], (size_t)d->modem_n * sizeof d->modem[0]);
    memset(m, 0, sizeof *m);
    m->card = m->card_sw = m->mode = -1;
    if (d->usage_ok) { m->usage_ok = 1; m->usage_rx = d->usage_rx; m->usage_tx = d->usage_tx; }
    snprintf(m->id, sizeof m->id, "5G");
    snprintf(m->type, sizeof m->type, "%.15s", d->net_type);
    snprintf(m->band, sizeof m->band, "%.23s", d->band);
    snprintf(m->oper, sizeof m->oper, "%.31s", d->operator_name);
    snprintf(m->sim_state, sizeof m->sim_state, "%.31s", d->sim_state);
    m->bars = d->bars;
    m->lte_rsrp = d->lte_rsrp;
    m->nr_rsrp = d->nr_rsrp;
    snprintf(m->lte_snr, sizeof m->lte_snr, "%s", d->lte_snr);
    snprintf(m->nr_snr, sizeof m->nr_snr, "%s", d->nr_snr);
    /* the stock's 5G temperature is the X75's own (the modem is on the SoC) */
    if (d->cpu_temp > 0) { m->temp = (int)d->cpu_temp; m->has_temp = 1; }
    snprintf(m->wwan, sizeof m->wwan, "disconnected");
    if (ubus_call("network.interface.wwan", "status", NULL, s->buf, sizeof s->buf)) {
        char addr[48] = "", l3[20] = "";
        if ((a = jfind(s->buf, "ipv4-address")) != NULL && (p = a, (it = jnext(&p, NULL, 0)) != NULL))
            jstr(jfind(it, "address"), addr, sizeof addr);
        if (jbool(jfind(s->buf, "up"), 0) && addr[0]) snprintf(m->wwan, sizeof m->wwan, "connected");
        if (!jstr(jfind(s->buf, "l3_device"), l3, sizeof l3) || !l3[0]) jstr(jfind(s->buf, "device"), l3, sizeof l3);
        modem_rate(s, l3, m);
    }
    d->modem_n++;
}

static void sample(struct sampler *s, devui_data_t *d)
{
    char uplink[32], proto[16];
    int stations, cell;

    memset(d, 0, sizeof *d);
    d->als_enabled = -1;
    d->als_lux = -1;
    d->neighbor_enabled = -1;
    d->sim_pin_retries = d->sim_puk_retries = -1;
    snprintf(d->model_tag, sizeof d->model_tag, "%s", ubus_model_tag());
    snprintf(d->datad_version, sizeof d->datad_version, "ubus");
    d->sample_interval_ms = g_interval_ms;

    sample_hw(s, d);
    sample_usb(s, d);
    sample_ota(s, d);
    sample_system(s, d);
    sample_topflow(s, d);
    sample_network(s, d, uplink, sizeof uplink, proto, sizeof proto);
    stations = sample_wifi(s, d);
    sample_clients(d, stations);
    cell = sample_cell(s, d);
    if (!cell && uplink[0]) {
        /* no modem service: the uplink interface stands for the operator */
        snprintf(d->operator_name, sizeof d->operator_name, "%s", uplink);
        up_str(d->operator_name);
        d->bars = 4;
    }
    if (cell) topflow_cell_modem(s, d);
    if (d->modem_n) {   /* TOPFLOW: the month and the plan of the modem in use (the built-in one: u60pro.cell's, as read) */
        snprintf(d->usage_modem, sizeof d->usage_modem, "5G");
        for (int i = 0; uplink[0] && i < d->modem_n; i++) {
            const devui_modem_t *m = &d->modem[i];
            if (!m->usage_ok || strcmp(m->iface, uplink)) continue;
            snprintf(d->usage_modem, sizeof d->usage_modem, "%s", m->id);
            d->usage_ok = 1; d->usage_today_ok = 0; d->usage_data_off = 0;
            d->usage_rx = m->usage_rx; d->usage_tx = m->usage_tx;
            d->usage_limit = m->plan_limit; d->usage_warn_pct = m->plan_warn_pct; d->usage_reset_day = m->plan_reset_day;
        }
    }
    sample_dhcp(s, d);
    sample_screen(s);
    s->round++;
    d->valid = 1;
}

static struct sampler g_sampler;

static void sample_publish(void)
{
    static devui_data_t d;
    unsigned gen;
    pthread_mutex_lock(&g_lock);
    gen = g_als_gen;
    pthread_mutex_unlock(&g_lock);
    sample(&g_sampler, &d);
    pthread_mutex_lock(&g_lock);
    if (gen != g_als_gen) {   /* the sensor was switched during the round: what the switch said stands */
        d.als_enabled = g_live.als_enabled;
        d.als_lux = g_live.als_lux;
    } else if (!strcmp(ubus_model_tag(), "MU5252")) {
        g_als_on = d.als_enabled == 1;   /* the sensor as the device has it (a switch whose answer was lost) */
    }
    g_live = d;
    g_live_valid = 1;
    g_version++;
    pthread_mutex_unlock(&g_lock);
}

static void *sampler_main(void *arg)
{
    (void)arg;
    while (!g_stop) {
        uint32_t t0 = mono_ms();
        int wait;
        sample_publish();
        wait = (g_als_on && g_interval_ms > ALS_MAX_WAIT_MS ? ALS_MAX_WAIT_MS : g_interval_ms) - (int)(mono_ms() - t0);
        if (wait < 100) wait = 100;
        while (wait > 0 && !g_stop && !g_wake_kick) {
            usleep(50000);
            wait -= 50;
        }
        /* the screen is dark: nothing until it lights up again */
        int slept = 0;
        pthread_mutex_lock(&g_wake_mu);
        while (g_asleep && !g_stop) {
            pthread_cond_wait(&g_wake_cv, &g_wake_mu);
            slept = 1;
        }
        g_wake_kick = 0;
        pthread_mutex_unlock(&g_wake_mu);
        /* no data rate or CPU load averaged over the dark spell: the next two samples give them anew */
        if (slept) g_sampler.rate_valid = g_sampler.cpu_valid = g_sampler.mrate_valid = 0;
    }
    return NULL;
}

void data_backend_set_awake(int awake)
{
    pthread_mutex_lock(&g_wake_mu);
    if (awake && g_asleep) g_wake_kick = 1;   /* lit again: a sample now, not at the end of the interval */
    g_asleep = !awake;
    pthread_cond_signal(&g_wake_cv);
    pthread_mutex_unlock(&g_wake_mu);
}

/* ------------------------------------------------------------------ data.h */
int data_backend_init(void)
{
    const char *warm = getenv("DEVUI_UBUS_WARMUP_MS");
    const char *wifi = getenv("DEVUI_UBUS_WIFI_MS");
    if (g_started) return 1;
    g_stop = 0;
    if (!strcmp(ubus_model_tag(), "MU5252")) g_wifi_ms = DEVUI_UBUS_WIFI_INTERVAL_TF_MS;
    if (wifi && wifi[0]) g_wifi_ms = atoi(wifi);
    /* the first snapshot is taken here, so the first frame already has data;
     * DEVUI_UBUS_WARMUP_MS (the host preview) waits and takes a second one,
     * which is what it takes to have data rates */
    sample_publish();
    if (warm && atoi(warm) > 0) {
        usleep((useconds_t)atoi(warm) * 1000);
        sample_publish();
    }
    if (pthread_create(&g_thread, NULL, sampler_main, NULL) != 0) return 0;
    g_started = 1;
    return 1;
}

int data_backend_poll(uint32_t now_ms)
{
    int changed;
    (void)now_ms;
    if (!g_started) data_backend_init();
    pthread_mutex_lock(&g_lock);
    changed = g_version != g_seen_version;
    g_seen_version = g_version;
    pthread_mutex_unlock(&g_lock);
    return changed;
}

int data_backend_commit_latest(void)
{
    int changed = 0;
    pthread_mutex_lock(&g_lock);
    if (g_live_valid && g_committed_version != g_version) {
        g_current = g_live;
        g_current_valid = 1;
        g_committed_version = g_version;
        changed = 1;
    }
    pthread_mutex_unlock(&g_lock);
    return changed;
}

unsigned data_backend_generation(void) { return 1; }

void data_backend_close(void)
{
    if (!g_started) return;
    pthread_mutex_lock(&g_wake_mu);
    g_stop = 1;
    pthread_cond_signal(&g_wake_cv);
    pthread_mutex_unlock(&g_wake_mu);
    pthread_join(g_thread, NULL);
    g_started = 0;
}

/* TOPFLOW: the ambient light sensor from the device layer (topflow status "als"); -1 elsewhere */
long data_ambient_light(int *enabled)
{
    long lux;
    pthread_mutex_lock(&g_lock);
    if (enabled) *enabled = g_live.als_enabled;
    lux = g_live.als_lux;
    pthread_mutex_unlock(&g_lock);
    return lux;
}

const char *data_model_tag(void) { return ubus_model_tag(); }

int data_refresh(devui_data_t *d)
{
    int ok;
    pthread_mutex_lock(&g_lock);
    if (!g_current_valid && g_live_valid) {
        g_current = g_live;
        g_current_valid = 1;
        g_committed_version = g_version;
    }
    ok = g_current_valid;
    if (ok) *d = g_current;
    pthread_mutex_unlock(&g_lock);
    if (!ok) memset(d, 0, sizeof *d);
    return ok;
}

int data_refresh_live(devui_data_t *d)
{
    int ok;
    pthread_mutex_lock(&g_lock);
    ok = g_live_valid;
    if (ok) *d = g_live;
    pthread_mutex_unlock(&g_lock);
    if (!ok) memset(d, 0, sizeof *d);
    return ok;
}

int data_screen_settings(int *brightness_pct, int *timeout_s)
{
    int ok;
    pthread_mutex_lock(&g_lock);
    ok = g_scr_brightness >= 0 || g_scr_timeout >= 0;
    if (brightness_pct) *brightness_pct = g_scr_brightness;
    if (timeout_s) *timeout_s = g_scr_timeout;
    pthread_mutex_unlock(&g_lock);
    return ok;
}

void data_screen_settings_save(int brightness_pct, int timeout_s)
{
    char params[64];
    int changed = 0;
    pthread_mutex_lock(&g_lock);
    if (brightness_pct >= 1 && brightness_pct != g_scr_brightness) { g_scr_brightness = brightness_pct; changed |= 1; }
    if (timeout_s >= 0 && timeout_s != g_scr_timeout) { g_scr_timeout = timeout_s; changed |= 2; }
    pthread_mutex_unlock(&g_lock);
    if (!changed) return;
    /* written by a background job: uci is three short processes */
    snprintf(params, sizeof params, "{\"brightness\":%d,\"timeout\":%d}", (changed & 1) ? brightness_pct : -1, (changed & 2) ? timeout_s : -1);
    datad_control_async("screen.save", params, NULL);
}

/* There is no datad: its extra HTTP interfaces do not exist here. */
int datad_request(const char *method, const char *path, const char *body,
                  char *out, size_t cap, int timeout_ms)
{
    (void)method; (void)path; (void)body; (void)timeout_ms;
    if (out && cap) out[0] = 0;
    return 404;
}

/* ------------------------------------------------------------------ actions
 * The pages name actions as datad does; here each one is carried out with the
 * matching standard call, and the replies of the two queries are given in
 * datad's shape ({"ok":true,"result":{...}}) so that their parsers are shared. */
static void put_reply(char *out, size_t cap, const char *text)
{
    if (out && cap) snprintf(out, cap, "%s", text);
}

/* "2g" / "5g" / "6g" -> the radio of that band and whether it is up; 1 when found */
static int radio_of_band(const char *status, const char *band, char *name, size_t nn, int *up)
{
    const char *p = status, *radio;
    char rname[32], b[8];
    while ((radio = jnext(&p, rname, sizeof rname)) != NULL) {
        jstr(jpath(radio, "config", "band", NULL), b, sizeof b);
        if (strcmp(b, band)) continue;
        if (name) snprintf(name, nn, "%s", rname);
        if (up) *up = jbool(jfind(radio, "up"), 0);
        return 1;
    }
    return 0;
}

/* The two queries from the own service: a band is on when one of its radios is in use and Wi-Fi as a whole is enabled;
 * a radio that is switched off still shows its band, so that it can be switched on again. */
static void own_wifi_bands(const char *st, int present[3], int on[3], char ssid[3][64])
{
    const char *arr = jfind(st, "radios"), *ap = arr, *it;
    char main_ssid[64];
    int enabled = jbool(jfind(st, "enabled"), 0);
    jstr(jfind(st, "ssid"), main_ssid, sizeof main_ssid);
    for (int i = 0; i < 3; i++) { present[i] = on[i] = 0; ssid[i][0] = 0; }
    while (arr && (it = jnext(&ap, NULL, 0)) != NULL) {
        char band[8], own[64];
        int bi, off = jbool(jfind(it, "disabled"), 0);
        jstr(jfind(it, "band"), band, sizeof band);
        if ((bi = own_band_index(band)) < 0) continue;
        present[bi] = 1;
        if (!off && enabled) on[bi] = 1;
        if (!ssid[bi][0] || !off)
            snprintf(ssid[bi], sizeof ssid[0], "%s", jstr(jfind(it, "ssid"), own, sizeof own) && own[0] ? own : main_ssid);
    }
}

static int act_own_wifi_state(const char *st, char *out, size_t cap)
{
    static const char *const bands[] = { "2g", "5g", "6g" };
    char reply[512], ssid[3][64];
    int present[3], on[3], o, n = 0;
    own_wifi_bands(st, present, on, ssid);
    o = snprintf(reply, sizeof reply, "{\"ok\":true,\"result\":{\"busy\":false,\"radios\":[");
    for (int i = 0; i < 3; i++)
        if (present[i])
            o += snprintf(reply + o, sizeof reply - (size_t)o, "%s{\"band\":\"%s\",\"enabled\":%s}", n++ ? "," : "", bands[i], on[i] ? "true" : "false");
    snprintf(reply + o, sizeof reply - (size_t)o, "],\"module\":{\"enabled\":%s}}}", jbool(jfind(st, "enabled"), 0) ? "true" : "false");
    put_reply(out, cap, reply);
    return 1;
}

static int act_own_wifi_status(const char *st, char *out, size_t cap)
{
    static const char *const bands[] = { "2g", "5g", "6g" };
    char reply[1024], ssid[3][64], key[64], es[140], ek[140];
    int present[3], on[3], o, n = 0;
    own_wifi_bands(st, present, on, ssid);
    jstr(jfind(st, "key"), key, sizeof key);
    jesc(key, ek, sizeof ek);
    o = snprintf(reply, sizeof reply, "{\"ok\":true,\"result\":{");
    for (int i = 0; i < 3; i++) {
        if (!present[i]) continue;
        jesc(ssid[i], es, sizeof es);
        o += snprintf(reply + o, sizeof reply - (size_t)o, "%s\"main_%s\":{\"ssid\":\"%s\",\"key\":\"%s\"}", n++ ? "," : "", bands[i], es, ek);
    }
    snprintf(reply + o, sizeof reply - (size_t)o, "}}");
    put_reply(out, cap, reply);
    return 1;
}

/* a reply of the own service: {"ok": true} or {"ok": false, "error": ...} */
static int own_ok(const char *reply)
{
    return jbool(jfind(reply, "ok"), 1);
}

/* switch every radio of a band ("2g" / "5g" / "6g") of the own service; 0 when it has none or a call failed */
static int own_wifi_radio_set(const char *st, const char *band, int enabled, char *err_out, size_t err_cap)
{
    const char *arr = jfind(st, "radios"), *ap = arr, *it;
    int want = own_band_index(band), done = 0, ok = 1;
    int has_on[3] = { 0, 0, 0 };
    if (err_out && err_cap) err_out[0] = 0;
    while (want >= 0 && arr && (it = jnext(&ap, NULL, 0)) != NULL) {
        char b[8], name[32], esc[40], args[96], reply[256];
        int bi;
        jstr(jfind(it, "band"), b, sizeof b);
        bi = own_band_index(b);
        if (bi >= 0 && bi < 3 && !jbool(jfind(it, "disabled"), 0)) has_on[bi] = 1;
        if (bi != want || !jstr(jfind(it, "name"), name, sizeof name) || !name[0]) continue;
        jesc(name, esc, sizeof esc);
        snprintf(args, sizeof args, "{\"name\":\"%s\",\"disabled\":%s}", esc, enabled ? "false" : "true");
        reply[0] = 0;
        if (!ubus_call_wait(OWNWIFI, "radio", args, reply, sizeof reply, 10) || !own_ok(reply)) {
            ok = 0;
            if (err_out && err_cap && !err_out[0] && reply[0]) snprintf(err_out, err_cap, "%s", reply);
        }
        done++;
    }
    if (!done && enabled && want >= 0) {
        const char *mode = NULL;
        if (want == 1) mode = has_on[0] ? "2g+5g" : "5g";
        else if (want == 2) mode = has_on[0] ? "2g+6g" : "6g";
        else if (want == 0) mode = has_on[2] ? "2g+6g" : (has_on[1] ? "2g+5g" : "2g");
        if (mode) {
            char args[96], reply[256];
            reply[0] = 0;
            snprintf(args, sizeof args, "{\"mode\":\"%s\",\"enabled\":true}", mode);
            ok = ubus_call_wait(OWNWIFI, "set", args, reply, sizeof reply, 10) && own_ok(reply);
            if (!ok && err_out && err_cap && reply[0]) snprintf(err_out, err_cap, "%s", reply);
            return ok;
        }
    }
    return done && ok;
}

static int act_wifi_state(char *out, size_t cap)
{
    static const char *const bands[] = { "2g", "5g", "6g" };
    char *st = malloc(REPLY_MAX), reply[512];
    int any = 0, o, ok = 0;
    if (!st) return 0;
    if (own_wifi_status_recent(st, REPLY_MAX, own_wifi_max_age())) {
        ok = act_own_wifi_state(st, out, cap);
    } else if (ubus_call("network.wireless", "status", NULL, st, REPLY_MAX)) {
        o = snprintf(reply, sizeof reply, "{\"ok\":true,\"result\":{\"busy\":false,\"radios\":[");
        for (int i = 0, n = 0; i < 3; i++) {
            int up = 0;
            if (!radio_of_band(st, bands[i], NULL, 0, &up)) continue;
            o += snprintf(reply + o, sizeof reply - (size_t)o, "%s{\"band\":\"%s\",\"enabled\":%s}", n++ ? "," : "", bands[i], up ? "true" : "false");
            if (up) any = 1;
        }
        snprintf(reply + o, sizeof reply - (size_t)o, "],\"module\":{\"enabled\":%s}}}", any ? "true" : "false");
        put_reply(out, cap, reply);
        ok = 1;
    }
    free(st);
    return ok;
}

static int act_wifi_status(char *out, size_t cap)
{
    static const char *const bands[] = { "2g", "5g", "6g" };
    char *st = malloc(REPLY_MAX), reply[1024];
    int o, ok = 0;
    if (!st) return 0;
    if (own_wifi_status_recent(st, REPLY_MAX, own_wifi_max_age())) {
        ok = act_own_wifi_status(st, out, cap);
    } else if (ubus_call("network.wireless", "status", NULL, st, REPLY_MAX)) {
        const char *p = st, *radio;
        char rname[32];
        o = snprintf(reply, sizeof reply, "{\"ok\":true,\"result\":{");
        for (int n = 0; (radio = jnext(&p, rname, sizeof rname)) != NULL; ) {
            const char *ifs = jfind(radio, "interfaces"), *ip = ifs, *it;
            char b[8], ssid[64], key[64], es[140], ek[140], mode[12];
            int bi = -1;
            jstr(jpath(radio, "config", "band", NULL), b, sizeof b);
            for (int i = 0; i < 3; i++) if (!strcmp(b, bands[i])) bi = i;
            if (bi < 0) continue;
            while (ifs && (it = jnext(&ip, NULL, 0)) != NULL) {
                const char *cfg = jfind(it, "config");
                jstr(jfind(cfg, "mode"), mode, sizeof mode);
                if (strcmp(mode, "ap")) continue;
                jstr(jfind(cfg, "ssid"), ssid, sizeof ssid);
                jstr(jfind(cfg, "key"), key, sizeof key);
                jesc(ssid, es, sizeof es);
                jesc(key, ek, sizeof ek);
                o += snprintf(reply + o, sizeof reply - (size_t)o, "%s\"main_%s\":{\"ssid\":\"%s\",\"key\":\"%s\"}", n++ ? "," : "", bands[bi], es, ek);
                break;
            }
            if ((size_t)o >= sizeof reply - 300) break;
        }
        snprintf(reply + o, sizeof reply - (size_t)o, "}}");
        put_reply(out, cap, reply);
        ok = 1;
    }
    free(st);
    return ok;
}

int datad_control(const char *action, const char *params_json,
                  char *out, size_t cap, int timeout_ms)
{
    const char *params = params_json && params_json[0] ? params_json : "{}";
    char args[512], reply[512];
    int ok = 0;
    (void)timeout_ms;

    if (out && cap) out[0] = 0;
    if (!action) return 0;
    if (!strcmp(action, "wifi.state")) return act_wifi_state(out, cap);
    if (!strcmp(action, "wifi.status")) return act_wifi_status(out, cap);

    if (!strncmp(action, "wifi.", 5) || !strcmp(action, "nfc.set")) {
        g_wifi_fast_until = mono_ms() + 20000;
        own_wifi_forget();
    }
    if (!strncmp(action, "ota.", 4)) g_ota_fast_until = mono_ms() + 600000;   /* the updater at work: watched closely */
    if (!strcmp(action, "wifi.set_module")) {
        char *st = malloc(REPLY_MAX);
        int on = jbool(jfind(params, "enabled"), 1);
        reply[0] = 0;
        if (st && own_wifi_ask(st, REPLY_MAX)) {
            snprintf(args, sizeof args, "{\"enabled\":%s}", on ? "true" : "false");
            ok = ubus_call_wait(OWNWIFI, "set", args, reply, sizeof reply, 10) && own_ok(reply);
            own_wifi_forget();
            free(st);
            if (reply[0]) { put_reply(out, cap, reply); return ok; }
            put_reply(out, cap, ok ? "{\"ok\":true}" : "{\"ok\":false}");
            return ok;
        } else ok = ubus_call("network.wireless", on ? "up" : "down", NULL, reply, sizeof reply);
        free(st);
    } else if (!strcmp(action, "wifi.radio.set")) {
        char band[8], name[32], esc[40], *st = malloc(REPLY_MAX);
        jstr(jfind(params, "band"), band, sizeof band);
        reply[0] = 0;
        if (st && own_wifi_ask(st, REPLY_MAX)) {
            ok = own_wifi_radio_set(st, band, jbool(jfind(params, "enabled"), 1), reply, sizeof reply);
            own_wifi_forget();
            free(st);
            if (reply[0]) { put_reply(out, cap, reply); return ok; }
            put_reply(out, cap, ok ? "{\"ok\":true}" : "{\"ok\":false}");
            return ok;
        } else if (st && ubus_call("network.wireless", "status", NULL, st, REPLY_MAX) && radio_of_band(st, band, name, sizeof name, NULL)) {
            jesc(name, esc, sizeof esc);
            snprintf(args, sizeof args, "{\"radio\":\"%s\"}", esc);
            ok = ubus_call("network.wireless", jbool(jfind(params, "enabled"), 1) ? "up" : "down", args, reply, sizeof reply);
        }
        free(st);
    } else if (!strcmp(action, "wifi.config.set")) {
        reply[0] = 0;
        ok = ubus_call_wait(OWNWIFI, "set", params, reply, sizeof reply, 10) && own_ok(reply);
        own_wifi_forget();
        g_wifi_fast_until = mono_ms() + 20000;   /* the pages (and the QR code) show the new name and password soon */
        if (reply[0]) { put_reply(out, cap, reply); return ok; }
    } else if (!strcmp(action, "nfc.set")) {
        /* the NFC switch of the own service, alone (the access points stay up, only the tag is written); nothing
         * where the service has no such switch */
        char *st = malloc(REPLY_MAX);
        if (st && own_wifi_ask(st, REPLY_MAX) && jfind(st, "nfc")) {
            snprintf(args, sizeof args, "{\"nfc\":%s}", jbool(jfind(params, "enabled"), 1) ? "true" : "false");
            ok = ubus_call(OWNWIFI, "set", args, reply, sizeof reply) && own_ok(reply);
        }
        free(st);
    } else if (!strcmp(action, "device.reboot")) {
        ok = ubus_call("system", "reboot", NULL, reply, sizeof reply);
    } else if (!strcmp(action, "device.poweroff")) {
        /* procd has no call that powers off.  With outside power the power management chip starts the device again at
         * once, through the bootloader's charging screen: a restart instead (asked at this moment, from the hardware
         * service, else the charger input itself; when neither can tell, a restart too, as the hardware service does).
         * DEVUI_POWEROFF names another program (tests). */
        char *st = malloc(REPLY_MAX);
        int ext = -1;
        char pp[256];
        FILE *fp;
        if (st && ubus_call(HW, "status", NULL, st, REPLY_MAX)) {
            const char *c = jfind(st, "charger");
            if (jbool(jfind(c, "available"), 0)) ext = jbool(jfind(c, "online"), 0);
        }
        free(st);
        if (ext < 0 && (fp = fopen(psy_path(pp, sizeof pp, "usb", "online"), "r"))) { ext = fgetc(fp) == '1'; fclose(fp); }
        if (ext != 0) {
            /* with outside power: the power-off charging mode (u60pro-charge enter); a restart where that program
             * is missing.  DEVUI_CHARGE_CMD names another program (tests). */
            const char *chg = getenv("DEVUI_CHARGE_CMD");
            if (!chg || !chg[0]) chg = "/usr/sbin/u60pro-charge";
            if (access(chg, X_OK) == 0) {
                char cmd[256];
                snprintf(cmd, sizeof cmd, "'%s' enter >/dev/null 2>&1 &", chg);
                char *argv[] = { "/bin/sh", "-c", cmd, NULL };
                ok = run_capture(argv, NULL, 0, 3000) == 0;
            } else ok = ubus_call("system", "reboot", NULL, reply, sizeof reply);
        } else {
            const char *prog = getenv("DEVUI_POWEROFF");
            char *argv[] = { (char *)(prog && prog[0] ? prog : "poweroff"), NULL };
            ok = run_capture(argv, NULL, 0, 5000) == 0;
        }
    } else if (!strcmp(action, "power.direct_supply.set")) {
        ok = uci_set("u60pro.battery.charge_mode", jbool(jfind(params, "enabled"), 0) ? "bypass" : "normal") &&
             uci_commit("u60pro") && ubus_call(HW, "reload", NULL, reply, sizeof reply);
    } else if (!strcmp(action, "usb.dir.set")) {
        /* our own: which way the USB network goes (u60pro.usb set {dir}: out or in) */
        char dir[8];
        jstr(jfind(params, "dir"), dir, sizeof dir);
        if (!strcmp(dir, "in") || !strcmp(dir, "out")) {
            snprintf(args, sizeof args, "{\"dir\":\"%s\"}", dir);
            ok = ubus_call("u60pro.usb", "set", args, reply, sizeof reply) && own_ok(reply);
        }
    } else if (!strcmp(action, "usb.net.set")) {
        /* our own: the network function for the kind of host that is there (for both kinds while none is) */
        char mode[8], host[12], *st = malloc(REPLY_MAX);
        jstr(jfind(params, "mode"), mode, sizeof mode);
        host[0] = 0;
        if (st && ubus_call("u60pro.usb", "status", NULL, st, REPLY_MAX)) jstr(jfind(st, "host"), host, sizeof host);
        free(st);
        if (!strcmp(mode, "ncm") || !strcmp(mode, "rndis") || !strcmp(mode, "ecm")) {
            if (!strcmp(host, "windows")) snprintf(args, sizeof args, "{\"win\":\"%s\"}", mode);
            else if (!strcmp(host, "other")) snprintf(args, sizeof args, "{\"other\":\"%s\"}", mode);
            else snprintf(args, sizeof args, "{\"win\":\"%s\",\"other\":\"%s\"}", mode, mode);
            ok = ubus_call("u60pro.usb", "set", args, reply, sizeof reply) && own_ok(reply);
        }
    } else if (!strcmp(action, "tf.card.set") && !strcmp(ubus_model_tag(), "MU5252")) {
        /* TOPFLOW: an external module onto the tray's SIM (0) or the built-in card (1): topflow card {id, slot} */
        long id = jlong(jfind(params, "id"), 0), slot = jlong(jfind(params, "slot"), -1);
        if ((id == 1 || id == 2) && (slot == 0 || slot == 1)) {
            snprintf(args, sizeof args, "{\"id\":%ld,\"slot\":%ld}", id, slot);
            ok = ubus_call("topflow", "card", args, reply, sizeof reply) && own_ok(reply);
        }
    } else if (!strcmp(action, "tf.mode.set") && !strcmp(ubus_model_tag(), "MU5252")) {
        /* TOPFLOW: an external module's work mode (0 data, 1 sms, 2 off): topflow module {id, action} */
        long id = jlong(jfind(params, "id"), 0), mv = jlong(jfind(params, "mode"), -1);
        static const char *const acts[3] = { "mode-data", "mode-sms", "mode-off" };
        if ((id == 1 || id == 2) && mv >= 0 && mv <= 2) {
            snprintf(args, sizeof args, "{\"id\":%ld,\"action\":\"%s\"}", id, acts[mv]);
            ok = ubus_call("topflow", "module", args, reply, sizeof reply) && own_ok(reply);
        }
    } else if ((!strcmp(action, "ota.update") || !strcmp(action, "ota.check")) && !strcmp(ubus_model_tag(), "MU5252")) {
        /* TOPFLOW: the web page's own calls (tf-ota install: download, the other slot, restart; tf-ota check) */
        ok = ubus_call("topflow", !strcmp(action, "ota.update") ? "ota_install" : "ota_check", NULL, reply, sizeof reply) &&
             own_ok(reply);
    } else if (!strcmp(action, "ota.update") || !strcmp(action, "ota.apply") || !strcmp(action, "ota.check")) {
        /* our own: the updater installs in the background, apply restarts into what it installed */
        ok = ubus_call("u60pro.ota", action + 4, NULL, reply, sizeof reply) && own_ok(reply);
    } else if (!strcmp(action, "device.factory_reset")) {
        /* our own: the hardware service marks the settings overlay to be emptied at the next start and restarts; it
         * refuses while a firmware is being installed or tried out ({"ok":false,"code":..}).  The vendor's
         * power_reset event is never sent. */
        reply[0] = 0;
        ok = ubus_call_wait(HW, "factory_reset", NULL, reply, sizeof reply, 10) && jbool(jfind(reply, "ok"), 0);
        put_reply(out, cap, ok ? "{\"ok\":true}" : reply[0] ? reply : "{\"ok\":false}");
        return ok;
    } else if (!strcmp(action, "powerbank.set")) {
        snprintf(args, sizeof args, "{\"enabled\":%s}", jbool(jfind(params, "enabled"), 0) ? "true" : "false");
        ok = ubus_call(HW, "powerbank", args, reply, sizeof reply) && own_ok(reply);
    } else if (!strcmp(action, "screen.save")) {
        /* our own: u60pro.screen (data_screen_settings_save) */
        long b = jlong(jfind(params, "brightness"), -1), t = jlong(jfind(params, "timeout"), -1);
        char v[24];
        ok = 1;
        if (b >= 1) { snprintf(v, sizeof v, "%ld", b); ok &= uci_set("u60pro.screen.brightness", v); }
        if (t >= 0) { snprintf(v, sizeof v, "%ld", t); ok &= uci_set("u60pro.screen.timeout", v); }
        ok &= uci_commit("u60pro");
    } else if (!strcmp(action, "state.set_interval")) {
        long ms = jlong(jfind(params, "milliseconds"), 0);
        if (ms >= 200 && ms <= 60000) {
            g_interval_ms = (int)ms;
            g_wake_kick = 1;   /* the new interval from now, not after the rest of the old one */
            ok = 1;
        }
    } else if (!strncmp(action, "network.", 8) || !strncmp(action, "sms.", 4) ||
               !strncmp(action, "neighbor.", 9) || !strncmp(action, "qos.", 4) || !strncmp(action, "band.", 5) ||
               !strncmp(action, "sim.", 4) || !strncmp(action, "usage.", 6) || !strncmp(action, "cell.", 5)) {
        /* the modem's business: handed to the modem service as it is (the network mode under its name there) */
        char esc[64], mode[16];
        if (!strcmp(action, "network.set_mode")) {
            jstr(jfind(params, "mode"), mode, sizeof mode);
            params = !strcmp(mode, "WL_AND_5G") || !strcmp(mode, "4G_AND_5G") ? "{\"mode\":\"auto\"}" :
                     !strcmp(mode, "Only_5G") ? "{\"mode\":\"nr\"}" :
                     !strcmp(mode, "Only_LTE") ? "{\"mode\":\"lte\"}" :
                     !strcmp(mode, "LTE_AND_5G") ? "{\"mode\":\"nsa\"}" : params;
        }
        jesc(action, esc, sizeof esc);
        if (snprintf(args, sizeof args, "{\"action\":\"%s\",\"params\":%s}", esc, params) < (int)sizeof args)
            /* sending a message or checking a PIN waits for the modem and the SIM */
            ok = ubus_call_wait(CELL, "control", args, reply, sizeof reply,
                                !strncmp(action, "sms.", 4) || !strncmp(action, "sim.", 4) ? 30 :
                                !strcmp(action, "network.set_mode") ? 15 : 2);
        if (ok) put_reply(out, cap, reply);
        return ok;
    } else if (!strcmp(action, "aggregation.set") && !strcmp(ubus_model_tag(), "MU5252")) {
        /* TOPFLOW: the aggregation switch of the device layer (tf-hw agg) */
        snprintf(args, sizeof args, "{\"enabled\":%s}", jbool(jfind(params, "enabled"), 0) ? "true" : "false");
        ok = ubus_call("topflow", "agg", args, reply, sizeof reply) && own_ok(reply);
    } else if (!strcmp(action, "cooling.fan.set_mode") && !strcmp(ubus_model_tag(), "MU5252")) {
        /* TOPFLOW: always_on = full speed; custom = the user's curve (tf-hw fan curve: the saved points, else
         * zwrt-datad's default); automatic = the thermal zone's steps */
        char m[16] = "";
        jstr(jfind(params, "mode"), m, sizeof m);
        snprintf(args, sizeof args, "%s", !strcmp(m, "always_on") ? "{\"mode\":\"manual\",\"pwm\":255}" :
                 !strcmp(m, "custom") ? "{\"mode\":\"curve\"}" : "{\"mode\":\"auto\"}");
        ok = ubus_call("topflow", "fan", args, reply, sizeof reply) && own_ok(reply);
    } else if (!strcmp(action, "ambient_light.set") && !strcmp(ubus_model_tag(), "MU5252")) {
        /* TOPFLOW: the ambient light sensor on / off (tf-hw als) */
        int on = jbool(jfind(params, "enabled"), 0);
        snprintf(args, sizeof args, "{\"enabled\":%s}", on ? "true" : "false");
        ok = ubus_call("topflow", "als", args, reply, sizeof reply) && own_ok(reply);
        if (ok) {
            /* the new state at once: the screen goes dark right after switching the sensor off, and a dark screen
             * takes no sample that would read it back - the screen would see "on" and ask again every few seconds */
            pthread_mutex_lock(&g_lock);
            g_live.als_enabled = on;
            if (!on) g_live.als_lux = -1;
            g_als_gen++;
            g_als_on = on;
            pthread_mutex_unlock(&g_lock);
            if (on) g_wake_kick = 1;   /* the first lux now, not after the rest of a long interval */
        }
    } else if (!strcmp(action, "cooling.liquid.set_mode") && !strcmp(ubus_model_tag(), "MU5252")) {
        /* TOPFLOW: the piezo pump (tf-hw liquid): automatic = the thermal zones, low / high = fixed */
        char m[16] = "";
        jstr(jfind(params, "mode"), m, sizeof m);
        if (strcmp(m, "automatic") && strcmp(m, "low") && strcmp(m, "high")) return 0;
        snprintf(args, sizeof args, "{\"mode\":\"%s\"}", !strcmp(m, "automatic") ? "auto" : m);
        ok = ubus_call("topflow", "liquid", args, reply, sizeof reply) && own_ok(reply);
    } else {
        fprintf(stderr, "data: action %s has no counterpart on this system\n", action);
        return 0;
    }
    put_reply(out, cap, ok ? "{\"ok\":true}" : "{\"ok\":false}");
    return ok;
}

struct job {
    char *action, *params, *service, *method;
};

/* the answer to the last message or SIM action, for the page to tell */
static pthread_mutex_t g_res_lock = PTHREAD_MUTEX_INITIALIZER;
static int  g_res_new, g_res_ok;
static char g_res_action[32], g_res_err[128];

int datad_job_result(char *action, size_t acap, int *ok, char *err, size_t ecap)
{
    int n;
    pthread_mutex_lock(&g_res_lock);
    n = g_res_new;
    if (n) {
        if (action && acap) snprintf(action, acap, "%s", g_res_action);
        if (ok) *ok = g_res_ok;
        if (err && ecap) snprintf(err, ecap, "%s", g_res_err);
        g_res_new = 0;
    }
    pthread_mutex_unlock(&g_res_lock);
    return n;
}

/* Marking a message read: the answer is checked (the call failing or {"ok": false}); a failure is logged
 * and the mark sent again after 1, 2 and 4 s (DEVUI_SMS_RETRY_MS: the first wait in milliseconds).  The page
 * keeps the message read meanwhile; the modem service keeps its own read marks across a restart. */
static void mark_read_job(const char *params)
{
    const char *e = getenv("DEVUI_SMS_RETRY_MS");
    long wait_ms = e && atol(e) > 0 ? atol(e) : 1000;
    for (int t = 1; ; t++) {
        char out[512] = "", err[96] = "";
        int ok = datad_control("sms.mark_read", params, out, sizeof out, DEVUI_UBUS_TIMEOUT_MS) && own_ok(out);
        if (ok) {
            if (t > 1) fprintf(stderr, "data: sms.mark_read %s done on try %d\n", params, t);
            return;
        }
        jstr(jfind(out, "error"), err, sizeof err);
        fprintf(stderr, "data: sms.mark_read %s failed (try %d of 4): %s\n", params, t, err[0] ? err : "no answer");
        if (t >= 4) return;
        struct timespec ts = { wait_ms / 1000, (wait_ms % 1000) * 1000000L };
        nanosleep(&ts, NULL);
        wait_ms *= 2;
    }
}

static void *job_main(void *arg)
{
    struct job *j = arg;
    char reply[512];
    if (j->action && !strcmp(j->action, "sms.mark_read")) mark_read_job(j->params ? j->params : "{}");
    else if (j->action && (!strcmp(j->action, "sms.send") || !strcmp(j->action, "sms.delete") ||
                           !strncmp(j->action, "sim.", 4) || !strcmp(j->action, "wifi.config.set") ||
                           !strcmp(j->action, "wifi.set_module") || !strcmp(j->action, "wifi.radio.set") ||
                           !strcmp(j->action, "tf.card.set") || !strcmp(j->action, "tf.mode.set") ||
                           !strcmp(j->action, "nfc.set") || !strcmp(j->action, "network.set_mode") ||
                           !strcmp(j->action, "device.factory_reset"))) {
        char out[1024] = "";
        int ok = datad_control(j->action, j->params, out, sizeof out, DEVUI_UBUS_TIMEOUT_MS);
        int err_only = !strcmp(j->action, "wifi.set_module") || !strcmp(j->action, "wifi.radio.set") ||
                       !strcmp(j->action, "nfc.set") || !strcmp(j->action, "network.set_mode");
        ok = ok && own_ok(out);
        if (!err_only || !ok) {
            pthread_mutex_lock(&g_res_lock);
            g_res_new = 1;
            g_res_ok = ok;
            snprintf(g_res_action, sizeof g_res_action, "%s", j->action);
            g_res_err[0] = 0;
            if (!ok) jstr(jfind(out, !strcmp(j->action, "device.factory_reset") ? "code" : "error"), g_res_err, sizeof g_res_err);
            pthread_mutex_unlock(&g_res_lock);
        }
        if (!ok) fprintf(stderr, "data: %s failed: %s\n", j->action, g_res_err[0] ? g_res_err : "no answer");
    } else if (j->action) (void)datad_control(j->action, j->params, NULL, 0, DEVUI_UBUS_TIMEOUT_MS);
    else if (!ubus_call(j->service, j->method, j->params, reply, sizeof reply))
        fprintf(stderr, "data: ubus call %s %s failed\n", j->service, j->method);
    free(j->action); free(j->params); free(j->service); free(j->method);
    free(j);
    return NULL;
}

static void job_start(const char *action, const char *params, const char *service, const char *method)
{
    struct job *j = calloc(1, sizeof *j);
    pthread_t t;
    pthread_attr_t attr;
    if (!j) return;
    if (action) j->action = strdup(action);
    if (params) j->params = strdup(params);
    if (service) j->service = strdup(service);
    if (method) j->method = strdup(method);
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &attr, job_main, j) != 0) {
        free(j->action); free(j->params); free(j->service); free(j->method);
        free(j);
    }
    pthread_attr_destroy(&attr);
}

/* The fallback commands of the pages are the vendor firmware's (ifconfig on its
 * interface names, zwrt_bsp calls); they are never run here. */
void datad_control_async(const char *action, const char *params_json,
                         const char *fallback_cmd)
{
    (void)fallback_cmd;
    job_start(action, params_json, NULL, NULL);
}

void datad_ubus_call_async(const char *service, const char *method,
                           const char *args_json, const char *fallback_cmd)
{
    (void)fallback_cmd;
    job_start(NULL, args_json, service, method);
}
