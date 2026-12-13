#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the primary P11U brightness ABI before exporting the module set."""
from pathlib import Path
import argparse
import shutil
import subprocess

panel = 'xiaomi p11u 42 0d 0a cmd mode dsc dsi panel'
value = 'panel_name=mdss_dsi_p11u_42_0d_0a_dsc_cmd\n'


def require(ok, reason):
    if not ok:
        raise SystemExit('P11U: ' + reason)


def check_source(root):
    src = (root / 'qcom/opensource/display-drivers/msm/dsi/myron_mi_clone.c').read_text()
    attach = src.partition('int myron_mi_clone_attach(')[2].partition('void myron_mi_clone_detach(')[0]
    for key in ('strcmp(display->display_type, "primary")',
                'strcmp(display->panel->name, "' + panel + '")',
                'class_create("mi_display")', 'myron_clone_groups, "disp-DSI-0"'):
        require(key in attach, 'missing binding ' + key)
    attrs = src.partition('static struct attribute *myron_clone_attrs[] = {')[2].partition('};')[0]
    require('ATTRIBUTE_GROUPS(myron_clone);' in src and
            '#if IS_ENABLED(CONFIG_TARGET_PRODUCT_MYRON)' in attrs and
            '&dev_attr_panel_info.attr,' in attrs, 'panel_info absent from Myron sysfs group')
    show = src.partition('static ssize_t panel_info_show(')[2].partition('static DEVICE_ATTR_RO(panel_info);')
    require(show[1], 'missing read-only callback')
    body = ' '.join(show[0].split())
    for token in ('if (!state) return -ENODEV;', 'mutex_lock(&state->lock);',
                  'state->active ? sysfs_emit(buf, "' + value.rstrip() + r'\n") : -ENODEV;',
                  'mutex_unlock(&state->lock);', 'return rc;'):
        before, found, body = body.partition(token)
        require(found, 'bad panel_info_show sequence at ' + token)
    print('PASS Myron primary P11U guard, read-only panel_info and inactive-device checks')


def check_module(path):
    raw = path.read_bytes()
    require(raw[:6] == b'\x7fELF\x02\x01' and raw[16:20] == b'\x01\x00\xb7\x00' and
            b'name=msm_drm\0' in raw, 'expected ARM64 msm_drm.ko')
    symbols = subprocess.check_output([shutil.which('llvm-nm') or 'nm', '--defined-only', str(path)], text=True)
    defined = {line.split()[-1].split('.')[0] for line in symbols.splitlines() if line.strip()}
    missing = {'panel_info_show', 'dev_attr_panel_info', 'myron_clone_attrs',
               'myron_clone_groups', 'myron_mi_clone_attach'} - defined
    require(not missing, 'missing symbols ' + ', '.join(sorted(missing)))
    for text in (panel, 'disp-DSI-0', 'mi_display', value):
        require(text.encode() + b'\0' in raw, 'missing module string ' + repr(text))
    print('PASS ARM64 msm_drm.ko panel_info callback, sysfs group and exact P11U brightness name')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('modules', type=Path)
    cli.add_argument('module', type=Path, nargs='?')
    cli.add_argument('--source-only', action='store_true')
    args = cli.parse_args()
    if args.source_only == (args.module is not None):
        cli.error('provide a compiled msm_drm.ko or use --source-only')
    check_source(args.modules)
    if args.module is not None:
        check_module(args.module)
