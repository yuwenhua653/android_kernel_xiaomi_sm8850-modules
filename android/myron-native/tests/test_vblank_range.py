#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the SDE vblank range and enable paths against the DRM off/on contract."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile


def portion(text, start, end):
    p = text.index(start)
    return text[p:text.index(end, p + len(start))]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--modules-root', type=Path, required=True)
    ap.add_argument('--zig', type=Path)
    ap.add_argument('--expect-old-warning', action='store_true')
    a = ap.parse_args()
    root = a.modules_root / 'qcom/opensource/display-drivers/msm'
    drv = (root / 'msm_drv.c').read_text(encoding='utf-8')
    sde = (root / 'sde/sde_crtc.c').read_text(encoding='utf-8')
    init = portion(drv, 'ret = drm_vblank_init(ddev, priv->num_crtcs);', '\n\n\tif (kms) {')
    init = init[init.index('drm_for_each_crtc(crtc, ddev)'):]
    enable = portion(sde, '/*\n\t * Avoid drm_crtc_vblank_on during seamless DMS case',
                     'mutex_lock(&sde_crtc->crtc_lock);')
    # The SDE catalog chooses the v1 callback set at CRTC construction.
    if 'crtc_funcs = test_bit(SDE_FEATURE_HW_VSYNC_TS, kms->catalog->features) ?\n' \
            '\t\t\t&sde_crtc_funcs_v1 : &sde_crtc_funcs;' not in sde:
        raise ValueError('Review CRTC feature mapping')
    v1 = portion(sde, 'static const struct drm_crtc_funcs sde_crtc_funcs_v1 = {', '\n};')
    v0 = portion(sde, 'static const struct drm_crtc_funcs sde_crtc_funcs = {', '\n};')
    if '.get_vblank_counter = sde_crtc_get_vblank_counter,' not in v1 or 'get_vblank_counter' in v0:
        raise ValueError('Review vblank counter support')
    if (drv + sde).count('drm_crtc_set_max_vblank_count(') != 1:
        raise ValueError('Expected one counter range setup')
    code = r'''
#include <assert.h>
#include <limits.h>
#include <stdio.h>
enum { INTF_MODE_CMD, INTF_MODE_VIDEO, INTF_MODE_WB_BLOCK, INTF_MODE_WB_LINE };
struct funcs { int get_vblank_counter; };
struct state { int encoder_mask; };
struct crtc {
    struct funcs *funcs;
    struct state *state;
    int resets, inmodeset, limit, writes, warnings, ons;
};
struct dev { struct crtc pipes[2]; };
struct sde { int enabled, cached_encoder_mask; };
#define drm_for_each_crtc(c, d) for ((c)=(d)->pipes; (c)<(d)->pipes+2; ++(c))
#define sde_crtc_get_intf_mode(crtc, state) mode
#define test_bit(bit, flags) (crtc->funcs->get_vblank_counter)
static void drm_crtc_vblank_reset(struct crtc *c) {
    assert(!c->resets++ && !c->writes && !c->ons);
    c->inmodeset = 1;
}
static void drm_crtc_set_max_vblank_count(struct crtc *c, int value) {
    assert(c->resets && c->funcs->get_vblank_counter && value == INT_MAX);
    if (!c->inmodeset) ++c->warnings;
    ++c->writes;
    c->limit = value;
}
static void drm_crtc_vblank_on(struct crtc *c) {
    assert(c->limit == (c->funcs->get_vblank_counter ? INT_MAX : 0));
    ++c->ons;
    c->inmodeset = 0;
}
static void init(struct dev *ddev) {
    struct crtc *crtc;
''' + init + r'''
}
static void enable(struct crtc *crtc, int mode, int enabled) {
    struct sde sw = { enabled, 0 }, *sde_crtc = &sw;
    int intf_mode;
''' + enable + r'''
    assert(sw.cached_encoder_mask == (enabled ? 0 : crtc->state->encoder_mask));
}
int main(void) {
    struct funcs caps[2] = {{1}, {0}};
    struct state s = {7};
    struct dev d = {0};
    for (int i=0; i<2; ++i) {
        d.pipes[i].funcs = &caps[i];
        d.pipes[i].state = &s;
    }
    init(&d);
    for (int i=0; i<2; ++i) {
        struct crtc *c = &d.pipes[i];
        assert(c->resets==1 && c->inmodeset);
        enable(c, INTF_MODE_WB_BLOCK, 0);
        enable(c, INTF_MODE_WB_LINE, 0);
        assert(!c->ons && c->inmodeset);
        enable(c, INTF_MODE_CMD, 0);
        enable(c, INTF_MODE_VIDEO, 1); /* seamless */
        assert(c->ons==1 && !c->warnings);
        for (int j=0; j<1000; ++j) {
            if (j & 1) c->inmodeset = 1; /* preceding vblank_off */
            enable(c, j & 1 ? INTF_MODE_CMD : INTF_MODE_VIDEO, 0);
        }
        assert(c->ons==1001);
        assert(c->writes == (i ? 0 : EXPECT_OLD ? 1001 : 1));
        assert(c->warnings == (i || !EXPECT_OLD ? 0 : 500));
    }
    puts(EXPECT_OLD ? "PASS old driver reproduced 500 bad writes"
                    : "PASS vblank range once, 2000 wake cycles, seamless, writeback and no-counter CRTC");
}
'''
    with tempfile.TemporaryDirectory() as td:
        c = Path(td) / 'range.c'
        binary = Path(td) / ('range.exe' if sys.platform == 'win32' else 'range')
        c.write_text(code, encoding='utf-8')
        cc = [str(a.zig), 'cc'] if a.zig else ['cc']
        subprocess.run(cc + ['-std=gnu11', '-Werror', '-Wall', '-Wextra', '-UNDEBUG',
                             '-DEXPECT_OLD=%d' % a.expect_old_warning, str(c),
                             '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == '__main__':
    main()
