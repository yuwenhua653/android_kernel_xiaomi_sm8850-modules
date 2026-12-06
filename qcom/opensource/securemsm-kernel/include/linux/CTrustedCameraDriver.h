/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
/*
 * Copyright (c) 2022 Qualcomm Innovation Center, Inc. All rights reserved.
 */

#ifndef _QCOM_CTRUSTED_CAMERA_DRIVER_H
#define _QCOM_CTRUSTED_CAMERA_DRIVER_H

#include "smcinvoke_object.h"

#define CTrustedCameraDriver_UID 283

static inline int trusted_camera_client_env(struct Object *env)
{
#if IS_ENABLED(CONFIG_QCOM_CANOE_SMCINVOKE)
	return qcom_qtee_camera_client_env(env);
#else
	return get_client_env_object(env);
#endif
}

#endif
