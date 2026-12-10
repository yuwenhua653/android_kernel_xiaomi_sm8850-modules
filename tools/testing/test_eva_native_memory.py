#!/usr/bin/env python3
"""Fault-inject the production 6.18 EVA memory functions (host UBSan)."""
from pathlib import Path
import argparse, os, re, subprocess, tempfile

here = Path(__file__).resolve().parent
modules = here.parents[1]
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--kernel', type=Path, default=modules.parent / 'kernel')
a = p.parse_args()
eva = modules / 'qcom/opensource/eva-kernel/msm/eva'
proxy = modules / 'qcom/opensource/securemsm-kernel/smmu-proxy/qti-smmu-proxy-canoe.c'

def functions(file, names):
    source = file.read_text()
    result = ''
    for name in names:
        m = re.search(r'^(?:static )?[a-zA-Z_][^\n;{}]*?\b'+re.escape(name)+r'\([^;{]*?\)\s*\{.*?^\}', source, re.M|re.S)
        assert m, name
        result += m[0]+'\n'
    return result

header = (a.kernel/'include/linux/firmware/qcom/camera-dmabuf.h').read_text()
enums = '\n'.join(re.findall(r'enum qcom_camera_(?:region|heap_op) \{.*?\};', header, re.S))
cases = {
 'cpu': functions(eva/'cvp_smem.c', ['msm_cvp_smem_cache_operations']) + functions(eva/'msm_cvp_buf.c', ['msm_cvp_dma_buf_vmap', 'msm_cvp_dma_buf_vunmap']),
 'map': functions(eva/'cvp_smem.c', ['cvp_validate_dma_span', 'msm_dma_get_device_address', 'msm_dma_put_device_address']),
 'span': functions(eva/'cvp_smem.c', ['cvp_validate_dma_span']),
 'pin': enums + '\n' + functions(a.kernel/'drivers/dma-buf/heaps/canoe_camera_heap.c', ['qcom_camera_heap_transaction']) + functions(proxy, ['camera_eva_region', 'camera_eva_query', 'qcom_camera_eva_pin', 'qcom_camera_eva_unpin']) + functions(eva/'cvp_smem.c', ['cvp_pin_buffer_flags', 'cvp_unpin_buffer']),
 'alloc': enums + '\n' + functions(eva/'cvp_smem.c', ['cvp_alloc_buffer', 'alloc_dma_mem']),
}
with tempfile.TemporaryDirectory() as tmp:
    for name, code in cases.items():
        fixture = (here/f'eva_memory_{name}.c').read_text()
        assert fixture.count('/* PRODUCTION FUNCTIONS */') == 1
        c=Path(tmp)/(name+'.c'); exe=Path(tmp)/name
        c.write_text(fixture.replace('/* PRODUCTION FUNCTIONS */', code))
        subprocess.run([os.environ.get('CC','cc'), '-std=gnu11','-Wall','-Wextra','-Werror','-Wformat-security','-Wno-unused-parameter','-fsanitize=undefined','-fno-sanitize-recover=all',str(c),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
        print('PASS EVA native memory '+name, flush=True)
