// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2017-2021, The Linux Foundation. All rights reserved.
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

#include <linux/module.h>
#include <cam_sensor_cmn_header.h>
#include "cam_actuator_core.h"
#include "cam_sensor_util.h"
#include "cam_nezha_focus_trace.h"
#include "cam_trace.h"
#include "cam_common_util.h"
#include "cam_packet_util.h"
#include "cam_mem_mgr_api.h"

int32_t cam_actuator_construct_default_power_setting(
	struct cam_sensor_power_ctrl_t *power_info)
{
	int rc = 0;

	power_info->power_setting_size = 1;
	power_info->power_setting =
		CAM_MEM_ZALLOC(sizeof(struct cam_sensor_power_setting),
			GFP_KERNEL);
	if (!power_info->power_setting)
		return -ENOMEM;

	power_info->power_setting[0].seq_type = SENSOR_VAF;
	power_info->power_setting[0].seq_val = CAM_VAF;
	power_info->power_setting[0].config_val = 1;
	power_info->power_setting[0].delay = 2;

	power_info->power_down_setting_size = 1;
	power_info->power_down_setting =
		CAM_MEM_ZALLOC(sizeof(struct cam_sensor_power_setting),
			GFP_KERNEL);
	if (!power_info->power_down_setting) {
		rc = -ENOMEM;
		goto free_power_settings;
	}

	power_info->power_down_setting[0].seq_type = SENSOR_VAF;
	power_info->power_down_setting[0].seq_val = CAM_VAF;
	power_info->power_down_setting[0].config_val = 0;

	return rc;

free_power_settings:
	CAM_MEM_FREE(power_info->power_setting);
	power_info->power_setting = NULL;
	power_info->power_setting_size = 0;
	return rc;
}

static int32_t cam_actuator_power_up(struct cam_actuator_ctrl_t *a_ctrl)
{
	int rc = 0;
	struct cam_hw_soc_info                 *soc_info = &a_ctrl->soc_info;
	struct cam_actuator_soc_private        *soc_private;
	struct cam_sensor_power_ctrl_t         *power_info;
	struct completion                      *i3c_probe_completion = NULL;
	CAM_NEZHA_CCI_POWER_GUARD(&a_ctrl->io_master_info);

	soc_private =
		(struct cam_actuator_soc_private *)a_ctrl->soc_info.soc_private;
	power_info = &soc_private->power_info;

	if ((power_info->power_setting == NULL) &&
		(power_info->power_down_setting == NULL)) {
		CAM_INFO(CAM_ACTUATOR,
			"Using default power settings");
		rc = cam_actuator_construct_default_power_setting(power_info);
		if (rc < 0) {
			CAM_ERR(CAM_ACTUATOR,
				"Construct default actuator power setting failed.");
			return rc;
		}
	}

	/* Parse and fill vreg params for power up settings */
	rc = msm_camera_fill_vreg_params(
		&a_ctrl->soc_info,
		power_info->power_setting,
		power_info->power_setting_size);
	if (rc) {
		CAM_ERR(CAM_ACTUATOR,
			"failed to fill vreg params for power up rc:%d", rc);
		return rc;
	}

	/* Parse and fill vreg params for power down settings*/
	rc = msm_camera_fill_vreg_params(
		&a_ctrl->soc_info,
		power_info->power_down_setting,
		power_info->power_down_setting_size);
	if (rc) {
		CAM_ERR(CAM_ACTUATOR,
			"failed to fill vreg params power down rc:%d", rc);
		return rc;
	}

	power_info->dev = soc_info->dev;

	if (a_ctrl->io_master_info.master_type == I3C_MASTER)
		i3c_probe_completion = cam_actuator_get_i3c_completion(a_ctrl->soc_info.index);

	rc = cam_sensor_core_power_up(power_info, soc_info, i3c_probe_completion);
	if (rc) {
		CAM_ERR(CAM_ACTUATOR,
			"failed in actuator power up rc %d", rc);
		return rc;
	}

	rc = camera_io_init(&a_ctrl->io_master_info);
	if (rc < 0) {
		CAM_ERR(CAM_ACTUATOR, "cci init failed: rc: %d", rc);
		goto cci_failure;
	}

	return rc;
cci_failure:
	if (cam_sensor_util_power_down(power_info, soc_info))
		CAM_ERR(CAM_ACTUATOR, "Power down failure");

	return rc;
}

static int32_t cam_actuator_power_down(struct cam_actuator_ctrl_t *a_ctrl)
{
	int32_t rc = 0;
	struct cam_sensor_power_ctrl_t *power_info;
	struct cam_hw_soc_info *soc_info = &a_ctrl->soc_info;
	struct cam_actuator_soc_private  *soc_private;
	CAM_NEZHA_CCI_POWER_GUARD(&a_ctrl->io_master_info);

	if (!a_ctrl) {
		CAM_ERR(CAM_ACTUATOR, "failed: a_ctrl %pK", a_ctrl);
		return -EINVAL;
	}

	soc_private =
		(struct cam_actuator_soc_private *)a_ctrl->soc_info.soc_private;
	power_info = &soc_private->power_info;
	soc_info = &a_ctrl->soc_info;

	if (!power_info) {
		CAM_ERR(CAM_ACTUATOR, "failed: power_info %pK", power_info);
		return -EINVAL;
	}
	rc = cam_sensor_util_power_down(power_info, soc_info);
	if (rc) {
		CAM_ERR(CAM_ACTUATOR, "power down the core is failed:%d", rc);
		return rc;
	}

	camera_io_release(&a_ctrl->io_master_info);

	return rc;
}

static int32_t cam_actuator_i2c_modes_util(
	struct camera_io_master *io_master_info,
	struct i2c_settings_list *i2c_list, bool parking)
{
	int32_t rc = 0;
	uint32_t i, size;

	if (i2c_list->op_code == CAM_SENSOR_I2C_WRITE_RANDOM) {
		rc = camera_io_dev_write(io_master_info,
			&(i2c_list->i2c_settings));
		if (rc < 0) {
			CAM_ERR(CAM_ACTUATOR,
				"Failed to random write I2C settings: %d",
				rc);
			return rc;
		}
	} else if (i2c_list->op_code == CAM_SENSOR_I2C_WRITE_SEQ) {
		rc = camera_io_dev_write_continuous(
			io_master_info,
			&(i2c_list->i2c_settings),
			CAM_SENSOR_I2C_WRITE_SEQ);
		if (rc < 0) {
			CAM_ERR(CAM_ACTUATOR,
				"Failed to seq write I2C settings: %d",
				rc);
			return rc;
			}
	} else if (i2c_list->op_code == CAM_SENSOR_I2C_WRITE_BURST) {
		rc = camera_io_dev_write_continuous(
			io_master_info,
			&(i2c_list->i2c_settings),
			CAM_SENSOR_I2C_WRITE_BURST);
		if (rc < 0) {
			CAM_ERR(CAM_ACTUATOR,
				"Failed to burst write I2C settings: %d",
				rc);
			return rc;
		}
	} else if (i2c_list->op_code == CAM_SENSOR_I2C_POLL) {
		size = i2c_list->i2c_settings.size;
		for (i = 0; i < size; i++) {
			rc = camera_io_dev_poll(
			io_master_info,
			i2c_list->i2c_settings.reg_setting[i].reg_addr,
			i2c_list->i2c_settings.reg_setting[i].reg_data,
			i2c_list->i2c_settings.reg_setting[i].data_mask,
			i2c_list->i2c_settings.addr_type,
			i2c_list->i2c_settings.data_type,
			i2c_list->i2c_settings.reg_setting[i].delay);
			if (rc < 0 || (parking && rc == I2C_COMPARE_MISMATCH)) {
				CAM_ERR(CAM_ACTUATOR,
					"i2c poll apply setting Fail: %d", rc);
				return rc == I2C_COMPARE_MISMATCH ? -EIO : rc;
			}
		}
	}

	return rc;
}

int32_t cam_actuator_slaveInfo_pkt_parser(struct cam_actuator_ctrl_t *a_ctrl,
	uint32_t *cmd_buf, size_t len)
{
	int32_t rc = 0;
	struct cam_cmd_i2c_info *i2c_info;

	if (!a_ctrl || !cmd_buf || (len < sizeof(struct cam_cmd_i2c_info))) {
		CAM_ERR(CAM_ACTUATOR, "Invalid Args");
		return -EINVAL;
	}

	i2c_info = (struct cam_cmd_i2c_info *)cmd_buf;
	if (a_ctrl->io_master_info.master_type == CCI_MASTER) {
		a_ctrl->io_master_info.cci_client->i2c_freq_mode =
			i2c_info->i2c_freq_mode;
		a_ctrl->io_master_info.cci_client->sid =
			i2c_info->slave_addr >> 1;
		CAM_DBG(CAM_ACTUATOR, "Slave addr: 0x%x Freq Mode: %d",
			i2c_info->slave_addr, i2c_info->i2c_freq_mode);
	} else if ((a_ctrl->io_master_info.master_type == I2C_MASTER) &&
		(a_ctrl->io_master_info.qup_client != NULL)) {
		a_ctrl->io_master_info.qup_client->i2c_client->addr = i2c_info->slave_addr;
		CAM_DBG(CAM_ACTUATOR, "Slave addr: 0x%x", i2c_info->slave_addr);
	} else {
		CAM_ERR(CAM_ACTUATOR, "Invalid Master type: %d",
			a_ctrl->io_master_info.master_type);
		 rc = -EINVAL;
	}

	return rc;
}

int32_t cam_actuator_apply_settings(struct cam_actuator_ctrl_t *a_ctrl,
	struct i2c_settings_array *i2c_set)
{
	struct i2c_settings_list *i2c_list;
	int32_t rc = 0;

	if (a_ctrl == NULL || i2c_set == NULL) {
		CAM_ERR(CAM_ACTUATOR, "Invalid Args");
		return -EINVAL;
	}

	if (i2c_set->is_settings_valid != 1) {
		CAM_ERR(CAM_ACTUATOR, " Invalid settings");
		return -EINVAL;
	}

	list_for_each_entry(i2c_list,
		&(i2c_set->list_head), list) {
		rc = cam_actuator_i2c_modes_util(
			&(a_ctrl->io_master_info),
			i2c_list, false);
		cam_nezha_focus_trace("actuator", a_ctrl->soc_info.index,
			i2c_set->request_id, i2c_list, rc);
		if (rc < 0) {
			CAM_ERR(CAM_ACTUATOR,
				"Failed to apply settings: %d",
				rc);
			if (IS_ENABLED(CONFIG_TARGET_PRODUCT_NEZHA))
				return rc;
		} else {
			CAM_DBG(CAM_ACTUATOR,
				"Success:request ID: %d",
				i2c_set->request_id);
		}
	}

	return rc;
}

int32_t cam_actuator_apply_request(struct cam_req_mgr_apply_request *apply)
{
	int32_t rc = 0, request_id, del_req_id;
	struct cam_actuator_ctrl_t *a_ctrl = NULL;
	struct i2c_settings_array *i2c_set = NULL;

	if (!apply) {
		CAM_ERR(CAM_ACTUATOR, "Invalid Input Args");
		return -EINVAL;
	}

	a_ctrl = (struct cam_actuator_ctrl_t *)
		cam_get_device_priv(apply->dev_hdl);
	if (!a_ctrl) {
		CAM_ERR(CAM_ACTUATOR, "Device data is NULL");
		return -EINVAL;
	}
	request_id = apply->request_id % MAX_PER_FRAME_ARRAY;

	trace_cam_apply_req("Actuator", a_ctrl->soc_info.index, apply->request_id, apply->link_hdl);

	CAM_DBG(CAM_ACTUATOR, "Request Id: %lld", apply->request_id);
	mutex_lock(&(a_ctrl->actuator_mutex));
	if ((apply->request_id ==
		a_ctrl->i2c_data.per_frame[request_id].request_id) &&
		(a_ctrl->i2c_data.per_frame[request_id].is_settings_valid)
		== 1) {
		rc = cam_actuator_apply_settings(a_ctrl,
			&a_ctrl->i2c_data.per_frame[request_id]);
		if (rc < 0) {
			CAM_ERR(CAM_ACTUATOR,
				"Failed in applying the request: %lld\n",
				apply->request_id);
			goto release_mutex;
		}
	}

	for (del_req_id = 0; del_req_id < MAX_PER_FRAME_ARRAY; del_req_id++) {
		i2c_set = &(a_ctrl->i2c_data.per_frame[del_req_id]);
		if ((i2c_set->is_settings_valid == 1) &&
			(apply->request_id > (i2c_set->request_id + MAX_SYSTEM_PIPELINE_DELAY))) {
			CAM_DBG(CAM_ACTUATOR, "Clean up per frame[%d] = %lld",
				del_req_id, i2c_set->request_id);
			i2c_set->request_id = 0;
			rc = delete_request(i2c_set);
			if (rc < 0) {
				CAM_ERR(CAM_ACTUATOR,
					"Fail deleting the req: %d err: %d\n",
					del_req_id, rc);
				goto release_mutex;
			}
		}
	}
	CAM_DBG(CAM_ACTUATOR, "Req Per frame validation check Finished");

release_mutex:
	mutex_unlock(&(a_ctrl->actuator_mutex));
	return rc;
}

int32_t cam_actuator_establish_link(
	struct cam_req_mgr_core_dev_link_setup *link)
{
	struct cam_actuator_ctrl_t *a_ctrl = NULL;

	if (!link) {
		CAM_ERR(CAM_ACTUATOR, "Invalid Args");
		return -EINVAL;
	}

	a_ctrl = (struct cam_actuator_ctrl_t *)
		cam_get_device_priv(link->dev_hdl);
	if (!a_ctrl) {
		CAM_ERR(CAM_ACTUATOR, "Device data is NULL");
		return -EINVAL;
	}

	mutex_lock(&(a_ctrl->actuator_mutex));
	if (link->link_enable) {
		a_ctrl->bridge_intf.link_hdl = link->link_hdl;
		a_ctrl->bridge_intf.crm_cb = link->crm_cb;
	} else {
		a_ctrl->bridge_intf.link_hdl = -1;
		a_ctrl->bridge_intf.crm_cb = NULL;
	}
	mutex_unlock(&(a_ctrl->actuator_mutex));

	return 0;
}

static int cam_actuator_update_req_mgr(
	struct cam_actuator_ctrl_t *a_ctrl,
	struct cam_packet *csl_packet)
{
	int rc = 0;
	struct cam_req_mgr_add_request add_req;

	memset(&add_req, 0, sizeof(add_req));
	add_req.link_hdl = a_ctrl->bridge_intf.link_hdl;
	add_req.req_id = csl_packet->header.request_id;
	add_req.dev_hdl = a_ctrl->bridge_intf.device_hdl;

	if (a_ctrl->bridge_intf.crm_cb &&
		a_ctrl->bridge_intf.crm_cb->add_req) {
		rc = a_ctrl->bridge_intf.crm_cb->add_req(&add_req);
		if (rc) {
			if (rc == -EBADR)
				CAM_INFO(CAM_ACTUATOR,
					"Adding request: %llu failed: rc: %d, it has been flushed",
					csl_packet->header.request_id, rc);
			else
				CAM_ERR(CAM_ACTUATOR,
					"Adding request: %llu failed: rc: %d",
					csl_packet->header.request_id, rc);
			return rc;
		}
		CAM_DBG(CAM_ACTUATOR, "Request Id: %lld added to CRM",
			add_req.req_id);
	} else {
		CAM_ERR(CAM_ACTUATOR, "Can't add Request ID: %lld to CRM",
			csl_packet->header.request_id);
		rc = -EINVAL;
	}

	return rc;
}

int32_t cam_actuator_publish_dev_info(struct cam_req_mgr_device_info *info)
{
	struct cam_actuator_ctrl_t *a_ctrl;

	if (!info) {
		CAM_ERR(CAM_ACTUATOR, "Invalid Args");
		return -EINVAL;
	}

	a_ctrl = (struct cam_actuator_ctrl_t *)
		cam_get_device_priv(info->dev_hdl);
	if (!a_ctrl) {
		CAM_ERR(CAM_ACTUATOR, "Device data is NULL");
		return -EINVAL;
	}

	info->dev_id = CAM_REQ_MGR_DEVICE_ACTUATOR;
	snprintf(info->name, sizeof(info->name), "%s(camera-actuator%u)",
		CAM_ACTUATOR_NAME, a_ctrl->soc_info.index);
	info->p_delay = CAM_PIPELINE_DELAY_1;
	info->m_delay = CAM_MODESWITCH_DELAY_1;
	info->trigger = CAM_TRIGGER_POINT_SOF;

	return 0;
}

static int32_t cam_actuator_park_lens_cb(void *priv, void *data)
{
	struct cam_actuator_ctrl_t *a_ctrl = priv;
	struct cam_actuator_soc_private *soc_private;
	struct cam_sensor_power_ctrl_t *power_info;
	int ret = 0, rc;
	bool powered_down = false;
	if (!a_ctrl)
		return -EINVAL;
	soc_private = a_ctrl->soc_info.soc_private;
	power_info = &soc_private->power_info;
	mutex_lock(&a_ctrl->actuator_park_mutex);
	if (a_ctrl->cam_act_state < CAM_ACTUATOR_CONFIG) {
		ret = -EINVAL;
		goto cleanup;
	}
	ret = cam_actuator_apply_settings(a_ctrl,
					  &a_ctrl->i2c_data.config_settings);
	rc = cam_actuator_power_down(a_ctrl);
	if (!ret)
		ret = rc;
	if (!rc) {
		powered_down = true;
		a_ctrl->cam_act_state = a_ctrl->bridge_intf.device_hdl >= 0 ?
			CAM_ACTUATOR_ACQUIRE : CAM_ACTUATOR_INIT;
	}
cleanup:
	rc = delete_request(&a_ctrl->i2c_data.config_settings);
	if (!ret)
		ret = rc;
	/* Keep the rail sequence for shutdown to retry a failed power-down. */
	if (powered_down) {
		CAM_MEM_FREE(power_info->power_setting);
		CAM_MEM_FREE(power_info->power_down_setting);
		power_info->power_setting = NULL;
		power_info->power_down_setting = NULL;
		power_info->power_setting_size = 0;
		power_info->power_down_setting_size = 0;
	}
	WRITE_ONCE(a_ctrl->is_deferred_park_lens, false);
	complete_all(&a_ctrl->park_lens_complete);
	mutex_unlock(&a_ctrl->actuator_park_mutex);
	return ret;
}

static int cam_actuator_schedule_park_lens_task(
	struct cam_actuator_ctrl_t *a_ctrl)
{
	int32_t rc = 0;
	struct cam_worker_wrapper_taskdata_args task;

	rc = cam_worker_wrapper_get(a_ctrl->worker_ctx, &task);
	if (rc) {
		CAM_ERR(CAM_ACTUATOR, "No empty task available");
		return -ENOMEM;
	}

	task.task_priority = WORKER_TASK_PRIORITY_0;
	rc = cam_worker_wrapper_enqueue(a_ctrl->worker_ctx, &task,
		(void *)a_ctrl, NULL, &cam_actuator_park_lens_cb);
	if (rc)
		CAM_ERR(CAM_ACTUATOR, "enqueue work process to worker failed.");

	return rc;
}

static int cam_actuator_wait_for_park_done(
	struct cam_actuator_ctrl_t *a_ctrl)
{
	int32_t rc = 0;
	unsigned long rem_jiffies = 0;

	rem_jiffies = cam_common_wait_for_completion_timeout(
		&a_ctrl->park_lens_complete, msecs_to_jiffies(100));
	if (rem_jiffies == 0) {
		rc = -ETIMEDOUT;
		CAM_ERR(CAM_ACTUATOR, "Async park done completion timeout");
	}

	return rc;
}

#if defined(CONFIG_TARGET_PRODUCT_NEZHA) && CONFIG_TARGET_PRODUCT_NEZHA
/* Validate the complete descriptor before changing any supply. Roll back the
 * preceding changes if a later regulator fails; never replace the first errno.
 */
static int cam_actuator_set_voltage(struct cam_actuator_ctrl_t *a_ctrl,
				    const struct cam_cmd_buf_desc *desc)
{
	struct cam_hw_soc_info *soc;
	struct cam_cmd_set_power_voltage *cmd = NULL;
	uintptr_t address;
	size_t size, count;
	int index[MAX_POWER_CONFIG], old_uv[MAX_POWER_CONFIG];
	int rc, rollback, i, j;
	const char *name;
	if (!a_ctrl)
		return -EINVAL;
	soc = &a_ctrl->soc_info;
	if (!desc || a_ctrl->cam_act_state < CAM_ACTUATOR_CONFIG ||
	    !desc->length || desc->length % sizeof(*cmd) ||
	    desc->length / sizeof(*cmd) > MAX_POWER_CONFIG ||
	    soc->num_rgltr <= 0 || soc->num_rgltr > CAM_SOC_MAX_REGULATOR)
		return -EINVAL;
	rc = cam_mem_get_cpu_buf(desc->mem_handle, &address, &size);
	if (rc)
		return rc;
	if (desc->offset > size || desc->length > size - desc->offset) {
		rc = -EINVAL;
		goto put;
	}
	cmd = kmemdup((void *)(address + desc->offset), desc->length,
		      GFP_KERNEL);
	if (!cmd) {
		rc = -ENOMEM;
		goto put;
	}
	count = desc->length / sizeof(*cmd);
	for (i = 0; i < count; i++) {
		if (cmd[i].cmd_type !=
			    CAMERA_SENSOR_POWER_CMD_TYPE_SET_VOLTAGE ||
		    !cmd[i].voltage || cmd[i].voltage > INT_MAX) {
			rc = -EINVAL;
			goto put;
		}
		if (cmd[i].pin_type == SENSOR_BOB)
			name = "cam_bob";
		else if (cmd[i].pin_type == SENSOR_VAF)
			name = "cam_vaf";
		else {
			rc = -EINVAL;
			goto put;
		}
		for (j = 0; j < soc->num_rgltr; j++)
			if (soc->rgltr_name[j] &&
			    !strcmp(soc->rgltr_name[j], name))
				break;
		if (j == soc->num_rgltr || IS_ERR_OR_NULL(soc->rgltr[j])) {
			rc = -ENODEV;
			goto put;
		}
		index[i] = j;
		rc = regulator_is_supported_voltage(
			soc->rgltr[j], cmd[i].voltage, cmd[i].voltage);
		if (rc <= 0) {
			if (!rc)
				rc = -ERANGE;
			goto put;
		}
		old_uv[i] = regulator_get_voltage(soc->rgltr[j]);
		if (old_uv[i] <= 0) {
			rc = old_uv[i] ? old_uv[i] : -EIO;
			goto put;
		}
	}
	/* Release the imported buffer before sleeping on regulator transactions. */
	cam_mem_put_cpu_buf(desc->mem_handle);
	for (i = 0; i < count; i++) {
		rc = regulator_set_voltage(soc->rgltr[index[i]], cmd[i].voltage,
					   cmd[i].voltage);
		if (rc) {
			for (j = i; j >= 0; j--) {
				rollback = regulator_set_voltage(
					soc->rgltr[index[j]], old_uv[j],
					old_uv[j]);
				if (rollback)
					CAM_ERR(CAM_ACTUATOR,
						"Voltage rollback failed: %d",
						rollback);
			}
			goto free;
		}
		if (cmd[i].delay_ms)
			msleep(cmd[i].delay_ms);
	}
	rc = 0;
	goto free;
put:
	cam_mem_put_cpu_buf(desc->mem_handle);
free:
	kfree(cmd);
	return rc;
}
#endif

#if defined(CONFIG_TARGET_PRODUCT_NEZHA) && CONFIG_TARGET_PRODUCT_NEZHA
/* OEM park packets carry the same parsed I2C settings as the public driver.
 * Complete the sequence and power-down under the caller's device mutex. This
 * deliberately keeps ownership until completion instead of retaining a raw
 * device pointer in an unjoined private parking thread. */
/* The Nezha actuator allows 20 moves and settles for 10 ms by default. */
static int cam_actuator_nezha_park_steps(struct cam_actuator_ctrl_t *ctrl,
					struct i2c_settings_array *settings)
{
	struct i2c_settings_list *step;
	unsigned int count = 0;
	int ret;

	if (list_empty(&settings->list_head))
		return -EINVAL;
	list_for_each_entry(step, &settings->list_head, list) {
		unsigned int delay = step->i2c_settings.delay;

		if (step->op_code != CAM_SENSOR_I2C_WRITE_RANDOM &&
		    step->op_code != CAM_SENSOR_I2C_WRITE_SEQ &&
		    step->op_code != CAM_SENSOR_I2C_WRITE_BURST &&
		    step->op_code != CAM_SENSOR_I2C_POLL)
			return -EOPNOTSUPP;
		step->i2c_settings.delay = 0;
		ret = cam_actuator_i2c_modes_util(&ctrl->io_master_info, step, true);
		if (ret)
			return ret == I2C_COMPARE_MISMATCH ? -EIO : ret;
		msleep(delay > 10 && delay < 100 ? delay : 10);
		/* 407 powers down after 20 moves, even with a longer table. */
		if (++count == 20)
			break;
	}
	return 0;
}

static int cam_actuator_nezha_park(struct cam_actuator_ctrl_t *ctrl,
				   struct cam_cmd_buf_desc *desc)
{
	struct i2c_settings_array settings = { 0 };
	int ret, rc;
	if (!ctrl || !desc || !desc->length ||
	    ctrl->cam_act_state < CAM_ACTUATOR_CONFIG)
		return -EINVAL;
	mutex_lock(&ctrl->actuator_park_mutex);
	if (ctrl->is_deferred_park_lens) {
		mutex_unlock(&ctrl->actuator_park_mutex);
		return -EBUSY;
	}

	INIT_LIST_HEAD(&settings.list_head);
	settings.is_settings_valid = 1;
	ret = cam_sensor_i2c_command_parser(&ctrl->io_master_info, &settings,
					    desc, 1, NULL);
	if (ret)
		goto cleanup;
	ret = cam_actuator_nezha_park_steps(ctrl, &settings);
	/* A failed movement still attempts power-down, preserving the first error. */
	rc = cam_actuator_power_down(ctrl);
	if (!rc)
		ctrl->cam_act_state = CAM_ACTUATOR_ACQUIRE;
	if (!ret)
		ret = rc;
cleanup:
	rc = delete_request(&settings);
	if (!ret)
		ret = rc;
	mutex_unlock(&ctrl->actuator_park_mutex);
	return ret;
}
#endif

int32_t cam_actuator_i2c_pkt_parse(struct cam_actuator_ctrl_t *a_ctrl,
	void *arg)
{
	int32_t  rc = 0;
	int32_t  i = 0;
	uint32_t total_cmd_buf_in_bytes = 0;
	size_t   len_of_buff = 0;
	size_t   remain_len = 0;
	uint32_t *offset = NULL;
	uint32_t *cmd_buf = NULL;
	uintptr_t generic_ptr;
	uintptr_t generic_pkt_ptr;
	struct common_header      *cmm_hdr = NULL;
	struct cam_control        *ioctl_ctrl = NULL;
	struct cam_packet         *csl_packet = NULL;
	struct cam_packet         *csl_packet_u = NULL;
	struct cam_config_dev_cmd config;
	struct i2c_data_settings  *i2c_data = NULL;
	struct i2c_settings_array *i2c_reg_settings = NULL;
	struct cam_cmd_buf_desc   *cmd_desc = NULL;
	struct cam_actuator_soc_private *soc_private = NULL;
	struct cam_sensor_power_ctrl_t  *power_info = NULL;

	if (!a_ctrl || !arg) {
		CAM_ERR(CAM_ACTUATOR, "Invalid Args");
		return -EINVAL;
	}

	soc_private =
		(struct cam_actuator_soc_private *)a_ctrl->soc_info.soc_private;

	power_info = &soc_private->power_info;

	ioctl_ctrl = (struct cam_control *)arg;
	if (copy_from_user(&config,
		u64_to_user_ptr(ioctl_ctrl->handle),
		sizeof(config)))
		return -EFAULT;
	rc = cam_mem_get_cpu_buf(config.packet_handle,
		&generic_pkt_ptr, &len_of_buff);
	if (rc < 0) {
		CAM_ERR(CAM_ACTUATOR, "Error in converting command Handle %d",
			rc);
		return rc;
	}

	remain_len = len_of_buff;
	if ((sizeof(struct cam_packet) > len_of_buff) ||
		((size_t)config.offset >= len_of_buff -
		sizeof(struct cam_packet))) {
		CAM_ERR(CAM_ACTUATOR,
			"Inval cam_packet strut size: %zu, len_of_buff: %zu",
			 sizeof(struct cam_packet), len_of_buff);
		rc = -EINVAL;
		goto put_buf;
	}

	remain_len -= (size_t)config.offset;
	csl_packet_u = (struct cam_packet *)
		(generic_pkt_ptr + (uint32_t)config.offset);
	rc = cam_packet_util_copy_pkt_to_kmd(csl_packet_u, &csl_packet, remain_len);
	if (rc) {
		CAM_ERR(CAM_ACTUATOR, "Copying packet to KMD failed");
		goto end;
	}

	CAM_DBG(CAM_ACTUATOR, "Pkt opcode: %d",	csl_packet->header.op_code);

	if ((csl_packet->header.op_code & 0xFFFFFF) !=
		CAM_ACTUATOR_PACKET_OPCODE_INIT &&
		csl_packet->header.request_id <= a_ctrl->last_flush_req
		&& a_ctrl->last_flush_req != 0) {
		CAM_DBG(CAM_ACTUATOR,
			"reject request %lld, last request to flush %lld",
			csl_packet->header.request_id, a_ctrl->last_flush_req);
		rc = -EBADR;
		goto end;
	}

	if (csl_packet->header.request_id > a_ctrl->last_flush_req)
		a_ctrl->last_flush_req = 0;

	switch (csl_packet->header.op_code & 0xFFFFFF) {
	case CAM_ACTUATOR_PACKET_OPCODE_INIT:
		offset = (uint32_t *)&csl_packet->payload_flex;
		offset += (csl_packet->cmd_buf_offset / sizeof(uint32_t));
		cmd_desc = (struct cam_cmd_buf_desc *)(offset);

		/* Loop through multiple command buffers */
		for (i = 0; i < csl_packet->num_cmd_buf; i++) {
			rc = cam_packet_util_validate_cmd_desc(&cmd_desc[i]);
			if (rc)
				goto end;

			total_cmd_buf_in_bytes = cmd_desc[i].length;
			if (!total_cmd_buf_in_bytes)
				continue;
			rc = cam_mem_get_cpu_buf(cmd_desc[i].mem_handle,
					&generic_ptr, &len_of_buff);
			if (rc < 0) {
				CAM_ERR(CAM_ACTUATOR, "Failed to get cpu buf");
				goto end;
			}
			cmd_buf = (uint32_t *)generic_ptr;
			if (!cmd_buf) {
				CAM_ERR(CAM_ACTUATOR, "invalid cmd buf");
				cam_mem_put_cpu_buf(cmd_desc[i].mem_handle);
				rc = -EINVAL;
				goto end;
			}
			if ((len_of_buff < sizeof(struct common_header)) ||
				(cmd_desc[i].offset > (len_of_buff -
				sizeof(struct common_header)))) {
				CAM_ERR(CAM_ACTUATOR,
					"Invalid length for sensor cmd");
				cam_mem_put_cpu_buf(cmd_desc[i].mem_handle);
				rc = -EINVAL;
				goto end;
			}
			remain_len = len_of_buff - cmd_desc[i].offset;
			cmd_buf += cmd_desc[i].offset / sizeof(uint32_t);
			cmm_hdr = (struct common_header *)cmd_buf;

			switch (cmm_hdr->cmd_type) {
			case CAMERA_SENSOR_CMD_TYPE_I2C_INFO:
				CAM_DBG(CAM_ACTUATOR,
					"Received slave info buffer");
				rc = cam_actuator_slaveInfo_pkt_parser(
					a_ctrl, cmd_buf, remain_len);
				if (rc < 0) {
					CAM_ERR(CAM_ACTUATOR,
					"Failed to parse slave info: %d", rc);
					cam_mem_put_cpu_buf(cmd_desc[i].mem_handle);
					goto end;
				}
				break;
			case CAMERA_SENSOR_CMD_TYPE_PWR_UP:
			case CAMERA_SENSOR_CMD_TYPE_PWR_DOWN:
				CAM_DBG(CAM_ACTUATOR,
					"Received power settings buffer");
				rc = cam_sensor_update_power_settings(
					cmd_buf,
					total_cmd_buf_in_bytes,
					power_info, remain_len);
				if (rc) {
					CAM_ERR(CAM_ACTUATOR,
					"Failed:parse power settings: %d",
					rc);
					cam_mem_put_cpu_buf(cmd_desc[i].mem_handle);
					goto end;
				}
				break;
			default:
				CAM_DBG(CAM_ACTUATOR,
					"Received initSettings buffer");
				i2c_data = &(a_ctrl->i2c_data);
				i2c_reg_settings =
					&i2c_data->init_settings;

				i2c_reg_settings->request_id = 0;
				i2c_reg_settings->is_settings_valid = 1;
				rc = cam_sensor_i2c_command_parser(
					&a_ctrl->io_master_info,
					i2c_reg_settings,
					&cmd_desc[i], 1, NULL);
				if (rc < 0) {
					CAM_ERR(CAM_ACTUATOR,
					"Failed:parse init settings: %d",
					rc);
					cam_mem_put_cpu_buf(cmd_desc[i].mem_handle);
					goto end;
				}
				break;
			}
			cam_mem_put_cpu_buf(cmd_desc[i].mem_handle);
		}

		if (a_ctrl->cam_act_state == CAM_ACTUATOR_ACQUIRE) {
			rc = cam_actuator_power_up(a_ctrl);
			if (rc < 0) {
				CAM_ERR(CAM_ACTUATOR,
					" Actuator Power up failed");
				goto end;
			}
			a_ctrl->cam_act_state = CAM_ACTUATOR_CONFIG;
		}

		rc = cam_actuator_apply_settings(a_ctrl,
			&a_ctrl->i2c_data.init_settings);
		if (rc < 0) {
			CAM_ERR(CAM_ACTUATOR, "Cannot apply Init settings");
			goto end;
		}

		/* Delete the request even if the apply is failed */
		rc = delete_request(&a_ctrl->i2c_data.init_settings);
		if (rc < 0) {
			CAM_WARN(CAM_ACTUATOR,
				"Fail in deleting the Init settings");
			rc = 0;
		}
		break;
	case CAM_ACTUATOR_PACKET_AUTO_MOVE_LENS:
		if (a_ctrl->cam_act_state < CAM_ACTUATOR_CONFIG) {
			rc = -EINVAL;
			CAM_WARN(CAM_ACTUATOR,
				"Not in right state to move lens: %d",
				a_ctrl->cam_act_state);
			goto end;
		}
		a_ctrl->setting_apply_state = ACT_APPLY_SETTINGS_NOW;

		i2c_data = &(a_ctrl->i2c_data);
		i2c_reg_settings = &i2c_data->init_settings;

		i2c_data->init_settings.request_id =
			csl_packet->header.request_id;
		i2c_reg_settings->is_settings_valid = 1;
		offset = (uint32_t *)&csl_packet->payload_flex;
		offset += csl_packet->cmd_buf_offset / sizeof(uint32_t);
		cmd_desc = (struct cam_cmd_buf_desc *)(offset);
		rc = cam_sensor_i2c_command_parser(
			&a_ctrl->io_master_info,
			i2c_reg_settings,
			cmd_desc, 1, NULL);
		if (rc < 0) {
			CAM_ERR(CAM_ACTUATOR,
				"Auto move lens parsing failed: %d", rc);
			goto end;
		}
		rc = cam_actuator_update_req_mgr(a_ctrl, csl_packet);
		cam_nezha_focus_submit("actuator", a_ctrl->soc_info.index,
			csl_packet->header.request_id, false, rc);
		if (rc) {
			CAM_ERR(CAM_ACTUATOR,
				"Failed in adding request to request manager");
			goto end;
		}
		break;
	case CAM_ACTUATOR_PACKET_MANUAL_MOVE_LENS:
		if (a_ctrl->cam_act_state < CAM_ACTUATOR_CONFIG) {
			rc = -EINVAL;
			CAM_WARN(CAM_ACTUATOR,
				"Not in right state to move lens: %d",
				a_ctrl->cam_act_state);
			goto end;
		}

		a_ctrl->setting_apply_state = ACT_APPLY_SETTINGS_LATER;
		i2c_data = &(a_ctrl->i2c_data);
		i2c_reg_settings = &i2c_data->per_frame[
			csl_packet->header.request_id % MAX_PER_FRAME_ARRAY];

		i2c_reg_settings->request_id =
			csl_packet->header.request_id;
		i2c_reg_settings->is_settings_valid = 1;
		offset = (uint32_t *)&csl_packet->payload_flex;
		offset += csl_packet->cmd_buf_offset / sizeof(uint32_t);
		cmd_desc = (struct cam_cmd_buf_desc *)(offset);
		rc = cam_sensor_i2c_command_parser(
			&a_ctrl->io_master_info,
			i2c_reg_settings,
			cmd_desc, 1, NULL);
		if (rc < 0) {
			CAM_ERR(CAM_ACTUATOR,
				"Manual move lens parsing failed: %d", rc);
			goto end;
		}

		rc = cam_actuator_update_req_mgr(a_ctrl, csl_packet);
		cam_nezha_focus_submit("actuator", a_ctrl->soc_info.index,
			csl_packet->header.request_id, true, rc);
		if (rc) {
			CAM_ERR(CAM_ACTUATOR,
				"Failed in adding request to request manager");
			goto end;
		}
		break;
	case CAM_ACTUATOR_PACKET_NOP_OPCODE:
		if (a_ctrl->cam_act_state < CAM_ACTUATOR_CONFIG) {
			CAM_WARN(CAM_ACTUATOR,
				"Received NOP packets in invalid state: %d",
				a_ctrl->cam_act_state);
			rc = -EINVAL;
			goto end;
		}
		rc = cam_actuator_update_req_mgr(a_ctrl, csl_packet);
		if (rc) {
			CAM_ERR(CAM_ACTUATOR,
				"Failed in adding request to request manager");
			goto end;
		}
		break;
	case CAM_ACTUATOR_PACKET_OPCODE_READ: {
		uint64_t qtime_ns;
		struct cam_buf_io_cfg *io_cfg;
		struct i2c_settings_array i2c_read_settings;

		if (a_ctrl->cam_act_state < CAM_ACTUATOR_CONFIG) {
			rc = -EINVAL;
			CAM_WARN(CAM_ACTUATOR,
				"Not in right state to read actuator: %d",
				a_ctrl->cam_act_state);
			goto end;
		}
		CAM_DBG(CAM_ACTUATOR, "number of I/O configs: %d:",
			csl_packet->num_io_configs);
		if (csl_packet->num_io_configs == 0) {
			CAM_ERR(CAM_ACTUATOR, "No I/O configs to process");
			rc = -EINVAL;
			goto end;
		}

		INIT_LIST_HEAD(&(i2c_read_settings.list_head));

		io_cfg = (struct cam_buf_io_cfg *) ((uint8_t *)
			&csl_packet->payload_flex +
			csl_packet->io_configs_offset);

		if (io_cfg == NULL) {
			CAM_ERR(CAM_ACTUATOR, "I/O config is invalid(NULL)");
			rc = -EINVAL;
			goto end;
		}

		offset = (uint32_t *)&csl_packet->payload_flex;
		offset += (csl_packet->cmd_buf_offset / sizeof(uint32_t));
		cmd_desc = (struct cam_cmd_buf_desc *)(offset);
		i2c_read_settings.is_settings_valid = 1;
		i2c_read_settings.request_id = 0;
		rc = cam_sensor_parse_lens_read(&a_ctrl->io_master_info,
			&i2c_read_settings, cmd_desc, io_cfg, &a_ctrl->read_buf_list);
		if (rc) {
			CAM_ERR(CAM_ACTUATOR, "Failed to prepare lens read: %d", rc);
			goto end;
		}

		rc = cam_sensor_i2c_read_lens_data(
			&i2c_read_settings,
			&a_ctrl->io_master_info);
		cam_nezha_focus_reply("actuator", a_ctrl->soc_info.index,
			csl_packet->header.request_id, &i2c_read_settings, rc);
		if (rc < 0) {
			CAM_ERR(CAM_ACTUATOR, "cannot read data, rc:%d", rc);
			delete_request(&i2c_read_settings);
			goto end;
		}

		if (csl_packet->num_io_configs > 1) {
			rc = cam_sensor_util_get_current_qtimer_ns(&qtime_ns);
			if (rc < 0) {
				CAM_ERR(CAM_ACTUATOR, "failed to get qtimer rc:%d", rc);
				delete_request(&i2c_read_settings);
				goto end;
			}

			rc = cam_sensor_util_write_qtimer_to_io_buffer(
				qtime_ns, &io_cfg[1]);
			if (rc < 0) {
				CAM_ERR(CAM_ACTUATOR,
					"write qtimer failed rc: %d", rc);
				delete_request(&i2c_read_settings);
				goto end;
			}
		}

		rc = delete_request(&i2c_read_settings);
		if (rc < 0) {
			CAM_ERR(CAM_ACTUATOR,
				"Failed in deleting the read settings");
			goto end;
		}
		break;
		}
	case CAM_ACTUATOR_PACKET_OPCODE_PARK_LENS:
		mutex_lock(&(a_ctrl->actuator_park_mutex));
		CAM_DBG(CAM_ACTUATOR,
			"Receive park lens settings buffer in state: %d",
			a_ctrl->cam_act_state);
		if (a_ctrl->cam_act_state != CAM_ACTUATOR_CONFIG) {
			CAM_WARN(CAM_ACTUATOR,
				"Not in right state to park lens cam_act_state: %d",
				a_ctrl->cam_act_state);
			mutex_unlock(&(a_ctrl->actuator_park_mutex));
			rc = -EINVAL;
			break;
		}

		if (a_ctrl->is_deferred_park_lens) {
			CAM_WARN(CAM_ACTUATOR,
				"Park lens inprogress and receive unexpected park lens settings");
			mutex_unlock(&(a_ctrl->actuator_park_mutex));
			rc = -EINVAL;
			break;
		}

		i2c_data = &(a_ctrl->i2c_data);
		i2c_reg_settings =
			&i2c_data->config_settings;
		i2c_reg_settings->request_id = 0;
		i2c_reg_settings->is_settings_valid = 1;

		offset = (uint32_t *)&csl_packet->payload_flex;
		offset += (csl_packet->cmd_buf_offset / sizeof(uint32_t));
		cmd_desc = (struct cam_cmd_buf_desc *)(offset);
		rc = cam_sensor_i2c_command_parser(
			&a_ctrl->io_master_info,
			i2c_reg_settings,
			cmd_desc, 1, NULL);
		if (rc < 0) {
			CAM_ERR(CAM_ACTUATOR,
				"Park lens parsing failed: %d", rc);
			mutex_unlock(&(a_ctrl->actuator_park_mutex));
			break;
		}

		a_ctrl->is_deferred_park_lens = true;
		reinit_completion(&a_ctrl->park_lens_complete);
		rc = cam_actuator_schedule_park_lens_task(a_ctrl);
		if (rc) {
			CAM_ERR(CAM_ACTUATOR, "Worker task scheduling failed %d", rc);
			a_ctrl->is_deferred_park_lens = false;
			delete_request(i2c_reg_settings);
			complete_all(&a_ctrl->park_lens_complete);
			mutex_unlock(&(a_ctrl->actuator_park_mutex));
			break;
		}

		mutex_unlock(&(a_ctrl->actuator_park_mutex));
		break;
#if defined(CONFIG_TARGET_PRODUCT_NEZHA) && CONFIG_TARGET_PRODUCT_NEZHA
	case CAM_ACTUATOR_PACKET_OPCODE_SET_VOLTAGE:
		if (csl_packet->num_cmd_buf != 1) {
			rc = -EINVAL;
			break;
		}
		offset = (uint32_t *)&csl_packet->payload_flex;
		offset += csl_packet->cmd_buf_offset / sizeof(uint32_t);
		cmd_desc = (struct cam_cmd_buf_desc *)offset;
		rc = cam_actuator_set_voltage(a_ctrl, cmd_desc);
		break;
#endif
#if defined(CONFIG_TARGET_PRODUCT_NEZHA) && CONFIG_TARGET_PRODUCT_NEZHA
	case CAM_ACTUATOR_PACKET_OPCODE_MIPARK_LENS:
		if (csl_packet->num_cmd_buf != 1) {
			rc = -EINVAL;
			break;
		}
		offset = (uint32_t *)&csl_packet->payload_flex;
		offset += csl_packet->cmd_buf_offset / sizeof(uint32_t);
		cmd_desc = (struct cam_cmd_buf_desc *)offset;
		rc = cam_actuator_nezha_park(a_ctrl, cmd_desc);
		break;
#endif
	default:
		CAM_ERR(CAM_ACTUATOR, "Wrong Opcode: %d",
			csl_packet->header.op_code & 0xFFFFFF);
		rc = -EINVAL;
		goto end;
	}

end:
	cam_common_mem_free(csl_packet);
put_buf:
	cam_mem_put_cpu_buf(config.packet_handle);
	return rc;
}

void cam_actuator_shutdown(struct cam_actuator_ctrl_t *a_ctrl)
{
	int rc = 0;
	struct cam_actuator_soc_private  *soc_private =
		(struct cam_actuator_soc_private *)a_ctrl->soc_info.soc_private;
	struct cam_sensor_power_ctrl_t *power_info =
		&soc_private->power_info;

	CAM_DBG(CAM_ACTUATOR,
		"Actuator shutdown in state: %d is_deferred_park_lens: %d",
		a_ctrl->cam_act_state, a_ctrl->is_deferred_park_lens);

	if (READ_ONCE(a_ctrl->is_deferred_park_lens))
		wait_for_completion(&a_ctrl->park_lens_complete);
	mutex_lock(&a_ctrl->actuator_park_mutex);

	a_ctrl->is_deferred_park_lens = false;

	if (a_ctrl->cam_act_state >= CAM_ACTUATOR_CONFIG) {
		rc = cam_actuator_power_down(a_ctrl);
		if (rc < 0)
			CAM_ERR(CAM_ACTUATOR, "Actuator Power down failed");
		a_ctrl->cam_act_state = CAM_ACTUATOR_ACQUIRE;
	}

	if (a_ctrl->bridge_intf.device_hdl >= 0) {
		rc = cam_destroy_device_hdl(a_ctrl->bridge_intf.device_hdl);
		if (rc < 0)
			CAM_ERR(CAM_ACTUATOR, "destroying  dhdl failed");
		a_ctrl->bridge_intf.device_hdl = -1;
		a_ctrl->bridge_intf.link_hdl = -1;
		a_ctrl->bridge_intf.session_hdl = -1;
	}

	CAM_MEM_FREE(power_info->power_setting);
	CAM_MEM_FREE(power_info->power_down_setting);
	power_info->power_setting = NULL;
	power_info->power_down_setting = NULL;
	power_info->power_setting_size = 0;
	power_info->power_down_setting_size = 0;
	a_ctrl->last_flush_req = 0;

	a_ctrl->cam_act_state = CAM_ACTUATOR_INIT;
	mutex_unlock(&a_ctrl->actuator_park_mutex);
}

int32_t cam_actuator_driver_cmd(struct cam_actuator_ctrl_t *a_ctrl,
	void *arg)
{
	int rc = 0;
	struct cam_control *cmd = (struct cam_control *)arg;
	struct cam_actuator_soc_private *soc_private = NULL;
	struct cam_sensor_power_ctrl_t  *power_info = NULL;

	if (!a_ctrl || !cmd) {
		CAM_ERR(CAM_ACTUATOR, "Invalid Args");
		return -EINVAL;
	}

	soc_private =
		(struct cam_actuator_soc_private *)a_ctrl->soc_info.soc_private;

	power_info = &soc_private->power_info;

	if (cmd->handle_type != CAM_HANDLE_USER_POINTER) {
		CAM_ERR(CAM_ACTUATOR, "Invalid handle type: %d",
			cmd->handle_type);
		return -EINVAL;
	}

	CAM_DBG(CAM_ACTUATOR, "Opcode to Actuator: %d", cmd->op_code);

	mutex_lock(&(a_ctrl->actuator_mutex));
	switch (cmd->op_code) {
	case CAM_ACQUIRE_DEV: {
		struct cam_sensor_acquire_dev actuator_acq_dev;
		struct cam_create_dev_hdl bridge_params;

		cam_nezha_focus_open("actuator", a_ctrl->soc_info.index);
		if (READ_ONCE(a_ctrl->is_deferred_park_lens)) {
			rc = cam_actuator_wait_for_park_done(a_ctrl);
			if (rc)
				goto release_mutex;
		}

		if (a_ctrl->bridge_intf.device_hdl != -1) {
			CAM_ERR(CAM_ACTUATOR, "Device is already acquired");
			rc = -EINVAL;
			goto release_mutex;
		}
		rc = copy_from_user(&actuator_acq_dev,
			u64_to_user_ptr(cmd->handle),
			sizeof(actuator_acq_dev));
		if (rc) {
			rc = -EFAULT;
			CAM_ERR(CAM_ACTUATOR, "Failed Copying from user\n");
			goto release_mutex;
		}

		bridge_params.session_hdl = actuator_acq_dev.session_handle;
		bridge_params.ops = &a_ctrl->bridge_intf.ops;
		bridge_params.v4l2_sub_dev_flag = 0;
		bridge_params.media_entity_flag = 0;
		bridge_params.priv = a_ctrl;
		bridge_params.dev_id = CAM_ACTUATOR;

		actuator_acq_dev.device_handle =
			cam_create_device_hdl(&bridge_params);
		if (actuator_acq_dev.device_handle <= 0) {
			rc = -EFAULT;
			CAM_ERR(CAM_ACTUATOR, "Can not create device handle");
			goto release_mutex;
		}
		a_ctrl->bridge_intf.device_hdl = actuator_acq_dev.device_handle;
		a_ctrl->bridge_intf.session_hdl =
			actuator_acq_dev.session_handle;

		CAM_DBG(CAM_ACTUATOR, "Device Handle: %d",
			actuator_acq_dev.device_handle);
		if (copy_to_user(u64_to_user_ptr(cmd->handle),
			&actuator_acq_dev,
			sizeof(struct cam_sensor_acquire_dev))) {
			if (!cam_destroy_device_hdl(a_ctrl->bridge_intf.device_hdl)) {
				a_ctrl->bridge_intf.device_hdl = -1;
				a_ctrl->bridge_intf.session_hdl = -1;
			}
			CAM_ERR(CAM_ACTUATOR, "Failed Copy to User");
			rc = -EFAULT;
			goto release_mutex;
		}

		a_ctrl->is_deferred_park_lens = false;
		a_ctrl->cam_act_state = CAM_ACTUATOR_ACQUIRE;
	}
		break;
	case CAM_RELEASE_DEV: {
		if (a_ctrl->cam_act_state == CAM_ACTUATOR_START) {
			rc = -EINVAL;
			CAM_WARN(CAM_ACTUATOR,
				"Cant release actuator: in start state");
			goto release_mutex;
		}

		if (a_ctrl->bridge_intf.device_hdl == -1) {
			CAM_ERR(CAM_ACTUATOR, "link hdl: %d device hdl: %d",
				a_ctrl->bridge_intf.device_hdl,
				a_ctrl->bridge_intf.link_hdl);
			rc = -EINVAL;
			goto release_mutex;
		}

		if (a_ctrl->bridge_intf.link_hdl != -1) {
			rc = -EAGAIN;
			goto release_mutex;
		}
		if (READ_ONCE(a_ctrl->is_deferred_park_lens)) {
			rc = cam_actuator_wait_for_park_done(a_ctrl);
			if (rc)
				goto release_mutex;
		}
		/* The park worker never takes actuator_mutex. */
		mutex_lock(&a_ctrl->actuator_park_mutex);
		if (a_ctrl->cam_act_state == CAM_ACTUATOR_CONFIG) {
			rc = cam_actuator_power_down(a_ctrl);
			if (!rc)
				a_ctrl->cam_act_state = CAM_ACTUATOR_ACQUIRE;
		}
		if (!rc)
			rc = cam_destroy_device_hdl(a_ctrl->bridge_intf.device_hdl);
		if (!rc) {
			CAM_MEM_FREE(power_info->power_setting);
			CAM_MEM_FREE(power_info->power_down_setting);
			power_info->power_setting = NULL;
			power_info->power_down_setting = NULL;
			power_info->power_setting_size = 0;
			power_info->power_down_setting_size = 0;
			a_ctrl->bridge_intf.device_hdl = -1;
			a_ctrl->bridge_intf.session_hdl = -1;
			a_ctrl->cam_act_state = CAM_ACTUATOR_INIT;
		}
		mutex_unlock(&a_ctrl->actuator_park_mutex);
		if (rc)
			goto release_mutex;
		a_ctrl->last_flush_req = 0;
	}
		break;
	case CAM_QUERY_CAP: {
		struct cam_actuator_query_cap actuator_cap = {0};

		actuator_cap.slot_info = a_ctrl->soc_info.index;
		if (copy_to_user(u64_to_user_ptr(cmd->handle),
			&actuator_cap,
			sizeof(struct cam_actuator_query_cap))) {
			CAM_ERR(CAM_ACTUATOR, "Failed Copy to User");
			rc = -EFAULT;
			goto release_mutex;
		}
	}
		break;
	case CAM_START_DEV: {
		if (a_ctrl->cam_act_state != CAM_ACTUATOR_CONFIG) {
			rc = -EINVAL;
			CAM_WARN(CAM_ACTUATOR,
			"Not in right state to start : %d",
			a_ctrl->cam_act_state);
			goto release_mutex;
		}
		a_ctrl->cam_act_state = CAM_ACTUATOR_START;
		a_ctrl->last_flush_req = 0;
	}
		break;
	case CAM_STOP_DEV: {
		struct i2c_settings_array *i2c_set = NULL;
		int i;

		if (a_ctrl->cam_act_state != CAM_ACTUATOR_START) {
			rc = -EINVAL;
			CAM_WARN(CAM_ACTUATOR,
			"Not in right state to stop : %d",
			a_ctrl->cam_act_state);
			goto release_mutex;
		}

		for (i = 0; i < MAX_PER_FRAME_ARRAY; i++) {
			i2c_set = &(a_ctrl->i2c_data.per_frame[i]);

			if (i2c_set->is_settings_valid == 1) {
				rc = delete_request(i2c_set);
				if (rc < 0)
					CAM_ERR(CAM_SENSOR,
						"delete request: %lld rc: %d",
						i2c_set->request_id, rc);
			}
		}
		a_ctrl->last_flush_req = 0;
		a_ctrl->cam_act_state = CAM_ACTUATOR_CONFIG;
	}
		break;
	case CAM_CONFIG_DEV: {
		a_ctrl->setting_apply_state =
			ACT_APPLY_SETTINGS_LATER;
		rc = cam_actuator_i2c_pkt_parse(a_ctrl, arg);
		if (rc < 0) {
			if (rc == -EBADR)
				CAM_INFO(CAM_ACTUATOR,
					"Failed in actuator Parsing, it has been flushed");
			else
				CAM_ERR(CAM_ACTUATOR,
					"Failed in actuator Parsing");
			goto release_mutex;
		}

		if (a_ctrl->setting_apply_state ==
			ACT_APPLY_SETTINGS_NOW) {
			int cleanup;

			rc = cam_actuator_apply_settings(a_ctrl,
				&a_ctrl->i2c_data.init_settings);
			if ((rc == -EAGAIN) &&
			(a_ctrl->io_master_info.master_type == CCI_MASTER)) {
				CAM_WARN(CAM_ACTUATOR,
					"CCI HW is in resetting mode:: Reapplying Init settings");
				usleep_range(1000, 1010);
				rc = cam_actuator_apply_settings(a_ctrl,
					&a_ctrl->i2c_data.init_settings);
			}

			if (rc < 0)
				CAM_ERR(CAM_ACTUATOR,
					"Failed to apply Init settings: rc = %d",
					rc);
			cleanup = delete_request(&a_ctrl->i2c_data.init_settings);
			if (cleanup < 0)
				CAM_ERR(CAM_ACTUATOR, "Failed to free move settings: %d", cleanup);
			if (!IS_ENABLED(CONFIG_TARGET_PRODUCT_NEZHA) || rc >= 0)
				rc = cleanup;
		}
	}
		break;
	default:
		CAM_ERR(CAM_ACTUATOR, "Invalid Opcode %d", cmd->op_code);
	}

release_mutex:
	cam_sensor_util_release_read_buf(&(a_ctrl->read_buf_list));
	mutex_unlock(&(a_ctrl->actuator_mutex));

	return rc;
}

int32_t cam_actuator_flush_request(struct cam_req_mgr_flush_request *flush_req)
{
	int32_t rc = 0, i;
	uint32_t cancel_req_id_found = 0;
	struct cam_actuator_ctrl_t *a_ctrl = NULL;
	struct i2c_settings_array *i2c_set = NULL;

	if (!flush_req)
		return -EINVAL;

	a_ctrl = (struct cam_actuator_ctrl_t *)
		cam_get_device_priv(flush_req->dev_hdl);
	if (!a_ctrl) {
		CAM_ERR(CAM_ACTUATOR, "Device data is NULL");
		return -EINVAL;
	}

	if (a_ctrl->i2c_data.per_frame == NULL) {
		CAM_ERR(CAM_ACTUATOR, "i2c frame data is NULL");
		return -EINVAL;
	}

	mutex_lock(&(a_ctrl->actuator_mutex));
	if (flush_req->type == CAM_REQ_MGR_FLUSH_TYPE_ALL) {
		a_ctrl->last_flush_req = flush_req->req_id;
		CAM_DBG(CAM_ACTUATOR, "last reqest to flush is %lld",
			flush_req->req_id);
	}

	for (i = 0; i < MAX_PER_FRAME_ARRAY; i++) {
		i2c_set = &(a_ctrl->i2c_data.per_frame[i]);

		if ((flush_req->type == CAM_REQ_MGR_FLUSH_TYPE_CANCEL_REQ)
				&& (i2c_set->request_id != flush_req->req_id))
			continue;

		if (i2c_set->is_settings_valid == 1) {
			rc = delete_request(i2c_set);
			if (rc < 0)
				CAM_ERR(CAM_ACTUATOR,
					"delete request: %lld rc: %d",
					i2c_set->request_id, rc);

			if (flush_req->type ==
				CAM_REQ_MGR_FLUSH_TYPE_CANCEL_REQ) {
				cancel_req_id_found = 1;
				break;
			}
		}
	}

	if (flush_req->type == CAM_REQ_MGR_FLUSH_TYPE_CANCEL_REQ &&
		!cancel_req_id_found)
		CAM_DBG(CAM_ACTUATOR,
			"Flush request id:%lld not found in the pending list",
			flush_req->req_id);
	mutex_unlock(&(a_ctrl->actuator_mutex));
	return rc;
}
