// SPDX-License-Identifier: GPL-2.0-only
/*
 * Early P11U handoff for the myron v19 DTBO. Wait briefly for a
 * physical Volume Up veto, then attempt DSI once before Composer.
 * Supply validation and RPMh publication are identical to v22.
 */
#define pr_fmt(fmt) "MYRON23 " fmt
#include <linux/delay.h>
#include <linux/ktime.h>
#include <linux/input.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/regulator/consumer.h>
#include <linux/workqueue.h>
#include "myron_panel_trial.h"

#define PRIMARY "/soc/qcom,dsi-display-primary"
#define PANEL "qcom,mdss_dsi_p11u_42_0d_0a_dsc_cmd"

#define VETO_MS 1500

static bool allowed, listening;
enum handoff_state {
	HANDOFF_WAIT,
	HANDOFF_STOP,
	HANDOFF_STARTED,
};

static atomic_t state = ATOMIC_INIT(HANDOFF_WAIT);

bool myron_panel_ready(void)
{
	return smp_load_acquire(&allowed);
}

/* No sleeps here: Composer chooses its backend during service startup. */
void myron_panel_checkpoint(const char *name)
{
	pr_notice("stage=%s\n", name);
}

static const struct rail {
	const char *node, *name, *prop, *reg;
	u32 min_uv, max_uv;
} rails[] = {
	{"rpmh-regulator-l12b-e0", "L12B_E0", "vddio-supply", "pmh0101_l12", 1200000, 1800000},
	{"rpmh-regulator-l13b-e0", "L13B_E0", "vci-supply", "pmh0101_l13", 3000000, 3000000},
};

static bool str_is(struct device_node *np, const char *key, const char *s)
{
	const char *val;

	return np && !of_property_read_string(np, key, &val) && !strcmp(val, s);
}

static bool u32_is(struct device_node *np, const char *prop, u32 expect)
{
	u32 val;

	return np && !of_property_read_u32(np, prop, &val) && val == expect;
}

static bool check_rail(struct device_node *np, struct device_node *dsi,
		       const struct rail *r)
{
	struct device_node *child __free(device_node) = of_parse_phandle(dsi, r->prop, 0);
	struct device_node *proxy __free(device_node) = of_parse_phandle(np, "proxy-supply", 0);

	return np && child && proxy == child && child->parent == np &&
		of_get_available_child_count(np) == 1 && of_device_is_available(child) &&
		of_device_is_compatible(np, "qcom,rpmh-vrm-regulator") &&
		str_is(np, "status", "reserved") && !of_node_check_flag(np, OF_POPULATED) &&
		str_is(np, "qcom,resource-name", r->name) &&
		str_is(np, "qcom,regulator-type", "pmic7-ldo") &&
		str_is(child, "regulator-name", r->reg) &&
		u32_is(child, "regulator-min-microvolt", r->min_uv) &&
		u32_is(child, "regulator-max-microvolt", r->max_uv) &&
		u32_is(child, "qcom,init-voltage", r->max_uv) &&
		of_property_present(child, "qcom,proxy-consumer-enable");
}

/* A late supplier cannot rely on a boot-time fw_devlink edge that was
 * skipped while its node was reserved. Create the sync-only relationship
 * after device_pm_add(), before probe can release the RPMh boot vote.
 * Core drops it when DSI has bound and taken its own normal votes.
 */
struct supplier_add {
	struct notifier_block nb;
	struct device_node *np;
	struct device *dsi;
	bool linked;
};

static int supplier_event(struct notifier_block *nb, unsigned long evt, void *data)
{
	struct supplier_add *s = container_of(nb, struct supplier_add, nb);
	struct device *dev = data;

	if (evt == BUS_NOTIFY_ADD_DEVICE && dev->of_node == s->np)
		s->linked = !!device_link_add(s->dsi, dev, DL_FLAG_SYNC_STATE_ONLY);
	return NOTIFY_DONE;
}

static bool is_bound(struct device *dev)
{
	bool bound;

	device_lock(dev);
	bound = device_is_bound(dev);
	device_unlock(dev);
	return bound;
}

static int publish(struct device *rsc, struct device *dsi,
		   struct device_node *np, const char *name)
{
	struct supplier_add s = {
		.nb.notifier_call = supplier_event, .np = np, .dsi = dsi,
	};
	struct platform_device *pd;
	struct property *status = of_find_property(np, "status", NULL);
	int ret;

	if (!status || !str_is(np, "status", "reserved"))
		return -EINVAL;

	myron_panel_checkpoint(name);
	ret = bus_register_notifier(&platform_bus_type, &s.nb);
	if (ret)
		return ret;
	ret = of_remove_property(np, status);
	if (!ret) {
		/* CONFIG_OF_DYNAMIC is off on the paired #19 kernel. */
		pd = of_platform_device_create(np, NULL, rsc);
		ret = pd && s.linked ? 0 : -ENODEV;
		pr_notice("%s created=%d link=%d bound=%d\n", name, !!pd, s.linked,
			  pd && is_bound(&pd->dev));
	}
	bus_unregister_notifier(&platform_bus_type, &s.nb);
	return ret;
}

static int prepare(struct platform_device *dsi)
{
	struct device_node *node = dsi->dev.of_node;
	struct device_node *rsc __free(device_node) =
			of_find_node_by_path("/soc/rsc@18900000");
	struct device_node *vddd __free(device_node) =
			of_parse_phandle(node, "vddd-supply", 0);
	struct device_node *guard __free(device_node) =
			of_get_child_by_name(rsc, "rpmh-regulator-l11b-e0");
	struct device_node *l12 __free(device_node) = of_get_child_by_name(rsc, rails[0].node);
	struct device_node *l13 __free(device_node) = of_get_child_by_name(rsc, rails[1].node);
	struct platform_device *parent;
	int ret;

	if (!rsc || !of_device_is_compatible(rsc, "qcom,canoe-apps-rpmh-rsc") ||
	    !of_device_is_compatible(node, "qcom,dsi-display") ||
	    !str_is(node, "label", "primary") ||
	    !str_is(guard, "status", "reserved") || !str_is(guard, "qcom,resource-name", "L11B_E0") ||
	    !str_is(vddd, "regulator-name", "display_panel_vddd_p11u") ||
	    !of_device_is_compatible(vddd, "regulator-fixed") ||
	    !u32_is(vddd, "regulator-min-microvolt", 1200000) ||
	    !u32_is(vddd, "regulator-max-microvolt", 1200000) ||
	    !check_rail(l12, node, &rails[0]) || !check_rail(l13, node, &rails[1])) {
		pr_err("DT_MISMATCH expected reserved L11B/L12B/L13B and P11U supplies\n");
		return -EINVAL;
	}

	parent = of_find_device_by_node(rsc);
	if (!parent)
		return -ENODEV;
	if (!is_bound(&parent->dev)) {
		ret = -ENODEV;
		goto out;
	}
	ret = publish(&parent->dev, &dsi->dev, l12, rails[0].name);
	if (!ret)
		ret = publish(&parent->dev, &dsi->dev, l13, rails[1].name);
out:
	put_device(&parent->dev);
	return ret;
}

static int check_supplies(struct device *dev)
{
	static const char *const keys[] = {"vddio", "vci", "vddd"};
	struct regulator *r;
	int i, n;

	for (i = 0; i < ARRAY_SIZE(keys); i++) {
		for (n = 0; n < 24; n++) {
			/* Optional lookup rejects dummy regulators. No vote here. */
			r = regulator_get_optional(dev, keys[i]);
			if (!IS_ERR(r) || PTR_ERR(r) != -EPROBE_DEFER)
				break;
			msleep(150);
		}
		pr_notice("supply=%s lookup=%d\n", keys[i], PTR_ERR_OR_ZERO(r));
		if (IS_ERR(r))
			return PTR_ERR(r);
		regulator_put(r);
	}
	return 0;
}

static void handoff(void)
{
	struct device_node *node __free(device_node) = of_find_node_by_path(PRIMARY);
	struct platform_device *dsi = node ? of_find_device_by_node(node) : NULL;
	int ret;

	pr_notice("AUTO_START uptime_ms=%llu\n",
		  ktime_get_boottime_ns() / NSEC_PER_MSEC);
	myron_panel_checkpoint("trigger");
	if (!node || !dsi) {
		pr_err("STOP no primary device\n");
		return;
	}

	ret = prepare(dsi);
	if (!ret)
		ret = check_supplies(&dsi->dev);
	if (ret) {
		pr_err("STOP supplies rc=%d; gate remains closed\n", ret);
	} else {
		ret = myron_publish_system_heap();
		if (ret)
			pr_err("heap qcom,system error=%d\n", ret);
		myron_panel_checkpoint("attach-primary");
		smp_store_release(&allowed, true);
		/* Probe if needed. Never unbind an already attached device. */
		ret = device_attach(&dsi->dev);
		pr_notice("attach=%d dsi_bound=%d\n", ret, is_bound(&dsi->dev));
	}
	put_device(&dsi->dev);
}

static void auto_start(struct work_struct *work)
{
	if (atomic_cmpxchg(&state, HANDOFF_WAIT, HANDOFF_STARTED) == HANDOFF_WAIT)
		handoff();
}

static DECLARE_DELAYED_WORK(auto_work, auto_start);

/* Pressing or holding the physical key during the grace period vetoes
 * this boot only. Releasing or pressing it again must not re-arm SDE.
 */
static void veto(const char *why)
{
	if (atomic_cmpxchg(&state, HANDOFF_WAIT, HANDOFF_STOP) == HANDOFF_WAIT)
		pr_notice("SKIP_HANDOFF reason=%s\n", why);
}

static void trial_event(struct input_handle *input, unsigned int type,
			unsigned int code, int value)
{
	if (type == EV_KEY && code == KEY_VOLUMEUP && value)
		veto("volume-up");
}

static int trial_connect(struct input_handler *handler, struct input_dev *dev,
			 const struct input_device_id *id)
{
	struct input_handle *h;
	unsigned long flags;
	int ret;

	if (!dev->dev.parent || !dev->dev.parent->of_node ||
	    !of_device_is_compatible(dev->dev.parent->of_node, "gpio-keys") ||
	    !test_bit(KEY_VOLUMEUP, dev->keybit))
		return -ENODEV;
	h = kzalloc(sizeof(*h), GFP_KERNEL);
	if (!h)
		return -ENOMEM;
	h->dev = dev;
	h->handler = handler;
	h->name = "myron23-panel";
	ret = input_register_handle(h);
	if (ret)
		goto free_handle;
	ret = input_open_device(h);
	if (ret) {
		input_unregister_handle(h);
		goto free_handle;
	}

	/* input_open_device() need not replay a key already down. */
	spin_lock_irqsave(&dev->event_lock, flags);
	if (test_bit(KEY_VOLUMEUP, dev->key))
		veto("held-volume-up");
	spin_unlock_irqrestore(&dev->event_lock, flags);
	if (atomic_read(&state) == HANDOFF_WAIT &&
	    schedule_delayed_work(&auto_work, msecs_to_jiffies(VETO_MS)))
		pr_notice("AUTO_PENDING grace_ms=%d\n", VETO_MS);
	return 0;

free_handle:
	kfree(h);
	return ret;
}

static void trial_disconnect(struct input_handle *handle)
{
	veto("gpio-keys-removed");
	input_close_device(handle);
	input_unregister_handle(handle);
	kfree(handle);
}

static const struct input_device_id trial_ids[] = {
	{ .flags = INPUT_DEVICE_ID_MATCH_EVBIT, .evbit = { BIT(EV_KEY) } },
	{ }
};
static struct input_handler trial_handler = {
	.event = trial_event, .connect = trial_connect, .disconnect = trial_disconnect,
	.name = "myron23-panel", .id_table = trial_ids,
};

void myron_panel_arm(const char *selector)
{
	int ret;

	if (strcmp(selector, PANEL) ||
	    (!of_machine_is_compatible("qcom,canoe") &&
	     !of_machine_is_compatible("qcom,canoep"))) {
		pr_notice("DISARMED selector or board mismatch\n");
		return;
	}
	ret = input_register_handler(&trial_handler);
	listening = !ret;
	pr_notice("key handler rc=%d, gpio-keys required for auto handoff\n", ret);
}

void myron_panel_stop(void)
{
	atomic_cmpxchg(&state, HANDOFF_WAIT, HANDOFF_STOP);
	if (listening)
		input_unregister_handler(&trial_handler);
	cancel_delayed_work_sync(&auto_work);
}

MODULE_VERSION("myron-v23");
