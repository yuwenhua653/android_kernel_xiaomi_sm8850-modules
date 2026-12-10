#!/usr/bin/env bash
# C object qualification only: no modpost, CRC, signature or loadability claim.
set -euo pipefail
: "${KERNEL_BUILD:?prepared ARM64 Linux 6.18 output required}"
: "${OUT_DIR:?separate object output directory required}"
here=$(cd "$(dirname "$0")" && pwd)
modules=$(realpath "$here/../..")
mkdir -p "$OUT_DIR"
out=$(realpath "$OUT_DIR")
make -C "$KERNEL_BUILD" ARCH=arm64 LLVM=1 -j"${JOBS:-2}" \
    M="$modules/qcom/opensource/eva-kernel" MO="$out/eva-kernel" msm-eva.o
make -C "$KERNEL_BUILD" ARCH=arm64 LLVM=1 -j"${JOBS:-2}" \
    M="$modules/qcom/opensource/securemsm-kernel" MO="$out/securemsm-kernel" \
    smmu-proxy/qti-smmu-proxy-canoe.o
make -C "$KERNEL_BUILD" ARCH=arm64 LLVM=1 -j"${JOBS:-2}" \
    drivers/dma-buf/heaps/canoe_camera_heap.o
for object in "$out/eva-kernel/msm-eva.o" \
    "$out/securemsm-kernel/smmu-proxy/qti-smmu-proxy-canoe.o" \
    "$KERNEL_BUILD/drivers/dma-buf/heaps/canoe_camera_heap.o"; do
    llvm-readelf -h "$object" > "$out/object-header.txt"
    grep -q 'Machine:.*AArch64' "$out/object-header.txt"
done
llvm-nm -u "$out/eva-kernel/msm-eva.o" > "$out/eva-undefined.txt"
if grep -Eq 'mem_buf_|msm_dma_|dma_buf_.*cpu_access_partial' "$out/eva-undefined.txt"; then
    echo 'FAIL EVA still references a legacy memory provider' >&2
    exit 1
fi
# Drain LLVM output before grep: grep -q can close a pipe early under pipefail.
llvm-nm --defined-only "$out/securemsm-kernel/smmu-proxy/qti-smmu-proxy-canoe.o" > "$out/provider-defined.txt"
for symbol in qcom_camera_eva_pin qcom_camera_eva_unpin qcom_camera_alloc_legacy; do
    grep -q " U $symbol$" "$out/eva-undefined.txt"
    grep -q " T $symbol$" "$out/provider-defined.txt"
done
echo 'PASS complete EVA ARM64 aggregate and native memory objects; modpost/signing and handset remain unqualified'
