#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the sysfs text used to select each P1 brightness profile."""

from pathlib import Path
import os
import subprocess
import tempfile

src = Path(__file__).resolve().parents[1] / "msm/dsi/myron_mi_clone.c"
text = src.read_text()


def extract(start, stop="\n}"):
    i = text.index(start)
    return text[i:text.index(stop, i) + len(stop)] + "\n"


assert "static DEVICE_ATTR_RO(panel_info);" in text
for board in ("myron", "nezha"):
    group = extract("static struct attribute *" + board + "_clone_attrs[]")
    assert ("dev_attr_panel_info" in group) == (board == "nezha")
    assert ("dev_attr_flatmode_check" in group) == (board == "myron")
assert "state->p1_alias = p1;" in text
assert "p1 = nezha_panel_alias(display->panel->name);" in text

code = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#define IS_ENABLED(x) (x)
#define sysfs_emit(buf, ...) snprintf(buf, 4096, __VA_ARGS__)
struct myron_clone {
    int lock;
    const char *p1_alias;
    bool active;
};
struct device { struct myron_clone *data; };
struct device_attribute;
#define dev_get_drvdata(d) ((d)->data)
static void mutex_lock(int *lock) { assert(!*lock); *lock = 1; }
static void mutex_unlock(int *lock) { assert(*lock); *lock = 0; }
"""
code += extract("static const char *nezha_panel_alias(")
code += extract("static ssize_t panel_info_show(")
code += r"""
static void check(const char *name, const char *expected)
{
    char buf[4096] = {0};
    struct myron_clone s = {.p1_alias = nezha_panel_alias(name)};
    struct device d = {&s};
    ssize_t len;

    assert(panel_info_show(&d, NULL, buf) == -ENODEV);
    s.active = true;
    len = panel_info_show(&d, NULL, buf);
    if (!expected || !CONFIG_TARGET_PRODUCT_NEZHA) {
        assert(!s.p1_alias && len == -ENODEV && !buf[0]);
    } else {
        assert(len == (ssize_t)strlen(expected) && !strcmp(expected, buf));
    }
    assert(!s.lock);
}
int main(void)
{
    check("xiaomi p1 42 02 0a prim cmd mode dsc dsi panel",
          "panel_name=mdss_dsi_p1_42_02_0a_prim_dsc_cmd\n");
    check("xiaomi p1 42 0d 0b prim cmd mode dsc dsi panel",
          "panel_name=mdss_dsi_p1_42_0d_0b_prim_dsc_cmd\n");
    check("xiaomi p11u 42 0d 0a cmd mode dsc dsi panel", NULL);
    check("xiaomi p1 42 0d 0b prim cmd mode dsc dsi panel extra", NULL);
    check(NULL, NULL);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp) / "test"
    for mode in ("0", "1"):
        subprocess.run([os.getenv("CC", "cc"), "-std=c11", "-Wall", "-Werror",
                        "-DCONFIG_TARGET_PRODUCT_NEZHA=" + mode,
                        "-x", "c", "-", "-o", out], input=code, text=True, check=True)
        subprocess.run([out], check=True)

print("PASS P1 panel_info names, group selection, inactive and non-P1 rejection")
