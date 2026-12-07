#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the production lens command paths against an in-memory bus and output plane."""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1] / "drivers/cam_sensor_module"
util = (root / "cam_sensor_utils/cam_sensor_util.c").read_text()
actuator = (root / "cam_actuator/cam_actuator_core.c").read_text()
ois = (root / "cam_ois/cam_ois_core.c").read_text()


def function(source, name):
    start = source.index(" " + name + "(")
    start = source.rfind("\n", 0, start) + 1
    end = source.index("\n}", start) + 2
    return source[start:end] + "\n"


pre = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t u8;
typedef uint32_t u32;
#define IS_ENABLED(x) (x)
#define check_mul_overflow(a,b,out) __builtin_mul_overflow(a,b,out)
#define CAM_ERR(...) ((void)0)
#define CAM_DBG(...) ((void)0)
#define CAM_WARN(...) ((void)0)
#define cam_nezha_focus_trace(...) ((void)0)
#define I2C_COMPARE_MISMATCH 1
#define CAMERA_SENSOR_I2C_TYPE_BYTE 1
#define CAMERA_SENSOR_I2C_TYPE_MAX 5
#define CCI_MASTER 2
enum { CAM_SENSOR_I2C_WRITE_RANDOM, CAM_SENSOR_I2C_WRITE_SEQ,
       CAM_SENSOR_I2C_WRITE_BURST, CAM_SENSOR_I2C_READ_RANDOM,
       CAM_SENSOR_I2C_READ_SEQ, CAM_SENSOR_I2C_POLL };
struct cam_sensor_i2c_reg_array { u32 reg_addr, reg_data, data_mask, delay; };
struct cam_sensor_i2c_reg_setting {
    struct cam_sensor_i2c_reg_array *reg_setting;
    u32 size, addr_type, data_type, read_buff_len;
    u8 *read_buff;
};
struct i2c_settings_list { int op_code; struct cam_sensor_i2c_reg_setting i2c_settings; };
struct list_head { int count; struct i2c_settings_list *items; };
struct i2c_settings_array { struct list_head list_head; int is_settings_valid, request_id; };
struct camera_io_master { int master_type; };
struct cam_actuator_ctrl_t {
    struct camera_io_master io_master_info;
    struct { struct i2c_settings_array init_settings; } i2c_data;
};
struct cam_cmd_buf_desc { int unused; };
struct cam_buf_io_cfg { int mem_handle[1]; };
#define list_for_each_entry(item, head, member) \
    for (int idx = 0; idx < (head)->count && ((item) = &(head)->items[idx], 1); ++idx)
static char events[32];
static int nevents, fail_call, fail_value, parse_rc, add_rc, refs, queued, deleted, cleanup_rc, sleeps;
static int event(char code) {
    assert(nevents < (int)sizeof(events));
    events[nevents++] = code;
    return nevents == fail_call ? fail_value : 0;
}
static int camera_io_dev_write(struct camera_io_master *io, struct cam_sensor_i2c_reg_setting *s)
{ (void)io; (void)s; return event('W'); }
static int camera_io_dev_write_continuous(struct camera_io_master *io, struct cam_sensor_i2c_reg_setting *s, int mode)
{ (void)mode; return camera_io_dev_write(io, s); }
static int camera_io_dev_poll(struct camera_io_master *io, u32 a, u32 v, u32 m, u32 at, u32 dt, u32 delay)
{ (void)io; (void)a; (void)v; (void)m; (void)at; (void)dt; (void)delay; return event('P'); }
static int camera_io_dev_read(struct camera_io_master *io, u32 addr, u32 *v, u32 at, u32 dt, bool unused)
{ (void)io; (void)at; (void)dt; (void)unused; *v = 0x12340000 | addr; return event('R'); }
static int camera_io_dev_read_seq(struct camera_io_master *io, u32 addr, u8 *v, u32 at, u32 dt, u32 n)
{ (void)io; (void)addr; (void)at; (void)dt; memset(v, 0x92, n); return event('S'); }
static int cam_sensor_i2c_command_parser(struct camera_io_master *io, struct i2c_settings_array *s,
                                         struct cam_cmd_buf_desc *d, int n, struct cam_buf_io_cfg *out)
{
    (void)io; (void)d; assert(n == 1 && out->mem_handle[0] == 9);
    for (int i = 0; i < s->list_head.count; ++i)
        refs += !!s->list_head.items[i].i2c_settings.read_buff;
    return parse_rc;
}
static int cam_sensor_util_add_read_buf_to_list(struct list_head *list, int handle)
{ (void)list; assert(handle == 9); if (!add_rc) ++queued; return add_rc; }
static void cam_mem_put_cpu_buf(int handle) { assert(handle == 9 && refs > 0); --refs; }
static int delete_request(struct i2c_settings_array *s) { (void)s; ++deleted; return cleanup_rc; }
static void usleep_range(int lo, int hi) { assert(lo <= hi); ++sleeps; }
"""

functions = "".join(function(util, name) for name in (
    "cam_sensor_util_i2c_apply_setting", "cam_sensor_parse_lens_read", "cam_sensor_read_size",
    "cam_sensor_read_one", "cam_sensor_i2c_read_data", "cam_sensor_i2c_read_lens_data"))
functions += function(actuator, "cam_actuator_i2c_modes_util")
functions += function(actuator, "cam_actuator_apply_settings")
start = actuator.index("ACT_APPLY_SETTINGS_NOW) {") + len("ACT_APPLY_SETTINGS_NOW) {")
end = actuator.index("\n\t\t}", start)
functions += "static int immediate(struct cam_actuator_ctrl_t *a_ctrl) {\nint rc;\n"
functions += actuator[start:end] + "\nreturn rc;\n}\n"

main = r"""
int main(void)
{
    struct cam_sensor_i2c_reg_array reg[2] = {{0x1234}, {0x5678}};
    u8 plane[9] = {0xda}, *out = plane + 1;
    struct i2c_settings_list cmd[] = {
        {CAM_SENSOR_I2C_WRITE_RANDOM, {reg, 1, 1, 1, 0, NULL}},
        {CAM_SENSOR_I2C_POLL, {reg, 2, 1, 1, 0, NULL}},
        {CAM_SENSOR_I2C_READ_RANDOM, {reg, 2, 1, 2, 7, out}},
        {CAM_SENSOR_I2C_READ_SEQ, {reg, 2, 1, 1, 7, out}},
        {CAM_SENSOR_I2C_READ_RANDOM, {reg + 1, 1, 1, 1, 7, out}},
    };
    struct i2c_settings_array settings = {{5, cmd}, 1, 0};
    struct camera_io_master io = {CCI_MASTER};
    struct cam_buf_io_cfg cfg = {{9}};
    struct list_head pending = {0};
    plane[8] = 0xdb;
    for (int count = 0; count <= 5; ++count) {
        for (int condition = 0; condition < 3; ++condition) {
            parse_rc = condition == 1 ? -EINVAL : 0;
            add_rc = condition == 2 ? -ENOMEM : 0;
            settings.list_head.count = count;
            refs = queued = deleted = 0;
            int expected = parse_rc ? parse_rc : count > 2 ? add_rc : 0;
            assert(cam_sensor_parse_lens_read(&io, &settings, NULL, &cfg, &pending) == expected);
            assert(deleted == !!expected && queued == (!expected && count > 2) && refs == queued);
            if (queued) cam_mem_put_cpu_buf(9);
        }
    }
    if (CONFIG_TARGET_PRODUCT_NEZHA) {
        const u8 expected[7] = {0x34,0x12,0x78,0x56,0x92,0x92,0x78};
        for (int i = 0; i <= 7; ++i) {
            nevents = 0; fail_call = i; fail_value = -EREMOTEIO;
            assert(cam_sensor_i2c_read_lens_data(&settings, &io) == (i ? -EREMOTEIO : 0));
            assert(nevents == (i ? i : 7));
            if (!i) assert(!memcmp(out, expected, 7) && !memcmp(events, "WPPRRSR", 7));
        }
        for (int i = 2; i <= 3; ++i) {
            nevents = 0; fail_call = i; fail_value = I2C_COMPARE_MISMATCH;
            assert(!cam_sensor_i2c_read_lens_data(&settings, &io) && nevents == 7);
        }
        nevents = fail_call = 0;
        cmd[4].i2c_settings.read_buff_len = 6;
        assert(cam_sensor_i2c_read_lens_data(&settings, &io) == -EINVAL && !nevents);
        cmd[4].i2c_settings.read_buff_len = 7;
        cmd[4].i2c_settings.data_type = CAMERA_SENSOR_I2C_TYPE_MAX;
        assert(cam_sensor_i2c_read_lens_data(&settings, &io) == -EINVAL && !nevents);
        cmd[4].i2c_settings.data_type = 1;
        cmd[2].i2c_settings.size = UINT32_MAX;
        assert(cam_sensor_i2c_read_lens_data(&settings, &io) == -EINVAL && !nevents);
        cmd[2].i2c_settings.size = 2;
        cmd[4].op_code = CAM_SENSOR_I2C_WRITE_BURST;
        assert(cam_sensor_i2c_read_lens_data(&settings, &io) == -EOPNOTSUPP && !nevents);
        cmd[4].op_code = CAM_SENSOR_I2C_READ_RANDOM;
    } else {
        assert(cam_sensor_i2c_read_lens_data(&settings, &io) == -EINVAL && !nevents);
    }
    assert(plane[0] == 0xda && plane[8] == 0xdb);
    assert(cam_sensor_i2c_read_data(&settings, &io) == -EINVAL);
    settings.list_head = (struct list_head){2, &cmd[2]};
    assert(!cam_sensor_i2c_read_data(&settings, &io));
    assert(out[0] == 0x92 && out[1] == 0x92 && out[2] == 0x78 && out[3] == 0x56);

    nevents = 0; fail_call = 1; fail_value = I2C_COMPARE_MISMATCH;
    assert(!cam_actuator_i2c_modes_util(&io, &cmd[1], false) && nevents == 2);
    nevents = 0;
    assert(cam_actuator_i2c_modes_util(&io, &cmd[1], true) == -EIO && nevents == 1);
    struct cam_actuator_ctrl_t ctrl = {.io_master_info = io, .i2c_data = {{{2, cmd}, 1, 0}}};
    for (int kind = 0; kind < 4; ++kind) {
        nevents = deleted = sleeps = 0;
        fail_call = kind == 0 ? 0 : 1;
        fail_value = kind == 3 ? -EAGAIN : -EREMOTEIO;
        cleanup_rc = kind == 2 ? -ENOMEM : 0;
        int rc = immediate(&ctrl);
        assert(rc == ((kind == 1 || kind == 2) && CONFIG_TARGET_PRODUCT_NEZHA ? -EREMOTEIO : cleanup_rc));
        assert(deleted == 1);
        assert(sleeps == (kind == 3 && CONFIG_TARGET_PRODUCT_NEZHA));
        if (CONFIG_TARGET_PRODUCT_NEZHA && (kind == 1 || kind == 2)) assert(nevents == 1);
    }
    return 0;
}
"""

for source in (actuator, ois):
    assert "cam_sensor_parse_lens_read(" in source
    assert "cam_sensor_i2c_read_lens_data(" in source
    assert "cam_sensor_util_release_read_buf(" in source
for component in ("cam_sensor", "cam_zoom"):
    source = (root / component / (component + "_core.c")).read_text()
    assert "cam_sensor_i2c_read_data(" in source and "cam_sensor_i2c_read_lens_data(" not in source

with tempfile.TemporaryDirectory() as work:
    source = Path(work) / "lens-test.c"
    binary = Path(work) / "lens-test"
    source.write_text(pre + functions + main)
    for nezha in (0, 1):
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Werror",
                        "-g", "-no-pie", "-fsanitize=address,undefined",
                        f"-DCONFIG_TARGET_PRODUCT_NEZHA={nezha}", str(source), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
print("PASS lens mixed transactions, reply bounds, mapping lifetime, AF and parking status")
