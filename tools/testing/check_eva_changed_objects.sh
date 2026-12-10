#!/usr/bin/env bash
# Object qualification only: does not claim a linked, signed or loadable module.
set -euo pipefail
: "${KERNEL_BUILD:?prepared ARM64 Linux 6.18 output required}"
: "${OUT_DIR:?separate EVA object output directory required}"
here=$(cd "$(dirname "$0")" && pwd)
src=$(realpath "$here/../../qcom/opensource/eva-kernel")
mkdir -p "$OUT_DIR"
out=$(realpath "$OUT_DIR")
objects=(msm/eva/cvp.o msm/eva/cvp_fw_load.o msm/eva/cvp_hfi.o
         msm/eva/msm_cvp_dsp.o msm/eva/msm_cvp_res_parse.o
         msm/eva/vm/cvp_vm_main.o)
make -C "$KERNEL_BUILD" ARCH=arm64 LLVM=1 -j"${JOBS:-2}" \
    M="$src" MO="$out" "${objects[@]}"
for object in "${objects[@]}"; do
    llvm-readelf -h "$out/$object" | grep -q 'Machine:.*AArch64'
done
echo 'PASS six changed EVA ARM64 objects; complete module/modpost/signing and handset remain unqualified'
