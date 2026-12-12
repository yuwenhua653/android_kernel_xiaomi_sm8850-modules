// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#define IS_ENABLED(x) ((x) != 0)
#define READ_ONCE(x) (x)
#define CNSS_HAS_DRV_SUPPORT (1U << 3)
#define CNSS_DRV_SUPPORT_V01 4
#define PEACH_DEVICE_ID 0x110e
enum { QCA6390_DEVICE_ID, QCA6490_DEVICE_ID, KIWI_DEVICE_ID,
	MANGO_DEVICE_ID, COLOGNE_DEVICE_ID, FIG_DEVICE_ID, CNSS_DEV_ERR_NOTIFY };
#define CNSS_MHI_SUSPEND 6
#define DISABLE_DRV 2
#define CNSS_INTERNAL_RESUME 3
#define LINK_TRAINING_RETRY_MAX_TIMES 2
#define LINK_TRAINING_RETRY_DELAY_MS 500
#define PCI_EXP_LNKSTA_CLS_5_0GB 2
#define PCI_GEN2 2
#define PCI_DEF 3
#define cnss_pr_vdbg(...) ((void)0)
#define msleep(x) ((void)0)
#define to_pci_dev(dev) ((struct pci_dev *)(dev))
#define cnss_is_device_powered_on(p) true
#define PCI_LINK_DOWN 0
#define test_bit(n, p) (!!(*(p) & (1UL << (n))))
#define cnss_pr_err(...) ((void)0)
#define cnss_pr_info(...) ((void)0)
#define cnss_pr_dbg(...) ((void)0)
#define dev_warn_once(...) ((void)0)
struct device_node { struct device_node *parent; bool supported; const char *name; };
struct device { struct device_node *of_node; };
struct pci_bus { struct device dev; };
struct pci_dev { struct device dev; struct pci_bus *bus; int device; };
struct cnss_wlan_driver {
	struct runtime_ops { int (*runtime_resume)(struct pci_dev *dev); } *runtime_ops;
};
struct cnss_plat_data {
	unsigned long driver_state;
	struct { int sw_ctrl_gpio; int wlan_sw_ctrl_gpio; } pinctrl_info;
	struct { unsigned cap_flag; } cap;
	uint64_t features;
	struct { unsigned long quirks; unsigned mhi_m2_timeout; } ctrl_params;
	bool rc_pm_control;
};
struct mhi_controller { void *mhi_dev; };
struct cnss_pci_data {
	struct pci_dev *pci_dev;
	struct cnss_plat_data *plat_priv;
	bool drv_supported, drv_connected_last, connected, pci_link_state;
	unsigned long mhi_state;
	struct cnss_wlan_driver *driver_ops;
	int device_id, cur_link_speed;
	bool pci_link_down_ind, auto_suspended;
	struct mhi_controller *mhi_ctrl;
};
static struct pci_dev *root_port;
static const char *board;
static unsigned queries;
static struct pci_dev *pcie_find_root_port(struct pci_dev *dev) { (void)dev; return root_port; }
static bool of_property_read_bool(struct device_node *node, const char *name)
{
	assert(node); queries++;
	return !strcmp(name, "qcom,drv-supported") ? node->supported : !!node->name;
}
static int of_property_read_string(struct device_node *node, const char *name, const char **s)
{
	assert(node && !strcmp(name, "qcom,drv-name")); queries++;
	*s = node->name;
	return *s ? 0 : -EINVAL;
}
static bool of_machine_is_compatible(const char *name) { return !strcmp(board, name); }
static int cnss_set_feature_list(struct cnss_plat_data *p, unsigned bit) { p->features |= 1ULL << bit; return 0; }
static int cnss_clear_feature_list(struct cnss_plat_data *p, unsigned bit) { p->features &= ~(1ULL << bit); return 0; }
static bool cnss_pci_get_drv_connected(struct cnss_pci_data *pci) { return pci->connected; }
static int held, normal_release, failed_release;
static int mhi_device_get_sync(void *dev) { assert(dev); held++; return 0; }
static void mhi_device_put(void *dev) { assert(dev && held); held--; normal_release++; }
#if CONFIG_MHI_BUS_MISC
static int mhi_device_get_sync_atomic(void *dev, int timeout, bool panic)
{
	assert(dev && timeout == 60000);
	return panic ? -EIO : -EBUSY;
}
#elif MHI_HAS_ACTIVE_ATOMIC_WAKE
static int mhi_device_put_no_access(void *dev)
{
	assert(dev && held);
	held--; failed_release++;
	return 0;
}
static int mhi_device_get_active_atomic(void *dev, int timeout)
{
	if (timeout == 500) { assert(dev); held++; return 0; }
	assert(dev && timeout == 60000);
	return -ETIMEDOUT;
}
#endif
#if CONFIG_MHI_BUS_MISC
static int mhi_pm_fast_suspend(void *ctrl, bool notify) { assert(ctrl && notify); return -EAGAIN; }
static int mhi_pm_fast_resume(void *ctrl, bool notify) { assert(ctrl && notify); return -ERANGE; }
#elif MHI_HAS_PCIE_DRV_PM
static int mhi_pm_drv_suspend(void *ctrl, unsigned timeout) { assert(ctrl && timeout == 25); return -EBUSY; }
static int mhi_pm_drv_resume(void *ctrl) { assert(ctrl); return -EIO; }
#endif
static struct cnss_pci_data *active;
static int downshift_error, suspend_error, switches, handoffs, resumes;
static int cnss_set_pci_link_status(struct cnss_pci_data *p, int gen)
{
	switches++;
	if (gen == PCI_GEN2 && downshift_error)
		return downshift_error;
	p->cur_link_speed = gen;
	return 0;
}
static int cnss_pci_set_link_down(struct cnss_pci_data *p)
{
	handoffs++;
	assert(!p->drv_connected_last || p->cur_link_speed <= 2);
	return suspend_error;
}
static int cnss_pci_set_link_up(struct cnss_pci_data *p) { return 0; }
static struct cnss_pci_data *cnss_get_pci_priv(struct pci_dev *p) { return active; }
static bool cnss_pci_get_auto_suspended(struct cnss_pci_data *p) { return p->auto_suspended; }
static int cnss_auto_resume(struct device *d) { resumes++; return -ETIMEDOUT; }
static int dummy_resume(struct pci_dev *p) { return 0; }
static int fail_resume(struct pci_dev *p) { return -EIO; }
/* PRODUCTION FUNCTION */
int main(void)
{
	struct device_node parent = {0}, child = { .parent = &parent };
	struct pci_bus bus = {0};
	struct pci_dev root = { .dev.of_node = &child, .bus = &bus }, endpoint = {0};
	struct cnss_plat_data plat = {0};
	struct cnss_pci_data pci = { .pci_dev = &endpoint, .plat_priv = &plat };
	const char *boards[] = { "qcom,canoe", "qcom,canoep", "qcom,other" };
	const char *names[] = { NULL, "cesta", "lpass", "cesta-unknown" };
	for (unsigned i = 0; i < 3; i++)
	for (unsigned j = 0; j < 4; j++)
	for (unsigned topology = 0; topology < 5; topology++)
	for (unsigned props = 0; props < 16; props++) {
		board = boards[i];
		root_port = topology == 0 ? 0 : &root;
		root.dev.of_node = topology == 1 ? 0 : &child;
		child.parent = topology == 2 ? 0 : &parent;
		bus.dev.of_node = topology == 3 ? 0 : &parent;
		parent.supported = props & 1; parent.name = names[j];
		pci.device_id = props & 2 ? PEACH_DEVICE_ID : 0x1103;
		plat.rc_pm_control = props & 4;
		plat.ctrl_params.quirks = props & 8 ? 1UL << DISABLE_DRV : 0;
		pci.drv_supported = true;
		plat.cap.cap_flag = CNSS_HAS_DRV_SUPPORT | (1U << 7);
		plat.features = (1ULL << CNSS_DRV_SUPPORT_V01) | (1ULL << 8);
		queries = 0;
		cnss_pci_update_drv_supported(&pci);
		bool legacy = topology >= 3 && (parent.supported || parent.name);
		bool native = MHI_HAS_PCIE_DRV_PM && topology && topology != 3 &&
			      i < 2 && j == 1 && (props & 14) == 2;
		bool expected = CONFIG_MHI_BUS_MISC ? legacy : native;
		assert(pci.drv_supported == expected);
		assert(!!(plat.cap.cap_flag & CNSS_HAS_DRV_SUPPORT) == expected);
		assert(!!(plat.features & (1ULL << CNSS_DRV_SUPPORT_V01)) == expected);
		assert(plat.cap.cap_flag & (1U << 7));
		assert(plat.features & (1ULL << 8));
		if (!CONFIG_MHI_BUS_MISC && !MHI_HAS_PCIE_DRV_PM) assert(!queries);
	}
	struct mhi_controller ctrl = { .mhi_dev = &pci };
	pci.mhi_ctrl = &ctrl;
	pci.device_id = PEACH_DEVICE_ID;
	pci.pci_link_state = 1;
	active = &pci;
	endpoint.device = PEACH_DEVICE_ID;
	assert(!cnss_pci_force_wake_request_sync(&endpoint.dev, 0));
	assert(!cnss_pci_force_wake_release(&endpoint.dev));
	assert(!held && normal_release == 1);
	if (!CONFIG_MHI_BUS_MISC && MHI_HAS_ACTIVE_ATOMIC_WAKE) {
		assert(!cnss_pci_force_wake_request_sync(&endpoint.dev, 500));
		plat.driver_state = 1UL << CNSS_DEV_ERR_NOTIFY;
		assert(cnss_pci_force_wake_request_sync(&endpoint.dev, 500) == -EAGAIN);
		assert(!cnss_pci_force_wake_release(&endpoint.dev));
		assert(!held && failed_release == 1 && normal_release == 1);
		plat.driver_state = 0;
		assert(!cnss_pci_force_wake_request_sync(&endpoint.dev, 0));
		pci.pci_link_down_ind = true;
		assert(!cnss_pci_force_wake_release(&endpoint.dev));
		assert(!held && failed_release == 2 && normal_release == 1);
		pci.pci_link_down_ind = false;
	}
	assert(cnss_mhi_device_get_sync_atomic(&pci, 60000, false) ==
	       (CONFIG_MHI_BUS_MISC ? -EBUSY : MHI_HAS_ACTIVE_ATOMIC_WAKE ? -ETIMEDOUT : -EOPNOTSUPP));
	assert(cnss_mhi_device_get_sync_atomic(&pci, 60000, true) ==
	       (CONFIG_MHI_BUS_MISC ? -EIO : -EOPNOTSUPP));
	if (!CONFIG_MHI_BUS_MISC && MHI_HAS_ACTIVE_ATOMIC_WAKE) {
		pci.pci_link_state = PCI_LINK_DOWN;
		assert(cnss_mhi_device_get_sync_atomic(&pci, 60000, false) == -EAGAIN);
		pci.pci_link_state = 1;
		pci.pci_link_down_ind = true;
		assert(cnss_mhi_device_get_sync_atomic(&pci, 60000, false) == -EAGAIN);
		pci.pci_link_down_ind = false;
		pci.device_id = 0x1103;
		assert(cnss_mhi_device_get_sync_atomic(&pci, 60000, false) == -EOPNOTSUPP);
		pci.device_id = PEACH_DEVICE_ID;
		ctrl.mhi_dev = NULL;
		assert(cnss_mhi_device_get_sync_atomic(&pci, 60000, false) == -ENODEV);
		ctrl.mhi_dev = &pci;
	}
	plat.ctrl_params.mhi_m2_timeout = 25;
	assert(cnss_mhi_pm_fast_suspend(&pci, true) ==
	       (CONFIG_MHI_BUS_MISC ? -EAGAIN : MHI_HAS_PCIE_DRV_PM ? -EBUSY : -EOPNOTSUPP));
	assert(cnss_mhi_pm_fast_resume(&pci, true) ==
	       (CONFIG_MHI_BUS_MISC ? -ERANGE : MHI_HAS_PCIE_DRV_PM ? -EIO : -EOPNOTSUPP));
	plat.ctrl_params.quirks = 0;
	pci.drv_supported = true;
	pci.pci_link_state = 1;
	assert(cnss_pci_select_drv(&pci) == -EAGAIN && !pci.drv_connected_last);
	pci.connected = true;
	assert(!cnss_pci_select_drv(&pci) && pci.drv_connected_last);
	pci.mhi_state = 1UL << CNSS_MHI_SUSPEND;
	pci.pci_link_state = PCI_LINK_DOWN;
	pci.connected = false;
	assert(!cnss_pci_select_drv(&pci) && pci.drv_connected_last);
	pci.pci_link_state = 1;
	cnss_pci_finish_drv(&pci);
	assert(cnss_pci_select_drv(&pci) == -EBUSY && pci.drv_connected_last);
	pci.mhi_state = 0;
	cnss_pci_finish_drv(&pci);
	assert(!pci.drv_connected_last);
	active = &pci;
	struct runtime_ops ops = { .runtime_resume = dummy_resume };
	struct cnss_wlan_driver driver = { .runtime_ops = &ops };
	pci.driver_ops = &driver;
	pci.auto_suspended = true;
	assert(cnss_pci_runtime_resume(&endpoint.dev) == -ETIMEDOUT && resumes == 1);
	ops.runtime_resume = fail_resume;
	assert(cnss_pci_runtime_resume(&endpoint.dev) == -EIO && resumes == 1);
	ops.runtime_resume = dummy_resume;
	pci.auto_suspended = false;
	assert(!cnss_pci_runtime_resume(&endpoint.dev) && resumes == 1);

	pci.drv_connected_last = true;
	pci.cur_link_speed = 3;
	downshift_error = -EIO;
	assert(__cnss_set_pci_link(&pci, false) == -EIO && !handoffs && switches == 2);
	downshift_error = 0;
	suspend_error = -EBUSY;
	assert(__cnss_set_pci_link(&pci, false) == -EBUSY && handoffs == 1);
	assert(switches == 4 && pci.cur_link_speed == 3);
	suspend_error = 0;
	assert(!__cnss_set_pci_link(&pci, false) && handoffs == 2 && pci.cur_link_speed == 2);
	assert(!__cnss_set_pci_link(&pci, true) && pci.cur_link_speed == 3);

	plat.ctrl_params.quirks = 1UL << DISABLE_DRV;
	assert(!cnss_pci_select_drv(&pci) && !pci.drv_connected_last);
}
