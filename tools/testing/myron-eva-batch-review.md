# EVA follow-up draft: batching gate

The single-fix v54 workflow (48482177851) was cancelled before kernel
compilation. Do not dispatch another complete image build merely to test
one item. This draft builds on the CNSS DRV capability correction and is
not a release or a claim that camera preview is repaired.

## Implemented source changes

- Preserve firmware load/authentication errors, store the firmware cookie
  only on success, and balance the reserved-memory DT node reference.
- Check DMA parameter allocation and require the context-bank DT label.
- Use the 6.18 Qualcomm SMMU fault notifier on DMA domains. Copy the atomic
  notification into a work item before invoking sleeping diagnostics.
  Drain observers before HFI teardown; preserve child DMA/bus resources
  until that teardown finishes.
- Child-device removal must not free the parent core. Remove the correct
  sysfs group and release character-device resources on parent removal.
  Unregister the platform driver before destroying its object caches.
- Unlink context-bank list entries when child devres is released and
  unwind populated children on the reviewed parent probe error paths.

## Checks completed

`python3 tools/testing/test_eva_followup.py` compiles extracted production
functions with host C mocks and UBSan. Firmware fault injection, observer
registration/allocation failure, deferred diagnostics, idempotent observer
cleanup and parent/child removal ordering pass.

`python3 tools/testing/test_cnss_drv_capability.py` passes disabled,
built-in and module MHI capability cases. `git diff --check` passes.

These are host regression tests, not a full ARM64 module build, kernel
concurrency proof or handset validation.

## Required before inclusion in a flashable batch

- Review DSP init/thread error handling and shutdown ordering. Current
  upstream code tests kthread_run with a NULL check instead of IS_ERR and
  does not join the thread before destroying locks. DSP-init failure after
  child population also needs complete parent unwind. This draft does not
  claim to fix these remaining paths.
- Review firmware shutdown errors through all HFI callers; preserving a
  cookie in the leaf alone cannot make caller resource release safe.
- Determine why demand-started CDSP is not online; the configuration is
  already enabled. Do not force auto-boot without establishing the cause.
- Compile EVA against the actual 6.18 ARM64 output, inspect symbols and
  dependencies, then include it in the signed module/load graph.
- Verify paired images and DTBO, camera preview and repeated open/close,
  Wi-Fi suspend/resume and sustained standby on the handset.

No new workflow is dispatched by this draft, and no user capture archive
or firmware is included.
