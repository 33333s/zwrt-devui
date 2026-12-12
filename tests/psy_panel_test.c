/* Host test of include/psy_path.h (5.15 / 6.12 supply names) and include/panel_policy.h (what sleeps while dark). */
#include "psy_path.h"
#include "panel_policy.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_STR(a, b) do { checks++; if (strcmp((a), (b))) { fails++; printf("FAIL %s:%d: %s is \"%s\", want \"%s\"\n", __FILE__, __LINE__, #a, (a), (b)); } } while (0)

static void mk(const char *root, const char *name)
{
    char p[512];
    snprintf(p, sizeof p, "%s/%s", root, name);
    mkdir(p, 0755);
}
static void rm(const char *root, const char *name)
{
    char p[512];
    snprintf(p, sizeof p, "%s/%s", root, name);
    rmdir(p);
}

int main(void)
{
    char tmpl[] = "/tmp/devui-psy-XXXXXX", out[256], want[512];
    const char *root = mkdtemp(tmpl);
    if (!root) { perror("mkdtemp"); return 1; }
    setenv("DEVUI_PSY_ROOT", root, 1);

    /* 5.15: battery / usb */
    mk(root, "battery"); mk(root, "usb");
    snprintf(want, sizeof want, "%s/battery/capacity", root);
    CHECK_STR(psy_path(out, sizeof out, "battery", "capacity"), want);
    snprintf(want, sizeof want, "%s/usb/online", root);
    CHECK_STR(psy_path(out, sizeof out, "usb", "online"), want);
    /* both there (never on a device): the 5.15 name wins */
    mk(root, "qcom-battmgr-bat"); mk(root, "qcom-battmgr-usb");
    snprintf(want, sizeof want, "%s/battery/status", root);
    CHECK_STR(psy_path(out, sizeof out, "battery", "status"), want);
    /* 6.12: qcom-battmgr-bat / qcom-battmgr-usb */
    rm(root, "battery"); rm(root, "usb");
    snprintf(want, sizeof want, "%s/qcom-battmgr-bat/capacity", root);
    CHECK_STR(psy_path(out, sizeof out, "battery", "capacity"), want);
    snprintf(want, sizeof want, "%s/qcom-battmgr-usb/online", root);
    CHECK_STR(psy_path(out, sizeof out, "usb", "online"), want);
    /* neither: the 5.15 path (reads nothing) */
    rm(root, "qcom-battmgr-bat"); rm(root, "qcom-battmgr-usb");
    snprintf(want, sizeof want, "%s/battery/capacity", root);
    CHECK_STR(psy_path(out, sizeof out, "battery", "capacity"), want);
    /* another supply: no alias */
    snprintf(want, sizeof want, "%s/charger_zte/present_mbb", root);
    CHECK_STR(psy_path(out, sizeof out, "charger_zte", "present_mbb"), want);
    /* a short buffer is cut, never overrun */
    {
        char small[12];
        memset(small, 'x', sizeof small);
        psy_path(small, 8, "battery", "capacity");
        CHECK(strlen(small) == 7 && small[8] == 'x');
    }
    unsetenv("DEVUI_PSY_ROOT");
    CHECK_STR(psy_path(out, sizeof out, "usb", "online"),
              access("/sys/class/power_supply/usb", F_OK) != 0 && access("/sys/class/power_supply/qcom-battmgr-usb", F_OK) == 0
                  ? "/sys/class/power_supply/qcom-battmgr-usb/online" : "/sys/class/power_supply/usb/online");
    rmdir(root);

    /* panel_sleep_mode(env_sleep, env_dpms, have_ts_suspend, have_inhibit) */
    CHECK(panel_sleep_mode(NULL, NULL, 1, 0) == 1);     /* 5.15: touch controller only, as before */
    CHECK(panel_sleep_mode(NULL, NULL, 1, 1) == 1);     /* 5.15 with an inhibitable input too: still 1 */
    CHECK(panel_sleep_mode(NULL, NULL, 0, 1) == 1);     /* 6.12: touch input inhibited, the panel awake (as 5.15) */
    CHECK(panel_sleep_mode(NULL, "1", 0, 1) == 2);      /* DEVUI_PANEL_DPMS=1: inhibited + DPMS off */
    CHECK(panel_sleep_mode(NULL, "0", 0, 1) == 1);
    CHECK(panel_sleep_mode(NULL, "", 0, 1) == 1);
    CHECK(panel_sleep_mode(NULL, "11", 0, 1) == 1);     /* not "1": the default */
    CHECK(panel_sleep_mode(NULL, "1", 1, 0) == 1);      /* with the sitronix driver DEVUI_PANEL_DPMS changes nothing */
    CHECK(panel_sleep_mode(NULL, "1", 1, 1) == 1);
    CHECK(panel_sleep_mode("2", NULL, 0, 1) == 2);      /* DEVUI_PANEL_SLEEP=2: DPMS off on 6.12 */
    CHECK(panel_sleep_mode("1", "1", 0, 1) == 1);       /* DEVUI_PANEL_SLEEP decides where it is set */
    CHECK(panel_sleep_mode("1", NULL, 0, 1) == 1);
    CHECK(panel_sleep_mode("0", NULL, 0, 1) == 0);
    CHECK(panel_sleep_mode("0", "1", 0, 1) == 0);
    CHECK(panel_sleep_mode("2", NULL, 1, 0) == 2);
    CHECK(panel_sleep_mode("0", NULL, 1, 0) == 0);
    CHECK(panel_sleep_mode("x", NULL, 1, 0) == 1);      /* not a mode: the default */
    CHECK(panel_sleep_mode("x", NULL, 0, 1) == 1);
    CHECK(panel_sleep_mode(NULL, NULL, 0, 0) == 0);     /* nothing to quiet the touch screen: panel stays awake */
    CHECK(panel_sleep_mode("2", NULL, 0, 0) == 0);
    CHECK(panel_sleep_mode(NULL, "1", 0, 0) == 0);
    CHECK(panel_sleep_mode("", NULL, 0, 1) == 1);

    printf("psy/panel: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
