#!/usr/bin/env python3
"""Compile CNSS against each MHI backend, including the native CESTA pair."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = root / 'qcom/opensource/wlan/platform/cnss2'
pci = (source / 'pci.c').read_text()
qcom = (source / 'pci_qcom.c').read_text()
fixture = Path(__file__).with_suffix('.c').read_text()
assert fixture.count('/* PRODUCTION FUNCTION */') == 1


def extract(text, name, count=1):
    pattern = rf'^(?:static )?(?:void|int) {name}\([^;{{]*?\)\s*\{{.*?^\}}'
    functions = re.findall(pattern, text, re.M | re.S)
    assert len(functions) == count, name
    return functions


common = [extract(qcom, 'cnss_pci_update_drv_supported')[0],
          extract(pci, 'cnss_pci_select_drv')[0], extract(pci, 'cnss_pci_finish_drv')[0],
          extract(pci, 'cnss_pci_runtime_resume')[0], extract(qcom, '__cnss_set_pci_link')[0]]
suspend = extract(pci, 'cnss_mhi_pm_fast_suspend', 2)
resume = extract(pci, 'cnss_mhi_pm_fast_resume', 2)
wake = extract(pci, 'cnss_mhi_device_get_sync_atomic', 2)
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / 'test.c'
    for misc, native, active in ((0, 0, 0), (1, 0, 0), (2, 0, 0), (0, 1, 0),
                                 (0, 1, 1), (1, 1, 1)):
        exe = Path(tmp) / f'test-{misc}-{native}-{active}'
        backend = 0 if misc else 1
        functions = common + [suspend[backend], resume[backend], wake[backend],
                              extract(pci, 'cnss_pci_force_wake_request_sync')[0],
                              extract(pci, 'cnss_pci_force_wake_release')[0]]
        path.write_text(fixture.replace('/* PRODUCTION FUNCTION */', '\n'.join(functions)))
        subprocess.run([os.environ.get('CC', 'cc'), '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                        '-Wno-unused-parameter', '-Wno-unused-but-set-variable', '-fsanitize=undefined', '-fno-sanitize-recover=all',
                        f'-DCONFIG_MHI_BUS_MISC={misc}', f'-DMHI_HAS_PCIE_DRV_PM={native}',
                        f'-DMHI_HAS_ACTIVE_ATOMIC_WAKE={active}',
                        str(path), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
print('PASS CNSS DRV capability: legacy/native/stub MHI, Canoe/CanoeP Peach CESTA, mismatched DT, FW bits, timeout, Gen2 rollback, runtime errors and resume ownership')
