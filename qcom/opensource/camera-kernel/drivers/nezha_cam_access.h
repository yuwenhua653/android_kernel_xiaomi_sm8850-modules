/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef NEZHA_CAM_ACCESS_H
#define NEZHA_CAM_ACCESS_H

#include <linux/cred.h>

/*
 * Some vendor init scripts chmod /dev/camlog to 0666. Keep a second
 * boundary here even if such a script is used. Do not rely on an app
 * name, namespace-relative UID, primary group or a passed descriptor.
 * Existing DAC and SELinux checks still apply to all callers.
 */
static inline bool nezha_cam_service(void)
{
	unsigned int uid = __kuid_val(current_uid());

	if (uid != __kuid_val(current_euid()))
		return false;
	switch (uid) {
	case 0:    /* root */
	case 1000: /* system */
	case 1013: /* media */
	case 1047: /* cameraserver */
		return true;
	default:
		return false;
	}
}
#endif
