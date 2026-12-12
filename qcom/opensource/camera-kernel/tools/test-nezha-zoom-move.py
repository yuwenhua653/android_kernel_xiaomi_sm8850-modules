#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compile the actual zoom list and immediate-move paths with modeled I/O."""
import os
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
source = (root / "drivers/cam_sensor_module/cam_zoom/cam_zoom_core.c").read_text()
start = source.index("int32_t cam_zoom_apply_settings(")
apply = source[start:source.index("\n}", start) + 2]
start = source.index("if (z_ctrl->setting_apply_state ==",
                     source.index("case CAM_CONFIG_DEV:"))
end = source.index("\n\t}\n\t\tbreak;", start)
immediate = source[start:end]
start = source.index("rc = cam_sensor_parse_lens_read(", source.index("case CAM_ZOOM_PACKET_OPCODE_READ:"))
read_body = source[start:source.index("\n\t\tbreak;", start)]
prelude = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#define IS_ENABLED(x) (x)
#define CAM_INFO(...) ((void)0)
#define CAM_ERR(...) ((void)0)
#define CAM_DBG(...) ((void)0)
#define CAM_WARN(...) ((void)0)
#define cam_nezha_focus_trace(...) ((void)0)
#define XM_CAM_DEV_XXSKIP_SENSOR_OP_CODE 1
#define CCI_MASTER 1
#define ZOOM_APPLY_SETTINGS_NOW 1
#define list_for_each_entry(e, head, member) for ((e) = *(head); (e); (e)=(e)->next)
enum xm_cam_dev_i2c_cmd_type { XM_CMD_DEV_I2C_ZOOM_CMD_TYPE_INIT, MOVE };
struct i2c_settings_list { struct i2c_settings_list *next; };
struct i2c_settings_array { int is_settings_valid; struct i2c_settings_list *list_head; };
struct cam_zoom_ctrl_t {
    int setting_apply_state;
    struct { int master_type; } io_master_info;
    struct { struct i2c_settings_array init_settings; } i2c_data;
};
static int results[4], writes, skip, protect, mask, cleanup_rc, frees, sleeps;
#define xm_cam_dev_protection_enable2(...) (skip)
#define xm_cam_dev_need_skip_i2c_operation3(...) (skip)
#define xm_cam_dev_protection_enable(...) (protect)
#define xm_cam_dev_is_i2c_write_cmd(...) true
#define xm_cam_dev_set_init_result(...) ((void)0)
#define xm_cam_dev_set_status_info(...) ((void)0)
#define xm_cam_dev_need_change_i2c_rc(...) (mask)
#define cam_zoom_i2c_modes_util(...) (results[writes++])
#define usleep_range(...) ((void)++sleeps)
#define delete_request(...) (frees++, cleanup_rc)
"""
read_stubs = r"""
static int parse_rc, read_rc, clock_rc, stamp_rc, pinned;
#define cam_sensor_parse_lens_read(...) (pinned = !parse_rc, parse_rc)
#define cam_sensor_i2c_read_data(...) (assert(pinned), read_rc)
#define cam_nezha_focus_reply(...) ((void)0)
#define cam_sensor_util_get_current_qtimer_ns(...) (assert(pinned), clock_rc)
#define cam_sensor_util_write_qtimer_to_io_buffer(...) (assert(pinned), stamp_rc)
#define cam_sensor_util_release_read_buf(...) do { assert(pinned); pinned = 0; } while (0)
static int zoom_read(int times)
{
    struct { int num_io_configs; } packet = {times ? 2 : 1}, *csl_packet = &packet;
    int rc, cleanup;
"""
read_test = read_stubs + read_body + "\nend:\nreturn rc;\n}\n"
tests = r"""
int main(void)
{
    struct i2c_settings_list second = {0}, first = {&second};
    struct cam_zoom_ctrl_t z = { .setting_apply_state = ZOOM_APPLY_SETTINGS_NOW,
        .io_master_info = { CCI_MASTER }, .i2c_data.init_settings = {1, &first} };
    results[0] = -EREMOTEIO;
    assert(cam_zoom_apply_settings(&z, &z.i2c_data.init_settings, MOVE)
           == (CONFIG_TARGET_PRODUCT_NEZHA ? -EREMOTEIO : 0));
    assert(writes == (CONFIG_TARGET_PRODUCT_NEZHA ? 1 : 2));

    writes = 0; protect = mask = 1;
    assert(cam_zoom_apply_settings(&z, &z.i2c_data.init_settings,
           XM_CMD_DEV_I2C_ZOOM_CMD_TYPE_INIT) == 0 && writes == 2);
    writes = 0; skip = 1;
    assert(cam_zoom_apply_settings(&z, &z.i2c_data.init_settings, MOVE) == 0 && !writes);

    skip = protect = mask = 0;
    first.next = NULL;
    for (int i = 0; i < 4; ++i) {
        frees = sleeps = writes = 0;
        results[0] = i == 2 ? -EAGAIN : (i == 3 ? 0 : -EREMOTEIO);
        results[1] = 0;
        cleanup_rc = i == 1 || i == 3 ? -ENOMEM : 0;
        int rc = move(&z);
        assert(frees == 1 && sleeps == (i == 2) && writes == 1+(i == 2));
        assert(rc == (CONFIG_TARGET_PRODUCT_NEZHA && i < 2 ? -EREMOTEIO : cleanup_rc));
    }
    for (int failure = 0; failure < 6; failure++) {
        frees = pinned = 0;
        parse_rc = failure == 1 ? -ENOMEM : 0;
        read_rc = failure == 2 ? -EREMOTEIO : 0;
        clock_rc = failure == 3 ? -EIO : 0;
        stamp_rc = failure == 4 ? -EFAULT : 0;
        cleanup_rc = failure ? -EBUSY : 0;
        int expected[] = {0, -ENOMEM, -EREMOTEIO, -EIO, -EFAULT, -EBUSY};
        assert(zoom_read(1) == expected[failure]);
        assert(!pinned && frees == (failure != 1));
    }
    cleanup_rc = 0; clock_rc = stamp_rc = -EIO;
    assert(zoom_read(0) == 0 && !pinned);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "test.c"
    path.write_text(prelude + apply + "\nstatic int move(struct cam_zoom_ctrl_t *z_ctrl) {\n"
                    + "int rc = 0;\n" + immediate + "\nreturn rc;\n}\n" + read_test + tests)
    for target in (0, 1):
        binary = path.with_suffix("")
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Werror",
                        "-fsanitize=address,undefined", "-no-pie",
                        f"-DCONFIG_TARGET_PRODUCT_NEZHA={target}", str(path), "-o", str(binary)],
                       check=True)
        subprocess.run([str(binary)], check=True)
print("PASS zoom transport errors, vendor policy, reset retry, reply lifetime and timestamp cleanup")
