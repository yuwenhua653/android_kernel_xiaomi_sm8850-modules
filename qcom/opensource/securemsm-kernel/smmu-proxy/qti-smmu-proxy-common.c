// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

#include <linux/cdev.h>
#include <linux/version.h>
#include "qti-smmu-proxy-common.h"
#include "smcinvoke_object.h"
#include "../include/linux/ITrustedCameraDriver.h"
#include "../include/linux/CTrustedCameraDriver.h"
#include "../include/linux/IClientEnv.h"

#define SMMU_PROXY_MAX_DEVS 1
static dev_t smmu_proxy_dev_no;
static struct class *smmu_proxy_class;
static struct cdev smmu_proxy_char_dev;

static DEFINE_MUTEX(csf_version_lock);
static struct csf_version cached_csf_version;

int smmu_proxy_get_csf_version(struct csf_version *csf_version)
{
	int ret;
	struct Object client_env = Object_NULL;
	struct Object sc_object = Object_NULL;

	struct csf_version version = {};

	if (!csf_version)
		return -EINVAL;
	mutex_lock(&csf_version_lock);
	if (cached_csf_version.arch_ver) {
		*csf_version = cached_csf_version;
		mutex_unlock(&csf_version_lock);
		return 0;
	}

	ret = trusted_camera_client_env(&client_env);
	if (ret) {
		pr_err("%s: Failed to get env object rc: %d\n", __func__,
		       ret);
		client_env = Object_NULL;
		goto cleanup;
	}

	ret = IClientEnv_open(client_env, CTrustedCameraDriver_UID, &sc_object);
	if (ret) {
		pr_err("%s: Failed to get seccam object rc: %d\n", __func__,
		       ret);
		sc_object = Object_NULL;
		goto cleanup;
	}

	ret = ITrustedCameraDriver_getVersion(sc_object, &version.arch_ver,
					      &version.max_ver, &version.min_ver);
	#ifdef SMMU_PROXY_NATIVE_GUNYAH
	if (!ret && !version.arch_ver)
		ret = -EPROTO;
#endif
	if (!ret) {
		cached_csf_version = version;
		*csf_version = version;
	}

cleanup:
	Object_ASSIGN_NULL(sc_object);
	Object_ASSIGN_NULL(client_env);
	mutex_unlock(&csf_version_lock);
#ifdef SMMU_PROXY_NATIVE_GUNYAH
	/* Positive Object errors are not valid Linux errno returns. */
	if (ret > 0)
		return -EREMOTEIO;
#endif
	return ret;
}
EXPORT_SYMBOL(smmu_proxy_get_csf_version);

int smmu_proxy_create_dev(const struct file_operations *fops)
{
	int ret;
	struct device *class_dev;

	ret = alloc_chrdev_region(&smmu_proxy_dev_no, 0, SMMU_PROXY_MAX_DEVS,
				  "qti-smmu-proxy");
	if (ret < 0)
		return ret;

#if (KERNEL_VERSION(6, 3, 0) <= LINUX_VERSION_CODE)
	smmu_proxy_class = class_create("qti-smmu-proxy");
#else
	smmu_proxy_class = class_create(THIS_MODULE, "qti-smmu-proxy");
#endif
	if (IS_ERR(smmu_proxy_class)) {
		ret = PTR_ERR(smmu_proxy_class);
		goto err_class_create;
	}

	cdev_init(&smmu_proxy_char_dev, fops);
	ret = cdev_add(&smmu_proxy_char_dev, smmu_proxy_dev_no,
		       SMMU_PROXY_MAX_DEVS);
	if (ret < 0)
		goto err_cdev_add;

	class_dev = device_create(smmu_proxy_class, NULL, smmu_proxy_dev_no, NULL,
				  "qti-smmu-proxy");
	if (IS_ERR(class_dev)) {
		ret = PTR_ERR(class_dev);
		goto err_dev_create;
	}

	return 0;

err_dev_create:
	cdev_del(&smmu_proxy_char_dev);
err_cdev_add:
	class_destroy(smmu_proxy_class);
err_class_create:
	unregister_chrdev_region(smmu_proxy_dev_no, SMMU_PROXY_MAX_DEVS);

	return ret;
}

