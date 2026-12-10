# v53 handset follow-up / v54 DRV negotiation

## Standby evidence and change

The v53 handset reports `schedutil` for both CPU policies and the intended
boot argument. In the retained kernel-log window there are 24 s2idle
entries, 24 matching aborts at PCI endpoint 0000:01:00.0 (`-EAGAIN`), and
764 MHI SUSPEND failures with `-EOPNOTSUPP`. A reported two percentage point
loss over about half an hour does not qualify overnight standby.

CNSS selected DRV from the PCIe DT property and advertised it to firmware,
although this 6.18 kernel has no CONFIG_MHI_BUS_MISC fast-PM implementation.
The fast suspend/resume wrappers in pci.c therefore return -EOPNOTSUPP.
The DRV flag also selects the PCI link transition and whether D3/device
disable is skipped; replacing just the fast helper with normal M3 would
mix incompatible transition pairs.

Gate DRV negotiation on the actual MHI backend before firmware feature
negotiation and PCI event registration. Clear a stale advertised feature,
preserve unrelated features, and retain DT gating on a vendor backend.
The existing non-DRV suspend/resume pair performs MHI M3 and PCI D3/link
transitions with its existing error and rollback handling. No error is
converted to success, and no runtime power policy is disabled.

Primary reference for the standard MHI API pairing is Linux 6.18
drivers/net/wireless/ath/ath12k/mhi.c (ATH12K_MHI_SUSPEND/RESUME), as present
in kernel commit 6caad00972f3998dd2c01c8e979ac6e9c2c96289. This is an API
reference, not evidence that the vendor WCN7860 firmware has passed the
changed transition on a physical handset.

Validation: test_cnss_drv_capability.py compiles the real selector under
disabled, built-in and module MHI configurations, with all combinations of
missing root/OF/parent and the two DT properties; it checks stale-feature
clearing and preservation of unrelated flags under UBSan. Full ARM64 CNSS
build, signed module graph and physical suspend/resume remain separate
validation gates. Test association, repeated screen-off/on, WoW wake and
standby before treating the change as qualified.

## Camera evidence and remaining work

The primary OVX9500 sensor is acquired. The first observed pipeline fails
opening `/dev/cvp` with ENOENT, followed by EVA session creation and
MCTFAlign initialization failures. The provider then aborts on a 5790 ms
VendorSession-flush timeout. CCI NACKs at slave 0x5a occur during probing
after this provider restart; they do not establish the cause of the first
preview failure.

The shipped 102-module graph omits msm-eva. The FastRPC user library also
discovers only LPASS/ADSP instances; CDSP handle creation resolves to domain
-1, and cdsprpcd repeatedly reports its domain down. The v53 configuration
already has CONFIG_QCOM_MYRON_PAS_CDSP=y, with demand-started CDSP, so simply
enabling that symbol again is not a fix. Determine remoteproc state,
firmware/supplier readiness and the demand-start client before changing
CDSP startup policy.

EVA requires a separate build and lifetime review before shipping. In
particular msm_cvp_populate_context_bank still installs a legacy
iommu_set_fault_handler on a DMA domain, while its callback sleeps. A safe
6.18 observer must respect callback context and teardown; neither a fake
device node nor a forced-success HAL/driver path repairs this dependency.
v54's paired WLAN build intentionally retains the v53 camera graph. An
additional EVA compile qualification must not be mistaken for a signed,
loadable, physically verified camera fix.

No user capture archive, firmware blob or private identifier is included
in this source change.
