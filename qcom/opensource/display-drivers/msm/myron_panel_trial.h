/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef MSM_MYRON_PANEL_TRIAL_H
#define MSM_MYRON_PANEL_TRIAL_H

bool myron_panel_ready(void);
int myron_publish_system_heap(void);
void myron_panel_checkpoint(const char *name);
void myron_panel_arm(const char *selector);
void myron_panel_stop(void);

#endif
