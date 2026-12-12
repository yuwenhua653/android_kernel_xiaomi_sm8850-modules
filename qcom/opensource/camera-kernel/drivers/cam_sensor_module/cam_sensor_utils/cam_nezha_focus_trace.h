/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CAM_NEZHA_FOCUS_TRACE_H
#define CAM_NEZHA_FOCUS_TRACE_H

#if defined(NEZHA_CAMERA_MF_TRACE) && IS_ENABLED(CONFIG_TARGET_PRODUCT_NEZHA)
#include <linux/printk.h>
#include <linux/ratelimit.h>
#include "cam_sensor_cmn_header.h"

/* Each translation unit has a separate budget for the actuator or zoom motor.
 * Only record short, numbered slot 3 commands.
 * Use the already parsed command and the original transport result.
 */
static inline void cam_nezha_focus_trace(const char *actor, u32 slot, u64 request,
	const struct i2c_settings_list *entry, int rc)
{
	static DEFINE_RATELIMIT_STATE(writes, HZ, 8);
	const struct cam_sensor_i2c_reg_setting *setting;
	char pairs[140];
	unsigned int i, len = 0, count;

	if (slot != 3 || !request || !entry)
		return;
	if (entry->op_code != CAM_SENSOR_I2C_WRITE_RANDOM &&
	    entry->op_code != CAM_SENSOR_I2C_WRITE_SEQ &&
	    entry->op_code != CAM_SENSOR_I2C_WRITE_BURST &&
	    entry->op_code != CAM_SENSOR_I2C_POLL)
		return;
	setting = &entry->i2c_settings;
	if (!setting->size || setting->size > 32 || !setting->reg_setting ||
	    !__ratelimit(&writes))
		return;
	/* For continuous writes the first address is the on-wire start.
	 * Preserve ordering, widths and total length for decoding split codes.
	 */
	count = min_t(unsigned int, setting->size, 6);
	for (i = 0; i < count; i++)
		len += scnprintf(pairs + len, sizeof(pairs) - len, "%s%x=%x",
			i ? "," : "", setting->reg_setting[i].reg_addr,
			setting->reg_setting[i].reg_data);
	pr_info("nezha-mf %s bus req=%llu op=%u aw=%u dw=%u n=%u rc=%d cmd=%s\n",
		 actor, request, entry->op_code, setting->addr_type, setting->data_type,
		 setting->size, rc, pairs);
}

static inline void cam_nezha_focus_submit(const char *actor, u32 slot, u64 request,
	bool deferred, int rc)
{
	static DEFINE_RATELIMIT_STATE(submits, HZ, 4);

	if (slot == 3 && request && __ratelimit(&submits))
		pr_info("nezha-mf %s submit req=%llu deferred=%u rc=%d\n",
			 actor, request, deferred, rc);
}

/* Record only bytes already filled by one successful motor read. A packet
 * with several reads may share an output buffer, so just report its status.
 */
static inline void cam_nezha_focus_reply(const char *actor, u32 slot, u64 req,
	const struct i2c_settings_array *packet, int rc)
{
	static DEFINE_RATELIMIT_STATE(replies, HZ, 4);
	const struct i2c_settings_list *entry, *first = NULL;
	const struct cam_sensor_i2c_reg_setting *s;
	unsigned int reads = 0, size, bytes;

	if (slot != 3 || !__ratelimit(&replies))
		return;
	list_for_each_entry(entry, &packet->list_head, list) {
		if (entry->op_code == CAM_SENSOR_I2C_READ_RANDOM ||
		    entry->op_code == CAM_SENSOR_I2C_READ_SEQ) {
			if (!first)
				first = entry;
			reads++;
		}
	}
	if (rc || reads != 1) {
		pr_info("nezha-mf %s reply req=%llu reads=%u rc=%d\n",
			actor, req, reads, rc);
		return;
	}

	s = &first->i2c_settings;
	if (!s->reg_setting || !s->size || !s->read_buff || !s->read_buff_len)
		return;
	size = min_t(unsigned int, 12, s->size);
	if (first->op_code == CAM_SENSOR_I2C_READ_RANDOM) {
		if (s->data_type < CAMERA_SENSOR_I2C_TYPE_BYTE ||
		    s->data_type >= CAMERA_SENSOR_I2C_TYPE_MAX)
			return;
		size *= s->data_type;
	}
	bytes = min_t(unsigned int, min_t(unsigned int, 12, size), s->read_buff_len);
	pr_info("nezha-mf %s reply req=%llu op=%u addr=%x dw=%u n=%u rc=0 bytes=%*phN\n",
		actor, req, first->op_code, s->reg_setting[0].reg_addr,
		s->data_type, s->size, bytes, s->read_buff);
}

static inline void cam_nezha_focus_open(const char *actor, u32 slot)
{
	if (slot == 3)
		pr_info_ratelimited("nezha-mf %s acquire slot=3\n", actor);
}
#else
#define cam_nezha_focus_trace(...) do { } while (0)
#define cam_nezha_focus_submit(...) do { } while (0)
#define cam_nezha_focus_reply(...) do { } while (0)
#define cam_nezha_focus_open(...) do { } while (0)
#endif
#endif
