# EVA follow-up batch: source checkpoint, not a release

The single-fix v54 workflow (48482177851) was cancelled before kernel
compilation. The consolidated replacement recipe is prepared separately and pins the
paired source commits before dispatch. This branch contains the CNSS DRV capability fix and the EVA changes below.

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

`python3 tools/testing/test_eva_native_memory.py --kernel ../kernel`: five
new UBSan fixture groups pass. They extract the production functions and
exercise classification against all 64 VMIDs, read-only/multi-VM ACL
refusal, unknown exporters, pin overflow and reclaim/lend exclusion,
attachment handoff, DMA map/unmap failure balance, contiguous multi-entry
SG spans and the 32-bit boundary, heap references, allocation/CPU-map
failure injection, secure CPU-map refusal, cache directions, bounds and
I/O-memory vmap refusal. Sequential interleavings do not prove real
concurrent execution or firmware behavior.

The existing camera permissions/parcel/ACL fixtures also pass. Pixel EVA
allocations get only VMID 10 RW, nonpixel EVA gets only VMID 11 RW. Preview
VMID 29 read-only and trusted-camera ACLs are preserved.

`bash tools/testing/check_eva_changed_objects.sh`: the complete `msm-eva.o`,
native camera-buffer provider and kernel heap compile as AArch64 ELF with
pinned Android Clang r584948c (15323222). The script verifies the native
EVA exports and refuses remaining legacy memory-provider references.
The prepared kernel is based on 6caad00972f3998dd2c01c8e979ac6e9c2c96289
plus this batch's camera-dmabuf interface and heap pin changes. Its local
config is based on v48.config with Rust, MODVERSIONS and BTF off for C
object qualification; CFI remains enabled. This local object check does not change the release configuration.
The separate consolidated recipe builds EVA in the signed release graph. This does not test modpost, CRCs, signatures, loadability
or physical hardware.

## Native memory integration completed

- Classify imports through the actual Canoe provider. Pin the heap wrapper
  across classification and DMA attachment so LEND/RECLAIM cannot replace
  the backing during that interval. Unknown exporters fail closed.
- Map secure pixel and nonpixel buffers only through matching DT VMIDs,
  with RW ACL and granule checks. Allocate through the native provider;
  no dummy headers, guessed ACLs or ordinary-buffer fallback.
- Validate the entire DMA extent, alignment and 32-bit firmware address
  range before publishing a mapping. Unmap/detach on failure. Missing IOMMU
  is an error instead of a successful zero address.
- Balance heap references, CPU begin/end and failed allocation/map paths.
  Reject secure CPU mapping and keep optional checksums away from secure
  buffers. Bound checksums to the buffer size. Reconstruct the vmap
  descriptor for existing pointer-only consumers and refuse I/O mappings.
- Use native whole-buffer cache callbacks: the legacy partial API does not
  dispatch to the current exporters and would skip cache maintenance.
  Match begin/end directions and validate ranges without overflow.
- Keep missing-prototype diagnostics enabled. Add the shared packet
  declaration and BIT header; make genuinely file-local helpers static
  and remove two uncalled debug functions.

Kernel and module changes are a paired source update. Neither repository's
normal myron-6.18 build branch is advanced by this checkpoint.

## Initialization and shutdown follow-up

- Preserve PAS shutdown failure and the authenticated firmware cookie; a
  repeated shutdown after success is a no-op. Reject a non-positive PAS ID
  before loading/authenticating an image.
- Propagate resume and DSP shutdown failures through core release. Do not
  print DSP shutdown success on error. A failed teardown blocks a fresh
  HFI initialization from replacing live resources.
- Clean up initialized resource sets even if firmware loading never
  reached a cookie. Track completion of resource initialization to avoid
  duplicate release; unwind subcache/capability failures through bus,
  clock and regulator cleanup and preserve provider error codes.
- Deregister MMRM before releasing its clock handles. Retain both its
  handle and initialized resources if deregistration fails, permitting a
  controlled release retry without restarting already-stopped firmware.
- Abort core initialization when hardware-fence or IPCC mappings fail.
  Roll back only successful hardware-fence mappings; retain state on short
  unmap. Validate the full dma_addr_t IPCC return value, zero address and
  the entire 32-bit extent before publishing it. Pair unmap with the saved
  mapping instead of reading MMIO during teardown.
- Do not flush the PM worker while holding the mutex that it needs. Core
  shutdown invalidates the HFI state before cancelling delayed PM work.

`python3 tools/testing/test_eva_lifecycle.py`: five UBSan groups pass.
Production-function fixtures cover ten core-init failure stages, PAS/DSP/
resume/MMRM failures and release retry ordering, resource construction,
each hardware-fence map failure, short unmap, full-width IPCC DMA errors,
overflow and duplicate map/unmap. Firmware fixtures also test zero/negative
PAS IDs and shutdown cookie preservation/retry. Existing follow-up and
native-memory suites still pass. The complete ARM64 object qualification
passes with the same local-config limitations described above.

## Remaining gates

The normal HFI shutdown and failed-initialization paths now retain the PAS
cookie and all dependent resources on a refused PAS shutdown; HFI returns
the error and refuses to overwrite the live setup on a new initialization.
DSP stop and resume failures also stop cleanup. MMRM deregistration precedes
clock handle release and retains its handle on failure. IPCC and hardware
fence mappings are tracked separately from registers. The queue and normal module-removal follow-up below adds lifetime guards
and primary-VM cleanup. Forced removal and device-tree hot removal are not
qualified. Power-off callbacks still discard hardware errors; they are not
covered by the PAS success guarantee.

The paired kernel follow-up now restores CDSP automatic startup via the
existing 36-second delayed worker: original 6.12 configured auto_boot=true,
while the Myron 6.18 profile had disabled it without an established initial
client. FastRPC's kernel rproc_boot call is SSR recovery, not initial boot.
The comparison libcdsprpc presence check uses substring matching against
cdsp, so the inspected client accepts both exported name formats. The
kernel's tools/testing/myron-android/cdsp-boot-review.md records the evidence
and qualification. Firmware authentication and actual channel startup still
need the handset; do not label camera or standby fixed from source tests.

## DSP ownership and late publication follow-up

- Require a successful DSP shutdown response before changing to INACTIVE
  and reclaiming its queue. Transport errors and refusal preserve the prior
  state and ownership. A failed reclaim after acknowledged shutdown can be
  retried without sending another shutdown command.
- An INVALID channel with still-shared memory returns an error rather than
  allowing HFI cleanup to continue. UNINIT after SSR can retry reclaim;
  PROBED without a shared queue needs no shutdown RPC.
- Reject reassignment of a different address/size while a previous queue
  remains assigned. Ignore a late queue-publication request after HFI core
  deinitialization, before any queue address can be published.
- Do not mark DSP READY for an unhandled non-success queue response.
- Drop the parsed reserved-memory node reference, not the consumer's node,
  on both successful and failed CDSP memory setup.

Seven lifecycle fixture groups now pass (17 total with the two existing
five-group suites), including real production shutdown/assignment/publication
functions with timeout, refusal, reclaim failure/retry and late-publication
injection. The full EVA aggregate and provider/heap ARM64 objects pass.
The object-check script now drains LLVM output before grep to prevent
pipefail/SIGPIPE false failures. The subsequent queue/lifetime changes below replace the legacy DMA
remapping and suppress manual platform unbind.

## Queue addresses, lifetime and polling batch

- Obtain the coherent allocation's backing SG table from its allocator.
  Require a single contiguous page-backed physical extent for the CDSP
  protocol; reject unsupported layouts. Store physical address, allocator
  DMA handle and EVA context-bank IOVA separately. Never translate a DMA
  handle with phys_to_virt or publish it as a physical address.
- Map the SG table into EVA with DMA_ATTR_SKIP_CPU_SYNC: the existing CPU
  mapping is coherent, so streaming maintenance on a different alias is
  inappropriate. Validate the complete IOVA extent against the 32-bit
  firmware interface and preserve the original allocator handle for free.
  This is qualified for the page-backed reserved CMA allocation, not an
  arbitrary coherent allocator or a noncontiguous CDSP queue.
- Release primary-VM queues only after acknowledged DSP stop/reclaim and
  successful EVA firmware shutdown. Unmap before freeing; retain QDSS
  partial-unmap progress for retry. Avoid destroying an uninitialized debug
  mutex. Early shutdown before DSP initialization is a no-op.
- Pin the module while HFI resources are live, including failed shutdown.
  Drop the pin after confirmed cleanup. Suppress manual platform bind/unbind
  to protect the context-bank providers. Ordinary close may leave firmware
  initialized but power-collapsed, so normal unload can remain busy until
  core release or reboot. Forced unload/hot removal is not qualified.
- Create and check all four allocation caches before driver registration
  can publish /dev/cvp; unwind allocation/registration failures in reverse.
  Register reserved-memory cleanup and release core capabilities on remove.
- Replace two always-false value & 0 loops with actual clear checks and
  require the entire 0x5fbf NoC acknowledgement mask before proceeding.
  Timeout loops remain bounded; legacy power-off timeout error propagation
  is not redesigned by this batch.

Eleven lifecycle groups plus five follow-up and five native-memory groups
pass with UBSan (21 EVA groups). New fixtures exercise nonidentity DMA
addresses, 15 queue allocation/map refusal cases, release/retry ordering,
module pin retention, registration failure at each pool, complete/partial
NoC acknowledgements and persistent timeout. The complete ARM64 EVA,
provider and heap object check passes after these changes. The kernel guest
harness now requires loaded EVA to register its platform driver with no
manual unbind attribute; actual signed guest loading remains a CI gate.

### Vendor PM client comparison

Reviewed the public vendor-common repository at
`61b4b9d316a24b00284695cd84a86c36f5dfeb14`:
https://github.com/yuwenhua653/android_vendor_xiaomi_sm8850-common/tree/61b4b9d316a24b00284695cd84a86c36f5dfeb14

Verified Git blob IDs locally before inspecting the binaries:

- `proprietary/vendor/bin/pm-service`:
  `ea9f01d275f3053bf66929987a6598af6fe94689`
- `proprietary/vendor/lib64/libmdmdetect.so`:
  `097a9ee85d65b15794ff7951c87ff1791ccbe9b3`
- `proprietary/vendor/lib64/libperipheral_client.so`:
  `106eae59b8a80e90c0ccfc27cf4690e30d0428ad`

The inspected libmdmdetect reads remoteproc name files, normalizes names
containing remoteproc-mss to modem, and classifies slpi, modem and spss.
Its get_subsystem_info returns the unsupported result for both cdsp and
an address-prefixed remoteproc-cdsp name. The inspected pm-service has a
remoteproc character-device start path, but this alone does not establish
that it registers or starts CDSP. Therefore these files do not support a
CDSP name-compatibility fix or forcing auto_boot. The installed handset
binary hashes have not been matched to this comparison repository, and a
separate CDSP client may own startup. No binary or disassembly is committed.

The consolidated build recipe now builds the complete module with its
actual providers and includes it in the 103-module signed dependency/load
graph. CI must pass full modpost, CRC, signature and Canoe/CanoeP guest
loading before the paired six-image package including DTBO is assembled. Camera preview/open-close and WLAN
suspend/resume/long standby still require the handset.

No original user logs, firmware or private device identifiers are included.
