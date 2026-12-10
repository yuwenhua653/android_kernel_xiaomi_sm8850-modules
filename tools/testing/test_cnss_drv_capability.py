#!/usr/bin/env python3
"""Compile the production DRV capability selector with both MHI backends."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = root / 'qcom/opensource/wlan/platform/cnss2/pci_qcom.c'
match = re.search(r'^void cnss_pci_update_drv_supported\([^;{]*?\)\s*\{.*?^\}', source.read_text(), re.M | re.S)
assert match
fixture = Path(__file__).with_suffix('.c').read_text()
assert fixture.count('/* PRODUCTION FUNCTION */') == 1
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / 'test.c'
    path.write_text(fixture.replace('/* PRODUCTION FUNCTION */', match[0]))
    for config in (0, 1, 2):  # disabled, built-in, module
        exe = Path(tmp) / f'test-{config}'
        subprocess.run([os.environ.get('CC', 'cc'), '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=undefined', '-fno-sanitize-recover=all',
                        f'-DCONFIG_MHI_BUS_MISC={config}', str(path), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
print('PASS CNSS DRV capability: disabled/builtin/module MHI, missing root/OF/parent, both DT properties, stale capability reset and unrelated feature preservation')
