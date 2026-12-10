#!/usr/bin/env python3
"""Exercise the real EVA resource/fault functions with fault-injected providers."""
from pathlib import Path
import os, re, subprocess, tempfile

root = Path(__file__).resolve().parents[2]
eva = root / 'qcom/opensource/eva-kernel/msm/eva'
here = Path(__file__).resolve().parent

def functions(file, names):
    source = (eva / file).read_text()
    result = ''
    for name in names:
        found = re.search(r'^(?:static )?[a-zA-Z_][^\n;{}]*?\b'+re.escape(name)+r'\([^;{]*?\)\s*\{.*?^\}', source, re.M|re.S)
        assert found, name
        result += found[0]+'\n'
    return result

cases = {
    'hfi': functions('vm/cvp_vm_main.c', ['msm_cvp_vm_start', 'msm_cvp_vm_init_reg_and_irq']) + functions('cvp_hfi.c', ['cvp_iris_hfi_delete_device']),
    'dsp': functions('msm_cvp_dsp.c', ['cvp_dsp_send_cmd_sync', 'cvp_dsp_rpmsg_callback', 'cvp_dsp_device_init', 'cvp_dsp_device_quiesce', 'cvp_dsp_device_exit']),
    'firmware': functions('cvp_fw_load.c', ['__load_fw_to_memory', 'load_cvp_fw_impl', 'unload_cvp_fw_impl']),
    'fault': functions('msm_cvp_res_parse.c', ['msm_cvp_setup_context_bank', 'cvp_fault_work', 'cvp_fault_notify', 'cvp_fault_observer_release', 'cvp_fault_observer_register']),
}
source = (eva/'msm_cvp_res_parse.c').read_text()
types = re.search(r'^struct cvp_fault_observer \{.*?^\};', source, re.M|re.S)[0]
cases['fault'] = types+'\n'+cases['fault']
source = (eva/'cvp.c').read_text()
cases['remove'] = source[source.index('#if KERNEL_VERSION(6, 10, 0) <= LINUX_VERSION_CODE\nstatic void msm_cvp_remove'):source.index('static int msm_cvp_pm_suspend')]
with tempfile.TemporaryDirectory() as tmp:
    for name, code in cases.items():
        fixture = (here/f'eva_{name}.c').read_text()
        assert fixture.count('/* PRODUCTION FUNCTIONS */') == 1
        c=Path(tmp)/(name+'.c'); exe=Path(tmp)/name
        c.write_text(fixture.replace('/* PRODUCTION FUNCTIONS */', code))
        subprocess.run([os.environ.get('CC','cc'),'-std=gnu11','-Wall','-Wextra','-Werror','-Wformat-security','-Wno-unused-parameter','-Wno-unused-variable','-Wno-unused-but-set-variable','-fsanitize=undefined','-fno-sanitize-recover=all',str(c),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
        print('PASS EVA '+name+' production functions', flush=True)
