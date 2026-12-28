/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef NEZHA_CAM_EVENTS_H
#define NEZHA_CAM_EVENTS_H

#include <linux/notifier.h>

/*
 * camera.ko publishes successful CRM requests synchronously in HAL context.
 * data is an opaque file identity, never dereference it or take a reference.
 * LAST CLOSE may run on a different thread. No client may re-enter CRM or
 * register/unregister while in a callback. Always return NOTIFY_OK or DONE:
 * these advisory events cannot veto camera I/O or silence another subscriber.
 */
#define NEZHA_CAM_FRAME 1UL
#define NEZHA_CAM_CLOSE 2UL

int nezha_cam_register(struct notifier_block *nb);
void nezha_cam_unregister(struct notifier_block *nb);

#endif
