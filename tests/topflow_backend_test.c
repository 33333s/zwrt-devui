/*
 * topflow_backend_test.c - src/data_ubus.c on a TOPFLOW (MU5252): the model from
 * the model file, the external modules / aggregation / fan from the "topflow"
 * object, and the aggregation and fan commands going to it; nothing asked while the
 * screen is dark, the sensor's state at once, the U60-only services never asked.
 *
 * tests/run_host_tests.sh builds and runs it with DEVUI_UBUS, DEVUI_UCI,
 * MOCK_LOG, MOCK_STATE, MOCK_TOPFLOW and DEVUI_MODEL_FILE (a file "MU5252") set.
 *
 * SPDX-License-Identifier: MIT
 */
#include "data.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fails, checks;
#define CHECK(cond) do { checks++; if (!(cond)) { fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_STR(a, b) do { checks++; if (strcmp((a), (b))) { fails++; fprintf(stderr, "FAIL %s:%d: %s is \"%s\", want \"%s\"\n", __FILE__, __LINE__, #a, (a), (b)); } } while (0)

static int logged(const char *needle)
{
    const char *path = getenv("MOCK_LOG");
    char line[512];
    FILE *fp = path ? fopen(path, "r") : NULL;
    int found = 0;
    if (!fp) return 0;
    while (fgets(line, sizeof line, fp))
        if (strstr(line, needle)) found = 1;
    fclose(fp);
    return found;
}

static int count_logged(const char *needle)
{
    const char *path = getenv("MOCK_LOG");
    char line[512];
    FILE *fp = path ? fopen(path, "r") : NULL;
    int n = 0;
    if (!fp) return 0;
    while (fgets(line, sizeof line, fp))
        if (strstr(line, needle)) n++;
    fclose(fp);
    return n;
}

/* waits (up to max_ms) until the log has not grown for quiet_ms: the sample round under way is over */
static void settle(const char *needle, int quiet_ms, int max_ms)
{
    int n = count_logged(needle), still = 0, t = 0;
    while (still < quiet_ms && t < max_ms) {
        int m;
        usleep(50000);
        t += 50;
        m = count_logged(needle);
        if (m == n) still += 50;
        else { n = m; still = 0; }
    }
}

/* waits (up to max_ms) for the sensor state the samples report */
static int als_wait(long lux, int enabled, int max_ms)
{
    int t = 0, on = -2;
    while (t < max_ms) {
        if (data_ambient_light(&on) == lux && on == enabled) return 1;
        usleep(50000);
        t += 50;
    }
    return 0;
}

int main(void)
{
    static devui_data_t d;
    char out[256];

    setenv("DEVUI_UBUS_WARMUP_MS", "300", 1);
    CHECK(data_backend_init() == 1);
    CHECK(data_backend_poll(0) == 1);
    CHECK(data_backend_commit_latest() == 1);
    CHECK(data_refresh(&d) == 1);
    CHECK_STR(data_model_tag(), "MU5252");
    CHECK_STR(d.model_tag, "MU5252");

    /* the built-in modem (u60pro.cell) as "5G" first, then the external modules by the device's names
     * (V3E2 = 4G1, V3E1 = 4G2), 4G1 before 4G2 */
    CHECK(d.modem_n == 3);
    CHECK_STR(d.modem[0].id, "5G");
    CHECK_STR(d.modem[0].oper, d.operator_name);
    CHECK_STR(d.modem[0].sim_state, d.sim_state);
    CHECK(d.modem[0].bars == d.bars);
    CHECK_STR(d.modem[1].id, "4G1");
    CHECK_STR(d.modem[1].sim_state, "searching");
    CHECK(d.modem[1].bars == 0);
    CHECK_STR(d.modem[2].id, "4G2");
    CHECK_STR(d.modem[2].oper, "CMHK");
    CHECK_STR(d.modem[2].type, "LTE");
    CHECK_STR(d.modem[2].wwan, "10.107.192.140");
    CHECK_STR(d.modem[2].sim_state, "ready");
    CHECK(d.modem[2].bars == 4);

    /* aggregation: lanes from the client's status file (one down), one path from the outer-path list only */
    CHECK(d.agg_present == 1 && d.agg_enabled == 1 && d.agg_online == 1);
    CHECK_STR(d.agg_state, "online");
    CHECK(d.agg_paths == 3 && d.agg_paths_online == 2 && d.agg_path_n == 3);
    CHECK_STR(d.agg_path[0].label, "4G2");
    CHECK(d.agg_path[0].online == 1);
    CHECK(d.agg_path[0].latency_ms > 34.9 && d.agg_path[0].latency_ms < 35.1);
    CHECK(d.agg_path[0].loss_pct > 0.32 && d.agg_path[0].loss_pct < 0.34);
    CHECK_STR(d.agg_path[1].label, "4G1");
    CHECK(d.agg_path[1].online == 0 && d.agg_path[1].latency_ms < 0);
    CHECK_STR(d.agg_path[2].label, "ETH");
    CHECK(d.agg_path[2].online == 1 && d.agg_path[2].latency_ms < 0);

    /* the fan: manual at 255 = always on; the hottest zone */
    CHECK(d.cool_present == 1);
    CHECK_STR(d.fan_mode, "always_on");
    CHECK(d.fan_pct == 100);
    CHECK(d.fan_temp == 47);

    /* the liquid cooling: automatic, the pump at level 1 of 2 */
    CHECK_STR(d.liquid_mode, "automatic");
    CHECK(d.liquid_active == 1 && d.liquid_pct == 50);

    /* the ambient light sensor: on, 120 lux */
    {
        int on = -2;
        CHECK(data_ambient_light(&on) == 120 && on == 1);
    }

    /* commands */
    CHECK(datad_control("ambient_light.set", "{\"enabled\":true}", out, sizeof out, 2000) == 1);
    CHECK(logged("topflow als {\"enabled\":true}"));
    CHECK(datad_control("cooling.liquid.set_mode", "{\"mode\":\"high\"}", out, sizeof out, 2000) == 1);
    CHECK(logged("topflow liquid {\"mode\":\"high\"}"));
    CHECK(datad_control("cooling.liquid.set_mode", "{\"mode\":\"automatic\"}", out, sizeof out, 2000) == 1);
    CHECK(logged("topflow liquid {\"mode\":\"auto\"}"));
    CHECK(datad_control("aggregation.set", "{\"enabled\":false}", out, sizeof out, 2000) == 1);
    CHECK(logged("topflow agg {\"enabled\":false}"));
    CHECK(datad_control("cooling.fan.set_mode", "{\"mode\":\"always_on\"}", out, sizeof out, 2000) == 1);
    CHECK(logged("topflow fan {\"mode\":\"manual\",\"pwm\":255}"));
    CHECK(datad_control("cooling.fan.set_mode", "{\"mode\":\"custom\"}", out, sizeof out, 2000) == 1);
    CHECK(logged("topflow fan {\"mode\":\"auto\"}"));

    /* the U60 Pro's own services (USB function, updater, slots) are not in the TOPFLOW image: never asked */
    CHECK(count_logged("u60pro.usb ") == 0);
    CHECK(count_logged("u60pro.ota ") == 0);
    CHECK(count_logged("u60pro.slot ") == 0);

    /* the screen dark: the device layer and the modem are not asked; switching the sensor off is seen at once (no
     * sample reads it back while dark); lit again: a sample at once */
    {
        int n0, n1, on = -2;
        data_backend_set_awake(0);
        settle("system info", 1500, 8000);   /* the round under way finishes */
        n0 = count_logged("topflow status");
        n1 = count_logged("u60pro.cell status");
        CHECK(datad_control("ambient_light.set", "{\"enabled\":false}", out, sizeof out, 2000) == 1);
        CHECK(data_ambient_light(&on) < 0 && on == 0);
        usleep(2200000);
        CHECK(count_logged("topflow status") == n0);
        CHECK(count_logged("u60pro.cell status") == n1);
        data_backend_set_awake(1);
        settle("system info", 1500, 8000);
        CHECK(count_logged("topflow status") > n0);   /* lit again: a sample at once */
        CHECK(data_ambient_light(&on) < 0 && on == 0);   /* the device layer says off as well */
        CHECK(datad_control("ambient_light.set", "{\"enabled\":true}", out, sizeof out, 2000) == 1);
        CHECK(als_wait(120, 1, 5000));   /* on again: the first lux comes at once (a sample kicked off) */
    }

    /* refresh stopped (half a minute): with the sensor on the backlight still follows within a second; off again,
     * the half minute applies */
    {
        int n0;
        CHECK(datad_control("state.set_interval", "{\"milliseconds\":30000}", out, sizeof out, 2000) == 1);
        CHECK(datad_control("ambient_light.set", "{\"enabled\":true}", out, sizeof out, 2000) == 1);
        usleep(1500000);
        n0 = count_logged("topflow status");
        usleep(4500000);
        CHECK(count_logged("topflow status") >= n0 + 3);   /* a round about every second (none in 30 s otherwise) */
        CHECK(datad_control("ambient_light.set", "{\"enabled\":false}", out, sizeof out, 2000) == 1);
        settle("system info", 1500, 8000);   /* the wait under way (at most a second) and its round */
        n0 = count_logged("topflow status");
        usleep(2500000);
        CHECK(count_logged("topflow status") == n0);
    }

    printf("topflow backend: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
