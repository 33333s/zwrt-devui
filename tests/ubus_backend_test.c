/*
 * ubus_backend_test.c - src/data_ubus.c against tests/mock_ubus.sh and mock_uci.sh.
 *
 * tests/run_host_tests.sh builds and runs it with DEVUI_UBUS, DEVUI_UCI,
 * DEVUI_DHCP_LEASES, MOCK_LOG, MOCK_STATE and MOCK_UCI set.
 *
 * SPDX-License-Identifier: MIT
 */
#include "data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

static void touch_state(const char *suffix, int on)
{
    char flag[512];
    FILE *fp;
    snprintf(flag, sizeof flag, "%s.%s", getenv("MOCK_STATE"), suffix);
    if (!on) { unlink(flag); return; }
    if ((fp = fopen(flag, "w"))) fclose(fp);
}

int main(void)
{
    static devui_data_t d;
    char reply[1024];
    int b = 0, t = 0;

    setenv("DEVUI_UBUS_WARMUP_MS", "300", 1);
    CHECK(data_backend_init() == 1);
    CHECK(data_backend_poll(0) == 1);
    CHECK(data_backend_commit_latest() == 1);
    CHECK(data_refresh(&d) == 1);
    CHECK(d.valid == 1);
    CHECK_STR(data_model_tag(), "MU5250");

    /* battery and charger: u60pro.hw */
    CHECK(d.bat_percent == 62);
    CHECK(d.bat_temp == 31);
    CHECK(d.charging == 1);
    CHECK(d.charger_connect == 1);
    CHECK(d.bat_uv == 3912000 && d.bat_ua == 412000);
    CHECK(d.chg_uv == 8900000 && d.chg_ua == 1850000);
    CHECK(d.dps == 0);
    CHECK(d.cpu_temp == 41);

    /* system: procd */
    CHECK_STR(d.model, "ZTE U60 Pro (MU5250)");
    CHECK_STR(d.fw, "OpenWrt 25.12.6 r33311");
    CHECK(d.uptime == 93784);
    CHECK_STR(d.sw_version, "mu5250-openwrt-2026-11-12");   /* the release name, the build id where there is none */

    /* the firmware updater: u60pro.ota */
    CHECK_STR(d.ota_state, "available");
    CHECK_STR(d.ota_new, "mu5250-openwrt-2026-11-13");
    CHECK_STR(d.ota_pending, "");
    {   /* asked once a minute, not every fifth round (each answer costs the device a few hundred processes) */
        int n0 = count_logged("u60pro.ota status");
        usleep(5500000);
        CHECK(count_logged("u60pro.ota status") == n0);
    }
    CHECK_STR(d.net_select, "Only_5G");           /* "nr" of the modem service */   /* the firmware build of the running image */

    /* the USB port: the network function (u60pro.usb) and reverse charging (u60pro.hw) */
    CHECK(d.usbnet_present == 1 && d.usbnet_busy == 0);
    CHECK_STR(d.usbnet_mode, "rndis");
    CHECK_STR(d.usbnet_host, "windows");
    CHECK(d.usb_pb_present == 1 && d.usb_pb_on == 0);
    CHECK(d.usb_pb_blocked == 0);                 /* a service without the field: as before */
    CHECK_STR(d.usbnet_dir, "in");                /* the direction and the uplink of the USB network */
    CHECK(d.usb_uplink == 1 && d.usb_uplink_up == 1);
    CHECK_STR(d.usb_uplink_ip, "192.168.8.100");
    CHECK(d.mem_total == 1700000000L && d.mem_avail == 1190000000L && d.mem_used_pct == 30);

    /* the uplink is the IPv4 default route (not the IPv6 one of a lower metric), counted on its layer 3 device */
    CHECK_STR(d.wan_status, "connected");
    CHECK(logged("network.device status {\"name\":\"rmnet_data0\"}"));
    CHECK(d.rx_bytes >= 5000000000L);
    CHECK(d.rx_speed > 0 && d.tx_speed > 0);
    CHECK_STR(d.dhcp_ip, "192.168.25.1");
    CHECK_STR(d.dhcp_start, "192.168.25.100");
    CHECK_STR(d.dhcp_limit, "150");
    CHECK_STR(d.dhcp_leasetime, "43200");   /* 12h in UCI */

    /* Wi-Fi: the access point of the radio that is up, not the station on it */
    CHECK(d.wifi_enabled == 1);
    CHECK_STR(d.wifi_ssid, "U60Pro \"5G\"");
    CHECK_STR(d.wifi_key, "key-5g");
    CHECK_STR(d.wifi_enc, "sae-mixed");
    CHECK(logged("iwinfo assoclist {\"device\":\"wlan1\"}"));
    CHECK(!logged("\"device\":\"wlan0\""));

    /* clients: the leases file and the stations */
    CHECK(d.clients_total == 3 && d.clients_wifi == 2 && d.clients_lan == 1);
    CHECK(d.client_n == 3);
    CHECK_STR(d.client[0].name, "phone");
    CHECK_STR(d.client[0].ip, "192.168.25.120");
    CHECK_STR(d.client[2].name, "");

    /* cellular: u60pro.cell */
    CHECK_STR(d.net_type, "5G SA");
    CHECK_STR(d.operator_name, "China Mobile");
    CHECK(d.bars == 4 && d.mcc == 460 && d.mnc == 0);
    CHECK_STR(d.nr_band, "n78");
    CHECK(d.nr_rsrp == -88 && d.nr_rsrq == -11 && d.nr_pci == 428 && d.nr_channel == 627264);
    CHECK_STR(d.nr_snr, "17.5");
    CHECK_STR(d.nr_bw, "100");
    CHECK(d.lte_rsrp == -93);
    CHECK(!strncmp(d.lteca, "0,57,0,B3,1300,20,0,-93,-9,", 27));
    CHECK(d.sms_n == 2 && d.sms_unread == 1 && d.sms[0].id == 100003 && d.sms[0].unread && !d.sms[1].unread);
    CHECK_STR(d.sms[0].num, "10086");
    CHECK_STR(d.sms[0].date, "11-12 23:18");
    CHECK_STR(d.sms[0].text, "余额 12.50");
    CHECK(d.sms[1].id == 200001 && strlen(d.sms[1].date) == 11);
    /* every JSON escape decoded: \r\n a CR LF (not a literal r), a surrogate pair one 4-byte emoji, \b \f \" \\ \/,
     * a lone high surrogate U+FFFD */
    CHECK_STR(d.sms[1].text, "hello\r\n----r\r\n\xF0\x9F\x98\x80\b\f\"q\"\\/\xEF\xBF\xBD\xE4\xBD\xA0");
    CHECK_STR(d.sim_state, "pin");
    CHECK(d.sim_pin_retries == 3 && d.sim_puk_retries == 10);
    CHECK(d.usage_ok && d.usage_rx > 18.7e9 && d.usage_tx > 1.28e9);
    CHECK_STR(d.usage_since, "2026-11-01");
    CHECK(d.usage_today_ok && d.usage_today_rx == 734003200.0 && d.usage_today_tx == 52428800.0);   /* u60pro-cell r38 */
    CHECK_STR(d.lte_bands, "1,3,8");
    CHECK_STR(d.lte_bands_all, "1,3,5,8,28,41");
    CHECK(d.neighbor_n == 2 && !strcmp(d.neighbor[0].rat, "LTE") && d.neighbor[0].pci == 301 && d.neighbor[0].band == 3);
    CHECK(d.neighbor[1].arfcn == 3725 && d.neighbor[1].has_rsrp && d.neighbor[1].rsrp == -108 && d.neighbor[1].rsrq == -17);   /* the serving cell as the one carrier */
    CHECK_STR(d.lte_snr, "12.0");
    CHECK(d.qci == 9 && d.ambr_dl == 3000.0);
    CHECK_STR(d.imei, "860000000000000");

    /* what this system does not have */
    CHECK(d.als_enabled == -1 && d.neighbor_enabled == -1 && d.modem_n == 0 && !d.agg_present && !d.cool_present);
    CHECK(datad_request("GET", "/modem/signal-metrics", NULL, NULL, 0, 100) == 404);

    /* screen settings: UCI u60pro.screen */
    CHECK(data_screen_settings(&b, &t) == 1 && b == 70 && t == 60);
    data_screen_settings_save(70, 60);          /* unchanged: nothing is written */
    usleep(200000);
    CHECK(!logged("uci set u60pro.screen"));
    data_screen_settings_save(45, 120);
    usleep(400000);
    CHECK(logged("uci set u60pro.screen.brightness=45"));
    CHECK(logged("uci set u60pro.screen.timeout=120"));
    CHECK(logged("uci commit u60pro"));
    CHECK(data_screen_settings(&b, &t) == 1 && b == 45 && t == 120);

    /* queries in datad's shape */
    CHECK(datad_control("wifi.state", NULL, reply, sizeof reply, 800) == 1);
    CHECK(strstr(reply, "{\"band\":\"2g\",\"enabled\":false}") != NULL);
    CHECK(strstr(reply, "{\"band\":\"5g\",\"enabled\":true}") != NULL);
    CHECK(strstr(reply, "\"module\":{\"enabled\":true}") != NULL);
    CHECK(datad_control("wifi.status", NULL, reply, sizeof reply, 800) == 1);
    CHECK(strstr(reply, "\"main_2g\":{\"ssid\":\"U60Pro\",\"key\":\"key-2g\"}") != NULL);
    CHECK(strstr(reply, "\"main_5g\":{\"ssid\":\"U60Pro \\\"5G\\\"\",\"key\":\"key-5g\"}") != NULL);

    /* actions */
    CHECK(datad_control("wifi.set_module", "{\"enabled\":false}", NULL, 0, 800) == 1);
    CHECK(logged("network.wireless down \n"));
    CHECK(datad_control("wifi.radio.set", "{\"band\":\"2g\",\"enabled\":true}", NULL, 0, 800) == 1);
    CHECK(logged("network.wireless up {\"radio\":\"radio0\"}"));
    CHECK(datad_control("wifi.radio.set", "{\"band\":\"6g\",\"enabled\":true}", NULL, 0, 800) == 0);
    CHECK(datad_control("band.set_lte", "{\"bands\":\"1,3,8\"}", NULL, 0, 800) == 1);   /* handed to the modem service */
    CHECK(datad_control("band.reset", "{}", NULL, 0, 800) == 1);
    {   /* a message handed over in the background: its answer comes back for the page */
        char ra[32] = "", re[96] = "";
        int rok = -1, got = 0;
        CHECK(datad_job_result(ra, sizeof ra, &rok, re, sizeof re) == 0);
        datad_control_async("sms.send", "{\"number\":\"10086\",\"text\":\"hi\"}", NULL);
        for (int k = 0; k < 60 && !got; k++) { usleep(50000); got = datad_job_result(ra, sizeof ra, &rok, re, sizeof re); }
        CHECK(got == 1 && rok == 1);
        CHECK_STR(ra, "sms.send");
        CHECK(datad_job_result(ra, sizeof ra, &rok, re, sizeof re) == 0);
    }
    {   /* marking read: refused twice, sent again until taken (1, 2 x DEVUI_SMS_RETRY_MS); it is no page result */
        const char *st = getenv("MOCK_STATE");
        char f[256];
        FILE *fp;
        int n = 0;
        snprintf(f, sizeof f, "%s.markfail", st ? st : "ubus.state");
        if ((fp = fopen(f, "w"))) { fputs("2\n", fp); fclose(fp); }
        datad_control_async("sms.mark_read", "{\"ids\":\"100003;\",\"tag\":0}", NULL);
        for (int k = 0; k < 80 && n < 3; k++) { usleep(50000); n = count_logged("sms.mark_read"); }
        usleep(400000);   /* nothing after the one that was taken */
        CHECK(count_logged("sms.mark_read") == 3);
        CHECK(logged("{\"action\":\"sms.mark_read\",\"params\":{\"ids\":\"100003;\",\"tag\":0}}"));
        /* refused every time: four tries, then it gives up */
        if ((fp = fopen(f, "w"))) { fputs("9\n", fp); fclose(fp); }
        datad_control_async("sms.mark_read", "{\"ids\":\"100004;\",\"tag\":0}", NULL);
        for (int k = 0; k < 120 && n < 7; k++) { usleep(50000); n = count_logged("sms.mark_read"); }
        usleep(1200000);
        CHECK(count_logged("100004;") == 4);
        {
            char ra[32] = "";
            int rok = -1;
            CHECK(datad_job_result(ra, sizeof ra, &rok, NULL, 0) == 0);
        }
        remove(f);
    }
    CHECK(datad_control("power.direct_supply.set", "{\"enabled\":true}", NULL, 0, 800) == 1);
    CHECK(logged("uci set u60pro.battery.charge_mode=bypass"));
    CHECK(logged("u60pro.hw reload"));
    CHECK(datad_control("usb.net.set", "{\"mode\":\"ncm\"}", NULL, 0, 800) == 1);
    CHECK(logged("u60pro.usb set {\"win\":\"ncm\"}"));   /* the host that is there is a Windows one */
    CHECK(datad_control("usb.net.set", "{\"mode\":\"bogus\"}", NULL, 0, 800) == 0);
    CHECK(datad_control("usb.dir.set", "{\"dir\":\"out\"}", NULL, 0, 800) == 1);
    CHECK(logged("u60pro.usb set {\"dir\":\"out\"}"));
    CHECK(datad_control("usb.dir.set", "{\"dir\":\"sideways\"}", NULL, 0, 800) == 0);
    CHECK(datad_control("ota.update", NULL, NULL, 0, 800) == 1);
    CHECK(logged("u60pro.ota update"));
    {   /* an update asked for: the updater is watched every few seconds; an answer that does not come keeps the
         * state it gave last */
        int n0 = count_logged("u60pro.ota status");
        usleep(1500000);
        CHECK(count_logged("u60pro.ota status") > n0);
        touch_state("nota", 1);
        n0 = count_logged("u60pro.ota status");
        usleep(5600000);
        CHECK(count_logged("u60pro.ota status") > n0);
        (void)data_backend_poll(0);
        CHECK(data_refresh_live(&d) == 1);
        CHECK_STR(d.ota_state, "available");
        CHECK_STR(d.ota_new, "mu5250-openwrt-2026-11-13");
        CHECK(d.ota_wipe == 0);
        touch_state("nota", 0);
        /* an update of the other channel (the settings are not kept): ota_wipe, the screen shows no button for it */
        touch_state("otawipe", 1);
        usleep(5600000);
        (void)data_backend_poll(0);
        CHECK(data_refresh_live(&d) == 1);
        CHECK_STR(d.ota_state, "available");
        CHECK_STR(d.ota_new, "mu5250-openwrt-dev-2026-12-05");
        CHECK(d.ota_wipe == 1);
        touch_state("otawipe", 0);
        usleep(5600000);
        (void)data_backend_poll(0);
        CHECK(data_refresh_live(&d) == 1);
        CHECK(d.ota_wipe == 0);
        CHECK_STR(d.ota_new, "mu5250-openwrt-2026-11-13");
    }
    CHECK(datad_control("ota.apply", NULL, NULL, 0, 800) == 0);   /* nothing waits for a restart */
    CHECK(datad_control("powerbank.set", "{\"enabled\":true}", NULL, 0, 800) == 1);
    CHECK(logged("u60pro.hw powerbank {\"enabled\":true}"));
    CHECK(datad_control("device.reboot", NULL, NULL, 0, 800) == 1);
    CHECK(logged("system reboot"));
    /* power off: with the charger in (as the mock answers) a restart; on battery the power-off program (a stand-in) */
    {
        char flag[512];
        FILE *fp;
        if ((fp = fopen(getenv("MOCK_LOG"), "w"))) fclose(fp);
        CHECK(datad_control("device.poweroff", NULL, NULL, 0, 800) == 1);
        CHECK(logged("system reboot"));
        if ((fp = fopen(getenv("MOCK_LOG"), "w"))) fclose(fp);
        snprintf(flag, sizeof flag, "%s.onbattery", getenv("MOCK_STATE"));
        if ((fp = fopen(flag, "w"))) fclose(fp);
        CHECK(datad_control("device.poweroff", NULL, NULL, 0, 800) == 1);
        CHECK(logged("u60pro.hw status") && !logged("system reboot"));
        unlink(flag);
    }
    /* power off with the charger in, where the charging-mode program is there: it is asked to enter (in the background),
     * no restart (DEVUI_CHARGE_CMD: a stand-in writing what it was given) */
    {
        FILE *fp;
        char cwd[400], prog[512], mark[512], got[64] = "";
        if (getcwd(cwd, sizeof cwd)) {
            snprintf(prog, sizeof prog, "%s/chg-standin.sh", cwd);
            snprintf(mark, sizeof mark, "%s/chg-standin.out", cwd);
            unlink(mark);
            if ((fp = fopen(prog, "w"))) { fprintf(fp, "#!/bin/sh\necho \"$*\" > '%s'\n", mark); fclose(fp); }
            chmod(prog, 0755);
            setenv("DEVUI_CHARGE_CMD", prog, 1);
            if ((fp = fopen(getenv("MOCK_LOG"), "w"))) fclose(fp);
            CHECK(datad_control("device.poweroff", NULL, NULL, 0, 800) == 1);
            for (int i = 0; i < 20 && access(mark, F_OK) != 0; i++) usleep(100000);
            if ((fp = fopen(mark, "r"))) { if (!fgets(got, sizeof got, fp)) got[0] = 0; fclose(fp); }
            CHECK(!strncmp(got, "enter", 5) && !logged("system reboot"));
            unsetenv("DEVUI_CHARGE_CMD");
        }
    }
    /* the network modes go to the modem service under its own names (auto, nr, lte) */
    CHECK(datad_control("network.set_mode", "{\"mode\":\"Only_5G\"}", reply, sizeof reply, 800) == 1);
    CHECK(logged("u60pro.cell control {\"action\":\"network.set_mode\",\"params\":{\"mode\":\"nr\"}}"));
    CHECK(datad_control("network.set_mode", "{\"mode\":\"WL_AND_5G\"}", reply, sizeof reply, 800) == 1);
    CHECK(logged("u60pro.cell control {\"action\":\"network.set_mode\",\"params\":{\"mode\":\"auto\"}}"));
    CHECK(strstr(reply, "\"ok\":true") != NULL);
    CHECK(datad_control("state.set_interval", "{\"milliseconds\":500}", NULL, 0, 800) == 1);
    CHECK(datad_control("nfc.set", "{\"enabled\":true}", NULL, 0, 800) == 0);
    /* a vendor fallback command must never run here */
    datad_control_async("nfc.set", "{\"enabled\":true}", "touch ubus_backend_test.fallback");
    datad_ubus_call_async("system", "info", NULL, "touch ubus_backend_test.fallback");
    usleep(400000);
    CHECK(access("ubus_backend_test.fallback", F_OK) != 0);

    /* reverse charging that the hardware service would refuse to switch on (USB has outside power) */
    {
        char flag[512];
        FILE *fp;
        snprintf(flag, sizeof flag, "%s.pbblocked", getenv("MOCK_STATE"));
        if ((fp = fopen(flag, "w"))) fclose(fp);
        usleep(900000);
        (void)data_backend_poll(0);
        memset(&d, 0, sizeof d);
        CHECK(data_refresh_live(&d) == 1);
        CHECK(d.usb_pb_present == 1 && d.usb_pb_on == 0 && d.usb_pb_blocked == 1 && d.usb_pb_busy == 0);
        CHECK(strstr(d.usb_pb_note, "不支持 PD") != NULL);    /* the reason it is blocked */
        unlink(flag);
    }

    /* without a modem service the uplink interface stands for the operator */
    {
        char flag[512];
        FILE *fp;
        snprintf(flag, sizeof flag, "%s.nocell", getenv("MOCK_STATE"));
        fp = fopen(flag, "w");
        if (fp) fclose(fp);
    }
    usleep(900000);
    (void)data_backend_poll(0);
    CHECK(data_refresh_live(&d) == 1);
    CHECK_STR(d.operator_name, "WAN");
    CHECK_STR(d.net_type, "");
    CHECK_STR(d.wan_status, "connected");

    /* dual SIM (the modem service's sim.dual_sim / sim_slots): the screen's SIM slot setting, and the 5G badge */
    {
        char flag[512], path[512];
        FILE *fp;
        snprintf(flag, sizeof flag, "%s.nocell", getenv("MOCK_STATE"));
        unlink(flag);
        snprintf(flag, sizeof flag, "%s.cellfix", getenv("MOCK_STATE"));
        snprintf(path, sizeof path, "%s/fixtures/u60pro.cell.dual.json", getenv("TEST_DIR") ? getenv("TEST_DIR") : "tests");
        if ((fp = fopen(flag, "w"))) { fputs(path, fp); fclose(fp); }
        usleep(900000);
        (void)data_backend_poll(0);
        memset(&d, 0, sizeof d);
        CHECK(data_refresh_live(&d) == 1);
        CHECK(d.sim_dual == 1 && d.sim_slot == 2 && d.sim1_present == 1 && d.sim2_present == 1);
        CHECK_STR(d.rat_badge, "5GA");
        CHECK(d.usage_ok == 1 && d.usage_today_ok == 0);   /* a usage without today_rx/tx (u60pro-cell before r38): no today */
        unlink(flag);
    }
    /* the modem service's own answers (tests/fixtures/u60pro.cell.*.json, from its offline test): NSA with carrier aggregation,
     * SA with a 36-bit NR cell identity, 3G, and this modem's EN-DC with an NR SCell in nr.carriers */
    {
        static const char *const fix[] = { "nsa", "sa", "3g", "endc" };
        char flag[512], path[512];
        FILE *fp;
        snprintf(flag, sizeof flag, "%s.nocell", getenv("MOCK_STATE"));
        unlink(flag);
        for (int k = 0; k < 4; k++) {
            snprintf(flag, sizeof flag, "%s.cellfix", getenv("MOCK_STATE"));
            snprintf(path, sizeof path, "%s/fixtures/u60pro.cell.%s.json", getenv("TEST_DIR") ? getenv("TEST_DIR") : "tests", fix[k]);
            if ((fp = fopen(flag, "w"))) { fputs(path, fp); fclose(fp); }
            usleep(900000);
            (void)data_backend_poll(0);
            memset(&d, 0, sizeof d);
            CHECK(data_refresh_live(&d) == 1);
            if (k == 0) {
                CHECK_STR(d.net_type, "5G NSA");
                CHECK_STR(d.band, "n78");
                CHECK_STR(d.nr_bw, "100");
                CHECK(d.nr_pci == 428 && d.lte_rsrp == -88);
                CHECK(d.ambr_dl == 300.0 && d.ambr_ul == 50.0);     /* qos, kbit/s */
                CHECK(d.qci == 9);                                  /* qos.qci of an LTE bearer */
                /* lte.carriers: the serving cell from its own fields, then the SCell (band as a number, "-" where unknown) */
                CHECK_STR(d.lteca, "0,211,0,B3,1300,20,0,-88,-9,12.5,-60;1,17,-,1,100,15,-,-,-,-,-");
                CHECK_STR(d.nrca, "");                              /* one NR carrier: no nr.carriers */
            } else if (k == 1) {
                CHECK_STR(d.net_type, "5G SA");
                CHECK(d.nr_cell_id == 30064771073L);              /* a string in the status */
                CHECK(d.qci == 8);                                  /* qos.qci of a 5G flow, still labelled QCI */
                /* the SCell as QMI's band list gives it (band and ARFCN only): kept, bandwidth "-" */
                CHECK_STR(d.nrca, "1,-,-,41,504990,-,-,-,-,-,-");
            } else if (k == 3) {
                CHECK_STR(d.net_type, "5G NSA");
                CHECK_STR(d.band, "n28");
                CHECK(d.nr_pci == 2 && d.nr_channel == 157690 && !strcmp(d.nr_bw, "10"));
                /* nr.carriers without the serving cell, in the stock nrca order idx,pci,-,band,arfcn,bw,-,rsrp,rsrq,sinr,- */
                CHECK_STR(d.nrca, "1,586,-,78,628704,60,-,-140,-,-,-");   /* the device's output: no signal for the SCell, switched
                                                                   * off (state deactivated): -140, shown as not active */
                CHECK_STR(d.lteca, "0,42,0,B3,1850,10,0,-88,-9,12.5,-60");
                CHECK(d.neighbor_n == 1 && !strcmp(d.neighbor[0].rat, "NR") && d.neighbor[0].band == 28 &&
                      d.neighbor[0].arfcn == 157690 && d.neighbor[0].rsrp == -104);
            } else {
                CHECK_STR(d.net_type, "3G");
                CHECK_STR(d.band, "W1");
                CHECK(d.bars == 4);
            }
        }
        unlink(flag);

        /* 5G SA carriers as u60pro-cell r42 gives them (the primary one always with bw / pci / rsrp / sinr):
         * 2CC active, 2CC with the SCell deactivated, 1CC without nr.bw; LTE without lte.bw */
        {
            static const char *const sfix[] = { "sa2cc", "sa-off", "sa1cc-nobw", "lte-nobw", "sa-off-rsrp" };
            for (int k = 0; k < 5; k++) {
                snprintf(path, sizeof path, "%s/fixtures/u60pro.cell.%s.json", getenv("TEST_DIR") ? getenv("TEST_DIR") : "tests", sfix[k]);
                if ((fp = fopen(flag, "w"))) { fputs(path, fp); fclose(fp); }
                usleep(900000);
                (void)data_backend_poll(0);
                memset(&d, 0, sizeof d);
                CHECK(data_refresh_live(&d) == 1);
                if (k == 0) {
                    CHECK_STR(d.net_type, "5G SA");
                    CHECK_STR(d.nr_bw, "100");
                    CHECK_STR(d.nrca, "1,321,-,41,504990,40,-,-96,-,12.5,-");   /* the primary one not repeated */
                } else if (k == 1) {
                    CHECK_STR(d.nrca, "1,500,-,79,723360,80,-,-140,-,-,-");     /* deactivated: -140, shown as not active */
                } else if (k == 4) {
                    CHECK_STR(d.nrca, "1,500,-,79,723360,80,off,-97,-,8.0,-");     /* deactivated, yet measured: said by its state */
                } else if (k == 2) {
                    CHECK_STR(d.nr_bw, "");                                     /* none: the page shows "-" */
                    CHECK(d.nr_pci == 428 && d.nr_channel == 627264);
                    CHECK_STR(d.nrca, "");                                      /* one carrier: no SCells */
                } else {
                    CHECK_STR(d.net_type, "4G LTE");
                    CHECK_STR(d.lteca, "0,211,0,B3,1300,-,0,-88,-9,12.5,-60");  /* the serving cell without a bandwidth */
                }
            }
            unlink(flag);
        }

        /* the cell lock the modem holds, in each shape the service gives it: LTE only, NR only, none, no field */
        {
            static const char *const lock[] = { "lock-lte", "lock-nr", "lock-none", "lock-absent" };
            static const char *const text[] = { "4G PCI 211", "5G PCI 428", "", "" };
            for (int k = 0; k < 4; k++) {
                snprintf(path, sizeof path, "%s/fixtures/u60pro.cell.%s.json", getenv("TEST_DIR") ? getenv("TEST_DIR") : "tests", lock[k]);
                if ((fp = fopen(flag, "w"))) { fputs(path, fp); fclose(fp); }
                usleep(900000);
                (void)data_backend_poll(0);
                memset(&d, 0, sizeof d);
                CHECK(data_refresh_live(&d) == 1);
                CHECK(d.cell_lock_present == (k < 2));
                CHECK_STR(d.cell_lock, text[k]);
            }
            unlink(flag);
        }
        /* the unlock on the band-lock page, and its reset (which the service makes undo the cell lock too) */
        CHECK(datad_control("cell.unlock", "{\"rat\":\"all\"}", NULL, 0, 800) == 1);
        CHECK(logged("u60pro.cell control {\"action\":\"cell.unlock\",\"params\":{\"rat\":\"all\"}}"));
        CHECK(datad_control("band.reset", "{}", NULL, 0, 800) == 1);
        CHECK(logged("u60pro.cell control {\"action\":\"band.reset\",\"params\":{}}"));
    }

    /* Wi-Fi as the device answers: one 2.4 GHz access point, nobody connected */
    {
        char flag[512];
        FILE *fp;
        snprintf(flag, sizeof flag, "%s.device", getenv("MOCK_STATE"));
        fp = fopen(flag, "w");
        if (fp) fclose(fp);
    }
    usleep(900000);
    (void)data_backend_poll(0);
    CHECK(data_refresh_live(&d) == 1);
    CHECK(d.wifi_enabled == 1);
    CHECK_STR(d.wifi_ssid, "U60Pro-2G");
    CHECK_STR(d.wifi_key, "device-key");
    CHECK_STR(d.wifi_enc, "psk2");
    CHECK(logged("iwinfo assoclist {\"device\":\"wlan0\"}"));
    CHECK(d.clients_wifi == 0 && d.clients_total == 3 && d.clients_lan == 3);
    CHECK(datad_control("wifi.status", NULL, reply, sizeof reply, 800) == 1);
    CHECK(strstr(reply, "\"main_2g\":{\"ssid\":\"U60Pro-2G\",\"key\":\"device-key\"}") != NULL);
    CHECK(datad_control("wifi.state", NULL, reply, sizeof reply, 800) == 1);
    CHECK(datad_control("wifi.radio.set", "{\"band\":\"2g\",\"enabled\":false}", NULL, 0, 800) == 1);
    CHECK(logged("network.wireless down {\"radio\":\"radio0\"}"));
    CHECK(datad_control("wifi.radio.set", "{\"band\":\"5g\",\"enabled\":true}", NULL, 0, 800) == 0);   /* no such radio */

    /* the device's own wireless service takes over when it is on the bus; as the device answers: one radio on 6 GHz at
     * 320 MHz, the other switched off (its band is still shown, so that it can be switched on) */
    {
        char flag[512];
        FILE *fp;
        snprintf(flag, sizeof flag, "%s.ownwifi", getenv("MOCK_STATE"));
        fp = fopen(flag, "w");
        if (fp) fclose(fp);
    }
    usleep(900000);
    (void)data_backend_poll(0);
    CHECK(data_refresh_live(&d) == 1);
    CHECK(d.wifi_enabled == 1);
    CHECK_STR(d.wifi_ssid, "U60Pro-6G");
    CHECK_STR(d.wifi_key, "device-key");
    CHECK_STR(d.wifi_enc, "sae");
    CHECK(d.clients_wifi == 0 && d.clients_total == 3);
    CHECK(datad_control("wifi.state", NULL, reply, sizeof reply, 800) == 1);
    CHECK(strstr(reply, "{\"band\":\"2g\",\"enabled\":false}") != NULL);
    CHECK(strstr(reply, "{\"band\":\"6g\",\"enabled\":true}") != NULL);
    CHECK(strstr(reply, "\"5g\"") == NULL);
    CHECK(strstr(reply, "\"module\":{\"enabled\":true}") != NULL);
    CHECK(datad_control("wifi.status", NULL, reply, sizeof reply, 800) == 1);
    CHECK(strstr(reply, "\"main_6g\":{\"ssid\":\"U60Pro-6G\",\"key\":\"device-key\"}") != NULL);
    CHECK(datad_control("wifi.set_module", "{\"enabled\":false}", NULL, 0, 800) == 1);
    CHECK(logged("u60pro.wifi set {\"enabled\":false}"));
    CHECK(datad_control("wifi.radio.set", "{\"band\":\"6g\",\"enabled\":false}", NULL, 0, 800) == 1);
    CHECK(logged("u60pro.wifi radio {\"name\":\"radio0\",\"disabled\":true}"));
    CHECK(datad_control("wifi.radio.set", "{\"band\":\"2g\",\"enabled\":true}", NULL, 0, 800) == 1);
    CHECK(logged("u60pro.wifi radio {\"name\":\"radio1\",\"disabled\":false}"));
    /* no radio on that band: the service is asked to bring that band up (alone here: the fixture has 2.4 GHz off) */
    CHECK(datad_control("wifi.radio.set", "{\"band\":\"5g\",\"enabled\":true}", NULL, 0, 800) == 1);
    CHECK(logged("u60pro.wifi set {\"mode\":\"5g\",\"enabled\":true}"));
    /* the NFC switch: reported by the service, and set on its own */
    CHECK(d.nfc_present == 1 && d.nfc_switch == 1);
    CHECK(datad_control("nfc.set", "{\"enabled\":false}", NULL, 0, 800) == 1);
    CHECK(logged("u60pro.wifi set {\"nfc\":false}"));

    /* two radios, 5 GHz + 6 GHz: the first one names the network, the stations of both count */
    {
        char flag[512];
        FILE *fp;
        snprintf(flag, sizeof flag, "%s.ownwifi2", getenv("MOCK_STATE"));
        fp = fopen(flag, "w");
        if (fp) fclose(fp);
    }
    usleep(900000);
    (void)data_backend_poll(0);
    CHECK(data_refresh_live(&d) == 1);
    CHECK_STR(d.wifi_ssid, "U60Pro-5G");
    CHECK_STR(d.wifi_key, "dual-key");
    CHECK_STR(d.wifi_enc, "sae-mixed");
    CHECK(d.clients_wifi == 3 && d.guest_clients == 0);
    /* the guest network's devices apart; kept while the Wi-Fi is not asked again */
    {
        char p[600];
        FILE *fp;
        mkdir("net-guest", 0755);
        mkdir("net-guest/guest0", 0755);
        fp = fopen("net-guest/guest0/ifindex", "w");
        if (fp) { fputs("77\n", fp); fclose(fp); }
        snprintf(p, sizeof p, "%s.guest", getenv("MOCK_STATE"));
        fp = fopen(p, "w");
        if (fp) { fputs("{\"running\":true,\"ssid\":\"Visitors\",\"key\":\"visitor123\",\"clients\":2}", fp); fclose(fp); }
        setenv("DEVUI_NET_DIR", "net-guest", 1);
        for (int i = 0; i < 6; i++) {
            usleep(700000);
            (void)data_backend_poll(0);
            CHECK(data_refresh_live(&d) == 1);
            if (i >= 2) CHECK(d.guest_clients == 2 && d.clients_wifi == 3);
        }
        CHECK(d.wifi_share_n == 3 && !strcmp(d.wifi_share[2].ssid, "Visitors"));
        unlink("net-guest/guest0/ifindex");
        unlink(p);
        usleep(1500000);
        (void)data_backend_poll(0);
        CHECK(data_refresh_live(&d) == 1 && d.guest_clients == 0 && d.wifi_share_n == 2);
        unsetenv("DEVUI_NET_DIR");
    }
    CHECK(d.nfc_present == 0);    /* this service has no NFC switch: no row, and the action does nothing */
    CHECK(datad_control("nfc.set", "{\"enabled\":true}", NULL, 0, 800) == 0);
    CHECK(datad_control("wifi.state", NULL, reply, sizeof reply, 800) == 1);
    CHECK(strstr(reply, "{\"band\":\"5g\",\"enabled\":true},{\"band\":\"6g\",\"enabled\":true}") != NULL);
    CHECK(datad_control("wifi.status", NULL, reply, sizeof reply, 800) == 1);
    CHECK(strstr(reply, "\"main_5g\":{\"ssid\":\"U60Pro-5G\",\"key\":\"dual-key\"},\"main_6g\":{\"ssid\":\"U60Pro\",\"key\":\"dual-key\"}") != NULL);
    CHECK(datad_control("wifi.radio.set", "{\"band\":\"6g\",\"enabled\":false}", NULL, 0, 800) == 1);
    CHECK(logged("u60pro.wifi radio {\"name\":\"radio1\",\"disabled\":true}"));

    /* the screen dark: nothing is sampled; the screen's Wi-Fi queries share one answer of the own service; lit
     * again: a sample at once */
    {
        int n0;
        data_backend_set_awake(0);
        usleep(1300000);   /* the round under way finishes */
        n0 = count_logged("system info");
        usleep(2200000);
        CHECK(count_logged("system info") == n0);
        n0 = count_logged("u60pro.wifi status");
        CHECK(datad_control("wifi.state", NULL, reply, sizeof reply, 800) == 1);
        CHECK(datad_control("wifi.status", NULL, reply, sizeof reply, 800) == 1);
        CHECK(datad_control("wifi.state", NULL, reply, sizeof reply, 800) == 1);
        CHECK(count_logged("u60pro.wifi status") == n0 + 1);
        CHECK(datad_control("wifi.radio.set", "{\"band\":\"6g\",\"enabled\":true}", NULL, 0, 800) == 1);
        n0 = count_logged("u60pro.wifi status");
        CHECK(datad_control("wifi.state", NULL, reply, sizeof reply, 800) == 1);   /* after a switch: asked again */
        CHECK(count_logged("u60pro.wifi status") == n0 + 1);
        n0 = count_logged("system info");
        data_backend_set_awake(1);
        usleep(400000);
        CHECK(count_logged("system info") > n0);
    }

    data_backend_close();
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
