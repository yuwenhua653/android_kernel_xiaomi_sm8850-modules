# EVA follow-up batch: source checkpoint, not a release

The single-fix v54 workflow (48482177851) was cancelled before kernel
compilation. No replacement image workflow has been dispatched. This
branch contains the CNSS DRV capability fix and the EVA changes below.

## Implemented

- Preserve firmware load/authentication errors and balance the reserved
  memory DT reference. Store a firmware cookie only after success.
- Reject missing context-bank labels and DMA parameter allocation failure.
  Use the 6.18 SMMU atomic notifier with deferred sleeping diagnostics.
- Drain fault observers, retain child DMA/bus resources through HFI
  teardown, and prevent child unbind from freeing the parent core. Release
  the correct sysfs/character-device resources and destroy caches last.
- Create the DSP thread before publishing RPMSG; handle ERR_PTR and
  registration failure. Hold a task reference until stop/put. Quiesce the
  worker and callbacks before HFI teardown and keep locks alive until HFI
  workers finish. Repeated/uninitialized exit is harmless. Propagate DSP
  initialization failure through parent cleanup.
- Reject short/NULL/negative-length RPMSG packets before reading their
  header. Validate command version before occupying the pending slot.
  Forced response-wait completion on shutdown returns ESHUTDOWN.
- Initialize HAL operations before starting consumers. Initialize HFI
  queues/locks before requesting IRQs. Report register-map ENOMEM and
  release the main IRQ if watchdog IRQ registration fails.
- On HFI deletion, quiesce both IRQs and watchdog work, cancel delayed PM
  work, drain queues, then destroy locks. Do not iounmap devm mappings a
  second time. Use the supplied HFI pointer instead of a global lookup.
- Separate unused legacy TVM message-queue code from the Canoe 6.18 host
  build. All Canoe host platform descriptors use VM_PRIMARY; no host
  caller invokes those legacy queue operations. Explicitly reject a TVM
  descriptor in this build and propagate the error. This is not a port of
  the legacy TVM transport and does not disable the native camera buffer
  protection or trusted-camera transport.
- Use native SCM definitions in the DSP path and mark file-local helpers
  static rather than disabling missing-prototype diagnostics.

## Verification completed on 2026-12-10

`python3 tools/testing/test_eva_followup.py`: five host fixture groups
pass with UBSan. Extracted production functions cover firmware failure
injection, observer failures/deferred diagnostics, DSP create/register/
quiesce/exit, packet validation, shutdown responses, IRQ unwind, VM
selection and HFI/parent-child removal ordering. A guard page checks
short packet reads. Mocks do not establish real kernel concurrency safety.

`python3 tools/testing/test_cnss_drv_capability.py`: passes disabled,
built-in and module MHI cases. `git diff --check`: passes.

`bash tools/testing/check_eva_changed_objects.sh`: all six changed C
translation units compile to AArch64 ELF with pinned Android Clang
r584948c (15323222) and kernel 6caad00972f3998dd2c01c8e979ac6e9c2c96289.
The local output is based on v48.config with Rust, MODVERSIONS and BTF
turned off for C object qualification; CFI remains enabled. Release config
and workflow files were not changed. This does not test modpost, CRCs,
signatures, loadability or physical hardware.

## Remaining gates

The complete `msm-eva.o` build currently stops in `cvp_smem.c` at the old
`linux/msm_dma_iommu_mapping.h` include. Inspection also finds old
secure_buffer/mem-buf/qcom-dma-mapping interfaces and a literal upstream
hint value of 1. Do not add dummy headers, clear ownership checks, or treat
unknown buffers as ordinary to bypass this blocker. Port secure import,
ACL classification, allocation, map/unmap and reclaim against the existing
Canoe native camera-buffer provider. Include failure unwind for IOVA
truncation and CPU mapping, and balance dma_heap_find/put.

Firmware shutdown still ignores PAS errors through the HFI call chain;
that is not fixed here. Active-session teardown needs further review.

CDSP is configured and demand-started. Canoe has no qcom,cdsp-loader node;
the legacy loader source is therefore not an established missing client.
The supplied snapshots show no ready/fatal/stop IRQ counts for CDSP but do
not establish whether a start was requested or rejected. Keep auto_boot
unchanged pending the remoteproc/client/firmware diagnosis. A comparison
with the 6.12 branch at 23e07c3b630e3ebf252a55485d5eb49f6cb9fa66 also finds
that PAS supplied pdev->name to devm_rproc_alloc there, while 6.18 uses
sysmon_name. This changes the exported remoteproc name. Whether the actual
vendor PM client depends on that difference remains unverified; do not
claim it as the cause or rename working subsystems without client evidence.

After those gates, build the complete module with its actual providers,
include it in the signed dependency/load graph, and validate the paired
six-image package including DTBO. Camera preview/open-close and WLAN
suspend/resume/long standby still require the handset.

No original user logs, firmware or private device identifiers are included.
