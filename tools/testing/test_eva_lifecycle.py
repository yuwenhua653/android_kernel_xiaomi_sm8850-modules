#!/usr/bin/env python3
"""Compile production EVA lifetime functions with fault-injected dependencies."""
from pathlib import Path
import os,re,subprocess,tempfile
here=Path(__file__).resolve().parent
eva=here.parents[1]/'qcom/opensource/eva-kernel/msm/eva'
def functions(file,names):
 source=(eva/file).read_text(); result=''
 for name in names:
  m=re.search(r'^(?:static )?[a-zA-Z_][^\n;{}]*?\b'+name+r'\([^;{]*?\)\s*\{.*?^\}',source,re.M|re.S)
  assert m,name
  result+=m[0]+'\n'
 return result
cases={
 'dspownership':functions('msm_cvp_dsp.c',['cvp_hyp_assign_to_dsp','cvp_hyp_assign_from_dsp','cvp_dsp_shutdown','cvp_dsp_send_hfi_queue']),
 'memcdsp':functions('msm_cvp_res_parse.c',['msm_cvp_populate_mem_cdsp']),
 'mmrm':functions('msm_cvp_clocks.c',['msm_cvp_mmrm_deregister']),
 'core':functions('cvp_hfi.c',['__load_fw','__unload_fw','iris_hfi_core_init','iris_hfi_core_release']),
 'hwfence':functions('cvp_hfi.c',['__hwfence_regs_unmap','__hwfence_regs_map']),
 'resources':functions('cvp_hfi.c',['__init_resources','__deinit_resources']),
 'ipcc':functions('cvp_smem.c',['msm_cvp_map_ipcc_regs','msm_cvp_unmap_ipcc_regs']),
}
with tempfile.TemporaryDirectory() as tmp:
 for name,code in cases.items():
  c=Path(tmp)/(name+'.c');exe=Path(tmp)/name
  fixture=(here/f'eva_lifecycle_{name}.c').read_text()
  assert fixture.count('/* PRODUCTION FUNCTIONS */')==1
  c.write_text(fixture.replace('/* PRODUCTION FUNCTIONS */',code))
  subprocess.run([os.environ.get('CC','cc'),'-std=gnu11','-Wall','-Wextra','-Werror','-Wno-unused-parameter','-Wno-unused-variable','-Wno-unused-but-set-variable','-fsanitize=undefined','-fno-sanitize-recover=all',str(c),'-o',str(exe)],check=True)
  subprocess.run([str(exe)],check=True)
  print('PASS EVA lifecycle '+name,flush=True)
