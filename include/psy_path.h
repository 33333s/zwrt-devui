/* The battery and USB supplies: /sys/class/power_supply/battery and usb on 5.15, qcom-battmgr-bat and
 * qcom-battmgr-usb on 6.12 (qcom_battmgr).  psy_path() gives <root>/<name>/<attr> for the 5.15 name where that
 * directory is there, else for the 6.12 one where that is there (else the 5.15 path, which then reads nothing).
 * DEVUI_PSY_ROOT names another root (tests). */
#ifndef DEVUI_PSY_PATH_H
#define DEVUI_PSY_PATH_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static inline const char *psy_alias(const char *name)
{
    if (!strcmp(name, "battery")) return "qcom-battmgr-bat";
    if (!strcmp(name, "usb")) return "qcom-battmgr-usb";
    return NULL;
}

static inline const char *psy_path(char *out, size_t cap, const char *name, const char *attr)
{
    const char *root = getenv("DEVUI_PSY_ROOT"), *alias = psy_alias(name);
    struct stat st;
    size_t l;
    if (!root || !root[0]) root = "/sys/class/power_supply";
    snprintf(out, cap, "%s/%s", root, name);
    if (alias && stat(out, &st) != 0) {
        char a[256];
        snprintf(a, sizeof a, "%s/%s", root, alias);
        if (stat(a, &st) == 0) snprintf(out, cap, "%s", a);
    }
    l = strlen(out);
    if (l < cap) snprintf(out + l, cap - l, "/%s", attr);
    return out;
}

#endif
