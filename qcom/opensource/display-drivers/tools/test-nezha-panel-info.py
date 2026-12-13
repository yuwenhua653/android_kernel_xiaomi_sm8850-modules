#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check P11U and P1 panel aliases and the read-only flatmode sysfs interface."""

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
assert "static DEVICE_ATTR_RO(flatmode_check);" in text
group = extract("static struct attribute *myron_clone_attrs[]")
for attr in ("panel_info", "flatmode_check", "brightness_clone", "max_brightness_clone"):
    assert group.count("&dev_attr_" + attr + ".attr,") == 1
assert '0, state, myron_clone_groups, "disp-DSI-0"' in text
assert "state->panel_alias = alias;" in text
assert "alias = clone_panel_alias(display->panel->name);" in text

code = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#define IS_ENABLED(x) (x)
#define sysfs_emit(buf, ...) snprintf(buf, 4096, __VA_ARGS__)
#define pr_debug(...) ((void)0)
struct dsi_display { int display_lock; };
struct myron_clone {
    int lock;
    struct dsi_display *owner;
    const char *panel_alias;
    bool active;
};
struct device { struct myron_clone *data; };
struct device_attribute;
#define dev_get_drvdata(d) ((d)->data)
static void mutex_lock(int *lock) { assert(!*lock); *lock = 1; }
static bool mutex_trylock(int *lock) {
    if (*lock) return false;
    mutex_lock(lock);
    return true;
}
static void mutex_unlock(int *lock) { assert(*lock); *lock = 0; }
static int reads, read_error;
static bool matched;
static int myron_dsi_flatmode_check_locked(struct dsi_display *display, bool *status) {
    assert(display->display_lock);
    ++reads;
    *status = !read_error && matched;
    return read_error;
}
"""
code += extract("static const char *clone_panel_alias(")
code += extract("static ssize_t panel_info_show(")
code += extract("static ssize_t flatmode_check_show(")
code += r"""
static void check(const char *name, const char *expected)
{
    char buf[4096] = {0};
    struct myron_clone s = {.panel_alias = clone_panel_alias(name)};
    struct device d = {&s};
    ssize_t len;

    assert(panel_info_show(&d, NULL, buf) == -ENODEV);
    s.active = true;
    len = panel_info_show(&d, NULL, buf);
    if (!expected) {
        assert(!s.panel_alias && len == -ENODEV && !buf[0]);
    } else {
        assert(len == (ssize_t)strlen(expected) && !strcmp(expected, buf));
    }
    assert(!s.lock);
}
static void check_flatmode(void)
{
    struct dsi_display display = {0};
    struct myron_clone s = {.owner = &display};
    struct device d = {&s};
    char buf[4096] = {0};

    assert(flatmode_check_show(&d, NULL, buf) == -ENODEV && !reads && !s.lock);
    s.active = true;
    display.display_lock = 1;
    assert(flatmode_check_show(&d, NULL, buf) == 2 && !strcmp(buf, "0\n"));
    assert(!reads && display.display_lock && !s.lock);
    display.display_lock = 0;
    assert(flatmode_check_show(&d, NULL, buf) == 2 && !strcmp(buf, "0\n"));
    matched = true;
    assert(flatmode_check_show(&d, NULL, buf) == 2 && !strcmp(buf, "1\n"));
    read_error = -EIO;
    assert(flatmode_check_show(&d, NULL, buf) == 2 && !strcmp(buf, "0\n"));
    assert(reads == 3 && !s.lock && !display.display_lock);
}
int main(void)
{
    check_flatmode();
    check("xiaomi p1 42 02 0a prim cmd mode dsc dsi panel",
          CONFIG_TARGET_PRODUCT_NEZHA ? "panel_name=mdss_dsi_p1_42_02_0a_prim_dsc_cmd\n" : NULL);
    check("xiaomi p1 42 0d 0b prim cmd mode dsc dsi panel",
          CONFIG_TARGET_PRODUCT_NEZHA ? "panel_name=mdss_dsi_p1_42_0d_0b_prim_dsc_cmd\n" : NULL);
    check("xiaomi p11u 42 0d 0a cmd mode dsc dsi panel",
          CONFIG_TARGET_PRODUCT_MYRON ? "panel_name=mdss_dsi_p11u_42_0d_0a_dsc_cmd\n" : NULL);
    check("xiaomi p11u 42 0d 0a cmd mode dsc dsi panel extra", NULL);
    check("xiaomi p1 42 0d 0b prim cmd mode dsc dsi panel extra", NULL);
    check(NULL, NULL);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp) / "test"
    for myron, nezha in (("1", "0"), ("0", "1"), ("0", "0")):
        subprocess.run([os.getenv("CC", "cc"), "-std=c11", "-Wall", "-Werror",
                        "-DCONFIG_TARGET_PRODUCT_MYRON=" + myron,
                        "-DCONFIG_TARGET_PRODUCT_NEZHA=" + nezha,
                        "-x", "c", "-", "-o", out], input=code, text=True, check=True)
        subprocess.run([out], check=True)

print("PASS P11U/P1 aliases, shared attributes, flatmode status, read error, busy and detached reads")
