#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the display driver's own cooling callbacks with a mock thermal core."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile


DRIVER = Path("qcom/opensource/display-drivers/msm/msm_cooling_device.c")

STUBS = r"""
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); exit(1); \
} } while (0)
#define ERR_PTR(n) ((void *)(intptr_t)(n))
#define IS_ERR_OR_NULL(p) (!(p) || (uintptr_t)(p) >= (uintptr_t)-4095)
#define GFP_KERNEL 0
#define pr_err(...) ((void)0)
#define dev_name(d) "panel0-backlight"

struct device { void *of_node; };
struct backlight_device {
    struct device dev;
    struct { int max_brightness; } props;
};
struct notifier_block { unsigned long cap; unsigned int events; };
struct blocking_notifier_head { int ready; struct notifier_block *listener; };
struct thermal_cooling_device { void *devdata; };
struct thermal_cooling_device_ops {
    int (*get_max_state)(struct thermal_cooling_device *, unsigned long *);
    int (*get_cur_state)(struct thermal_cooling_device *, unsigned long *);
    int (*set_cur_state)(struct thermal_cooling_device *, unsigned long);
};
struct sde_cdev {
    struct blocking_notifier_head notifier_head;
    struct thermal_cooling_device *cdev;
    struct backlight_device *bd;
    unsigned long thermal_state;
    unsigned int cdev_sf;
};
static struct sde_cdev slot;
static struct thermal_cooling_device thermal;
static struct backlight_device bd;
static struct device dev = { &bd };
static struct notifier_block panel;
static int alloc_error, notifier_error, thermal_error, early_vote, published;

static void *of_find_property(void *node, const char *name, void *len)
{
    CHECK(!strcmp(name, "#cooling-cells") && !len);
    return node;
}
static void *devm_kzalloc(struct device *owner, size_t len, int flags)
{
    CHECK(owner == &dev && len == sizeof(slot) && flags == GFP_KERNEL);
    return alloc_error ? NULL : memset(&slot, 0, sizeof(slot));
}
#define BLOCKING_INIT_NOTIFIER_HEAD(h) ((h)->ready = 1)
static int blocking_notifier_chain_register(struct blocking_notifier_head *h,
                                           struct notifier_block *n)
{
    CHECK(h->ready && !h->listener && n == &panel);
    if (notifier_error)
        return -EBUSY;
    h->listener = n;
    return 0;
}
int blocking_notifier_chain_unregister(struct blocking_notifier_head *h,
                                       struct notifier_block *n)
{
    CHECK(h->ready && h->listener == n);
    h->listener = NULL;
    return 0;
}
static int blocking_notifier_call_chain(struct blocking_notifier_head *h,
                                        unsigned long cap, void *data)
{
    CHECK(h->ready && h->listener == &panel && data == &bd);
    panel.cap = cap;
    panel.events++;
    return 0;
}
static struct thermal_cooling_device *thermal_of_cooling_device_register(
        void *node, char *name, void *data, const struct thermal_cooling_device_ops *ops)
{
    unsigned long current = ULONG_MAX, max = 0;
    CHECK(node && !strcmp(name, "panel0-backlight") && data == &slot && !published);
    thermal.devdata = data;
    /* The core may query state and apply a vote before registration returns. */
    CHECK(!ops->get_cur_state(&thermal, &current) && current == 0);
    CHECK(!ops->get_max_state(&thermal, &max) && max > 0);
    CHECK(!notifier_error);
    if (thermal_error)
        return thermal_error == 1 ? ERR_PTR(-ENODEV) : NULL;
    published = 1;
    if (early_vote) {
        CHECK(!ops->set_cur_state(&thermal, max));
        CHECK(panel.events == 1);
    }
    return &thermal;
}
static void thermal_cooling_device_unregister(struct thermal_cooling_device *cdev)
{
    CHECK(published && cdev == &thermal);
    published = 0;
}
"""

TESTS = r"""
static void check_errors(void)
{
    struct device no_cells = { NULL };
    bd.props.max_brightness = 16383;
    CHECK(backlight_cdev_register(NULL, &bd, &panel) == ERR_PTR(-EINVAL));
    CHECK(backlight_cdev_register(&dev, NULL, &panel) == ERR_PTR(-EINVAL));
    CHECK(backlight_cdev_register(&dev, &bd, NULL) == ERR_PTR(-EINVAL));
    CHECK(backlight_cdev_register(&no_cells, &bd, &panel) == ERR_PTR(-ENODEV));
    alloc_error = 1;
    CHECK(backlight_cdev_register(&dev, &bd, &panel) == ERR_PTR(-ENOMEM));
    alloc_error = 0;
    notifier_error = 1;
    CHECK(backlight_cdev_register(&dev, &bd, &panel) == ERR_PTR(-EBUSY));
    notifier_error = 0;
    thermal_error = 1;
    CHECK(backlight_cdev_register(&dev, &bd, &panel) == ERR_PTR(-ENODEV));
    CHECK(!slot.notifier_head.listener);
    thermal_error = 2;
    CHECK(backlight_cdev_register(&dev, &bd, &panel) == NULL);
    CHECK(!slot.notifier_head.listener && !published);
    thermal_error = 0;
    backlight_cdev_unregister(NULL);
}

static void check_panel(unsigned long full, int vote)
{
    unsigned long step = full > 255 ? full / 255 : 1;
    unsigned long max = 0, current = ULONG_MAX;
    struct sde_cdev *cdev;
    early_vote = vote;
    bd.props.max_brightness = (int)full;
    panel = (struct notifier_block){ full, 0 };
    cdev = backlight_cdev_register(&dev, &bd, &panel);
    CHECK(cdev == &slot && cdev->cdev == &thermal && published);
    CHECK(!sde_cdev_ops.get_max_state(&thermal, &max) && max == full / step);
    CHECK(!sde_cdev_ops.get_cur_state(&thermal, &current));
    CHECK(current == (vote ? max : 0) && panel.events == (unsigned int)vote);
    CHECK(panel.cap == full - current * step);
    for (unsigned long i = 0; i <= 2 * max; ++i) {
        unsigned long state = i > max ? 2 * max - i : i;
        unsigned int events = panel.events + (state != current);
        CHECK(!sde_cdev_ops.set_cur_state(&thermal, state));
        CHECK(!sde_cdev_ops.set_cur_state(&thermal, state));
        CHECK(sde_cdev_ops.set_cur_state(&thermal, max + 1) == -EINVAL);
        CHECK(sde_cdev_ops.set_cur_state(&thermal, ULONG_MAX) == -EINVAL);
        CHECK(!sde_cdev_ops.get_cur_state(&thermal, &current) && current == state);
        CHECK(panel.cap == full - state * step && panel.events == events);
        if (full == 16383 && state == 255)
            CHECK(max == 255 && panel.cap == 63);
    }
    CHECK(panel.cap == full);
    backlight_cdev_unregister(cdev);
    CHECK(!published);
}

int main(void)
{
    unsigned long levels[] = { 1, 200, 254, 255, 256, 509, 510, 1023, 4095,
                               8191, 16383, 65535 };
    for (size_t i = 0; i < sizeof(levels) / sizeof(levels[0]); ++i) {
        check_panel(levels[i], 0);
        check_panel(levels[i], 1);
    }
    check_errors();
    puts("PASS backlight cooling: 12 ranges, initial/early votes, full sweeps, errors");
    return 0;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--modules-root", type=Path, default=Path.cwd())
    parser.add_argument("--source", type=Path, help="override the display driver file")
    parser.add_argument("--zig", type=Path, help="use zig cc instead of the host C compiler")
    args = parser.parse_args()
    source = (args.source or args.modules_root / DRIVER).read_text(encoding="utf-8")
    driver = source[source.index("#define BRIGHTNESS_CDEV_MAX"):]
    compiler = [str(args.zig), "cc"] if args.zig else [os.environ.get("HOSTCC", "cc")]
    flags = ["-std=gnu11", "-Wall", "-Wextra", "-Werror"]
    if os.name != "nt":
        flags += ["-fsanitize=undefined", "-fno-sanitize-recover=undefined"]
    with tempfile.TemporaryDirectory() as tmp:
        unit = Path(tmp) / "backlight.c"
        binary = Path(tmp) / ("backlight.exe" if os.name == "nt" else "backlight")
        unit.write_text(STUBS + "\n" + driver + "\n" + TESTS, encoding="utf-8")
        subprocess.run(compiler + flags + [str(unit), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as error:
        raise SystemExit(error.returncode) from None
