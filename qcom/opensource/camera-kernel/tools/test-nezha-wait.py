#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the Xiaomi conditional wait parser and sensor poll with a mock CCI."""
import os
import re
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
src = root / "drivers/cam_sensor_module"
header = (src / "cam_sensor_utils/cam_sensor_cmn_header.h").read_text()
parser = (src / "cam_sensor_utils/cam_sensor_util.c").read_text()
core = (src / "cam_sensor/cam_sensor_core.c").read_text()
abi = (root / "include/uapi/camera/media/cam_sensor.h").read_text()


def function(source, name):
    start = source.index("static int " + name + "(")
    return source[start:source.index("\n}\n", start) + 3]


def block(source, name):
    start = source.index(name + " {")
    return source[start:source.index(";", source.index("\n}", start)) + 1] + "\n"


assert "generic_op_code == CAM_NEZHA_WAIT_NOT_EQUAL" in parser
assert "cmd_desc[i].length - byte_cnt" in parser
assert "return cam_nezha_poll_not_equal(io_master_info," in core
assert "case CAM_SENSOR_I2C_POLL_NOT_EQUAL:" in core

test = r"""
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef uint8_t __u8;
typedef uint16_t __u16;
typedef uint32_t __u32;
#define CCI_MASTER 1
#define IS_ENABLED(x) (x)
#define CAM_ERR(...) ((void)0)
#define pr_info_ratelimited(...) ((void)0)
struct list_head { int unused; };
struct camera_io_master { int master_type; char sensor_name[8]; void *cci_client; };
"""
for name in ("enum camera_sensor_cmd_type", "struct cam_cmd_conditional_wait"):
    test += block(abi, name)
for name in ("enum camera_sensor_i2c_type", "enum cam_sensor_i2c_cmd_type",
             "struct cam_sensor_i2c_reg_array", "struct cam_sensor_i2c_reg_setting"):
    test += block(header, name)
test += "\n".join(re.findall(r"^#define CAM_NEZHA_(?:MAX_POLL_MS|WAIT_NOT_EQUAL) .*", header, re.M))
test += r"""
_Static_assert(sizeof(struct cam_cmd_conditional_wait) == 20, "407 packet size");
_Static_assert(offsetof(struct cam_cmd_conditional_wait, timeout) == 6, "timeout ABI");
_Static_assert(CAM_SENSOR_I2C_POLL == 5 && CAM_SENSOR_I2C_POLL_NOT_EQUAL == 6, "command numbers");
struct i2c_settings_list {
    struct cam_sensor_i2c_reg_setting i2c_settings;
    enum cam_sensor_i2c_cmd_type op_code;
    struct list_head list;
};
struct i2c_settings_array { struct i2c_settings_list *item; };
static int reads, sleeps, change_at, bus_error;
static struct i2c_settings_list *cam_sensor_get_i2c_ptr(struct i2c_settings_array *s, unsigned n)
{
    assert(n == 1);
    return s->item;
}
static void usleep_range(unsigned lo, unsigned hi)
{
    assert(lo == 1000 && hi == 1010);
    sleeps++;
}
static int camera_io_dev_read(struct camera_io_master *io, uint32_t addr, uint32_t *v,
                             int at, int dt, bool probing)
{
    assert(io->master_type == CCI_MASTER && addr == 5 && at == 2 && dt == 1 && !probing);
    reads++;
    *v = reads == change_at ? 1 : 0x100ff;
    return bus_error;
}
"""
test += function(parser, "cam_nezha_parse_wait")
test += function(core, "cam_nezha_poll_not_equal")
test += r"""
int main(void)
{
    struct cam_sensor_i2c_reg_array reg = {0};
    struct i2c_settings_list e = {.i2c_settings = {.reg_setting = &reg, .size = 1}};
    struct i2c_settings_array s = {&e};
    struct camera_io_master io = {CCI_MASTER, "s5khpe", &s};
    struct cam_cmd_conditional_wait w = {
        .op_code = 4, .cmd_type = 9, .addr_type = 2, .data_type = 1,
        .timeout = 200, .reg_addr = 5, .reg_data = 255, .data_mask = 0xff
    };
    uint32_t buf[5], *p = buf, used = 8, offset = 0;
    struct list_head *list = NULL;
#define parse(n) (memcpy(buf, &w, sizeof(w)), cam_nezha_parse_wait(&io, &p, n, &s, &used, &offset, &list))
#define poll() cam_nezha_poll_not_equal(&io, &e.i2c_settings)
    if (!CONFIG_TARGET_PRODUCT_NEZHA) {
        assert(parse(20) == -EINVAL && used == 8 && p == buf);
        reg.delay = 1;
        assert(poll() == -EINVAL && !reads);
        return 0;
    }
    for (int n = 0; n < 20; n++)
        assert(parse(n) == -EINVAL);
    io.master_type = 2; assert(parse(20) == -EINVAL); io.master_type = CCI_MASTER;
    io.sensor_name[0] = 0; assert(parse(20) == -EINVAL); io.sensor_name[0] = 's';
    w.timeout = 201; assert(parse(20) == -EINVAL);
    w.timeout = 0; assert(parse(20) == -EINVAL); w.timeout = 200;
    w.data_type = 5; assert(parse(20) == -EINVAL); w.data_type = 1;
    w.addr_type = 0; assert(parse(20) == -EINVAL); w.addr_type = 2;
    w.op_code = 1; assert(parse(20) == -EINVAL); w.op_code = 4;
    w.cmd_type = 8; assert(parse(20) == -EINVAL); w.cmd_type = 9;
    s.item = NULL; assert(parse(20) == -ENOMEM); s.item = &e;
    assert(p == buf && used == 8 && !offset && !list);
    assert(!parse(20) && p == buf + 5 && used == 28 && offset == 1 && list == &e.list);
    assert(e.op_code == CAM_SENSOR_I2C_POLL_NOT_EQUAL && !reg.data_mask);
    for (change_at = 1; change_at <= 200; ++change_at) {
        reads = sleeps = 0;
        assert(!poll() && reads == change_at && sleeps == reads - 1);
    }
    reads = sleeps = 0; assert(poll() == -ETIMEDOUT && reads == 200);
    reads = sleeps = 0; bus_error = -EREMOTEIO;
    assert(poll() == -EREMOTEIO && reads == 1 && !sleeps);
    reads = 0; reg.delay = 201; assert(poll() == -EINVAL && !reads);
    reg.delay = 2; io.cci_client = NULL; assert(poll() == -EINVAL && !reads);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path, exe = Path(tmp) / "test.c", Path(tmp) / "test"
    path.write_text(test)
    for config in (0, 1):
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                        f"-DCONFIG_TARGET_PRODUCT_NEZHA={config}", path, "-o", exe], check=True)
        subprocess.run([exe], check=True, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))
print("PASS Xiaomi WAIT 4 layout, all 200 retry positions, timeout, transport and generic rejection")
