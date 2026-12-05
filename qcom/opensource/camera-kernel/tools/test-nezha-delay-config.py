#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise Xiaomi's stream-time config dispatch with mocked register I/O."""

from pathlib import Path
import os
import subprocess
import tempfile

source = (Path(__file__).resolve().parents[1] /
          "drivers/cam_sensor_module/cam_sensor/cam_sensor_core.c").read_text()


def span(start, end, body=source):
    pos = body.index(start)
    return body[pos:body.index(end, pos)]


apply = source[source.rindex("static int cam_nezha_apply_delay_config("):]
packet = span("static int32_t cam_sensor_pkt_parse(", "\n}")
decision = span("case CAM_NEZHA_SENSOR_DELAY_CONFIG:",
                "case CAM_SENSOR_PACKET_OPCODE_SENSOR_INITIAL_CONFIG:", packet)
meta = span("if (i2c_reg_settings == &delay_config &&", "CAM_DBG(", packet)
submit = span("if (i2c_reg_settings == &delay_config) {", "\n\t/*", packet)
cleanup = span("\nend:\n", "cam_common_mem_free(csl_packet);", packet)
assert packet.index("cam_packet_util_copy_pkt_to_kmd") < packet.index(decision)
assert packet.index("rc = -EBADR") < packet.index(decision)
assert packet.index("cam_packet_util_validate_cmd_desc") < packet.index(meta)
assert packet.index(meta) < packet.index("cam_sensor_i2c_command_parser")
assert packet.index(submit) < packet.index("If no res info")
assert "delete_request(&delay_config)" in cleanup
assert "#define CAM_NEZHA_SENSOR_DELAY_CONFIG 13\n" in source

test = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <string.h>
#define IS_ENABLED(x) (x)
#define CAM_NEZHA_SENSOR_DELAY_CONFIG 13
#define CAM_ERR(...) do {} while (0)
#define pr_info_ratelimited(...) do {} while (0)
#define CAM_SENSOR_PACKET_I2C_COMMANDS 0
#define INIT_LIST_HEAD(p) (*(p) = NULL)
#define list_for_each_entry(v, h, member) for (v = *(h); v; v = v->next)
enum { CAM_SENSOR_INIT, CAM_SENSOR_START };
enum { CAM_SENSOR_I2C_WRITE_RANDOM, CAM_SENSOR_I2C_WRITE_SEQ,
       CAM_SENSOR_I2C_WRITE_BURST, CAM_SENSOR_I2C_POLL, CAM_SENSOR_I2C_POLL_NOT_EQUAL };
struct cam_sensor_ctrl_t { int sensor_state; bool hw_no_ops; int io_master_info; };
struct i2c_settings_list { int op_code, ret; struct i2c_settings_list *next; };
struct i2c_settings_array { int is_settings_valid; struct i2c_settings_list *list_head; };
static int writes, dropped;
static int cam_sensor_i2c_modes_util(int *io, struct i2c_settings_list *entry)
{
    writes++;
    return entry->ret;
}
static void delete_request(struct i2c_settings_array *settings)
{
    assert(settings->is_settings_valid);
    settings->list_head = NULL;
    dropped++;
}
"""
test += apply[:apply.index("\n}") + 2] + """
static int run(struct cam_sensor_ctrl_t *s_ctrl, int cmd_buf_type,
               struct i2c_settings_list *first, int parse_error)
{
    struct i2c_settings_array delay_config, *i2c_reg_settings = NULL;
    int rc = 0;
    writes = dropped = 0;
    switch (13) {
""" + decision + """
    }
""" + meta + """
    i2c_reg_settings->list_head = first;
    if (parse_error) {
        rc = parse_error;
        goto end;
    }
""" + submit + cleanup + """
    return rc;
}

int main(void)
{
    struct cam_sensor_ctrl_t s = {.sensor_state = CAM_SENSOR_INIT};
    struct i2c_settings_list b = {CAM_SENSOR_I2C_POLL, 0, NULL};
    struct i2c_settings_list a = {CAM_SENSOR_I2C_WRITE_RANDOM, 0, &b};
    assert(run(&s, 0, &a, 0) == -EINVAL && !writes && !dropped);
    s.sensor_state = CAM_SENSOR_START;
    if (!CONFIG_TARGET_PRODUCT_NEZHA) {
        assert(run(&s, 0, &a, 0) == -EINVAL && !writes && !dropped);
        return 0;
    }
    assert(!run(&s, 0, &a, 0) && writes == 2 && dropped == 1);
    assert(run(&s, 9, &a, 0) == -EINVAL && !writes && dropped == 1);
    assert(run(&s, 0, &a, -EFAULT) == -EFAULT && !writes && dropped == 1);
    b.op_code = 99;
    assert(run(&s, 0, &a, 0) == -EINVAL && !writes && dropped == 1);
    b.op_code = CAM_SENSOR_I2C_POLL;
    a.ret = -EIO;
    assert(run(&s, 0, &a, 0) == -EIO && writes == 1 && dropped == 1);
    a.ret = 0;
    b.ret = 1;
    assert(run(&s, 0, &a, 0) == -ETIMEDOUT && writes == 2 && dropped == 1);
    s.hw_no_ops = true;
    assert(!run(&s, 0, &a, 0) && !writes && dropped == 1);
    assert(s.sensor_state == CAM_SENSOR_START);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "delay"
    for mode in ("0", "1"):
        subprocess.run([os.getenv("CC", "cc"), "-std=c11", "-Wall", "-Werror",
                        "-DCONFIG_TARGET_PRODUCT_NEZHA=" + mode, "-x", "c", "-",
                        "-o", exe], input=test, text=True, check=True)
        subprocess.run([exe], check=True)
print("PASS delay config dispatch, cleanup, streaming state, I/O and rejection paths")
