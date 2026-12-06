// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 Qualcomm Innovation Center, Inc. All rights reserved.
 */
#include "btfm_codec.h"
#include "btfm_codec_hw_interface.h"
#include "btfm_codec_interface.h"

int btfmcodec_register_hw_ep(struct hwep_data *ep)
{
	struct btfmcodec_data *codec = btfm_get_btfmcodec();
	int ret;

	if (!codec)
		return -EPROBE_DEFER;
	if (!ep || !ep->dai_drv || !ep->num_dai)
		return -EINVAL;

	mutex_lock(&codec->hwep_drv_lock);
	if (codec->hwep_info) {
		ret = -EBUSY;
		goto out;
	}
	codec->hwep_info = kmemdup(ep, sizeof(*ep), GFP_KERNEL);
	if (!codec->hwep_info) {
		ret = -ENOMEM;
		goto out;
	}
	ret = btfm_register_codec(codec->hwep_info);
	if (ret) {
		kfree(codec->hwep_info);
		codec->hwep_info = NULL;
	}
out:
	mutex_unlock(&codec->hwep_drv_lock);
	return ret;
}

int btfmcodec_unregister_hw_ep(char *driver_name)
{
	struct btfmcodec_data *codec = btfm_get_btfmcodec();
	int ret = -ENOENT;

	if (!codec || !driver_name)
		return -EINVAL;
	mutex_lock(&codec->hwep_drv_lock);
	if (codec->hwep_info &&
	    !strncmp(codec->hwep_info->driver_name, driver_name, DEVICE_NAME_MAX_LEN)) {
		btfm_unregister_codec();
		kfree(codec->hwep_info);
		codec->hwep_info = NULL;
		ret = 0;
	}
	mutex_unlock(&codec->hwep_drv_lock);
	return ret;
}

EXPORT_SYMBOL(btfmcodec_register_hw_ep);
EXPORT_SYMBOL(btfmcodec_unregister_hw_ep);
