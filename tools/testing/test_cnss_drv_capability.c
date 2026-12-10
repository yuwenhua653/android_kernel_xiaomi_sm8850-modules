#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define IS_ENABLED(x) ((x) != 0)
#define CNSS_HAS_DRV_SUPPORT (1U << 3)
#define CNSS_DRV_SUPPORT_V01 4
#define cnss_pr_err(...) ((void)0)
#define cnss_pr_info(...) ((void)0)
#define cnss_pr_dbg(...) ((void)0)
struct device_node { struct device_node *parent; bool supported, name; };
struct pci_dev { struct { struct device_node *of_node; } dev; };
struct cnss_plat_data { struct { unsigned cap_flag; } cap; uint64_t features; };
struct cnss_pci_data { struct pci_dev *pci_dev; struct cnss_plat_data *plat_priv; bool drv_supported; };
static struct pci_dev *root_port;
static unsigned queries;
static struct pci_dev *pcie_find_root_port(struct pci_dev *dev) { (void)dev; return root_port; }
static bool of_property_read_bool(struct device_node *node, const char *name)
{
	assert(node); queries++;
	return !strcmp(name, "qcom,drv-supported") ? node->supported : node->name;
}
static int cnss_set_feature_list(struct cnss_plat_data *p, unsigned bit) { p->features |= 1ULL << bit; return 0; }
static int cnss_clear_feature_list(struct cnss_plat_data *p, unsigned bit) { p->features &= ~(1ULL << bit); return 0; }
/* PRODUCTION FUNCTION */
int main(void)
{
	struct device_node parent = {0}, child = { .parent = &parent };
	struct pci_dev root = { .dev.of_node = &child }, endpoint = {0};
	struct cnss_plat_data plat = {0};
	struct cnss_pci_data pci = { .pci_dev = &endpoint, .plat_priv = &plat };
	for (unsigned topology = 0; topology < 4; topology++) {
		for (unsigned props = 0; props < 4; props++) {
			root_port = topology == 0 ? 0 : &root;
			root.dev.of_node = topology == 1 ? 0 : &child;
			child.parent = topology == 2 ? 0 : &parent;
			parent.supported = props & 1; parent.name = props & 2;
			/* Re-evaluation must clear a stale advertisement. */
			pci.drv_supported = true;
			plat.cap.cap_flag = CNSS_HAS_DRV_SUPPORT | (1U << 7);
			plat.features = (1ULL << CNSS_DRV_SUPPORT_V01) | (1ULL << 8);
			queries = 0;
			cnss_pci_update_drv_supported(&pci);
			bool expected = IS_ENABLED(CONFIG_MHI_BUS_MISC) && topology == 3 && props;
			assert(pci.drv_supported == expected);
			assert(!!(plat.cap.cap_flag & CNSS_HAS_DRV_SUPPORT) == expected);
			assert(!!(plat.features & (1ULL << CNSS_DRV_SUPPORT_V01)) == expected);
			assert(plat.cap.cap_flag & (1U << 7));
			assert(plat.features & (1ULL << 8));
			if (!IS_ENABLED(CONFIG_MHI_BUS_MISC)) assert(!queries);
		}
	}
}
