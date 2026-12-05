#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise P1 shared rail votes and cold EEPROM polling without hardware."""

import os
from pathlib import Path
import subprocess
import tempfile

src = Path(__file__).resolve().parents[1] / "drivers/cam_sensor_module"
util = (src / "cam_sensor_utils/cam_sensor_util.c").read_text()
eeprom = (src / "cam_eeprom/cam_eeprom_core.c").read_text()


def function(s, start):
    a = s.index(start)
    return s[a:s.index("\n}", a) + 2] + "\n"


up = function(util, "int cam_sensor_core_power_up(")
vote = up[up.index("if (power_setting->valid_config)"):]
vote = vote[:vote.index("rc =  cam_soc_util_regulator_enable(")]
assert "cam_nezha_tele_poll_retry(e_ctrl, &emap[j], rc)" in eeprom
test = r"""
#include <assert.h>
#include <stdbool.h>
#include <string.h>
typedef unsigned int u32;
#define IS_ENABLED(x) (x)
#define CCI_MASTER 1
#define CAM_INFO(...) do {} while (0)
struct rail {
    int index;
    const char *rgltr_name[1];
    u32 rgltr_min_volt[1], rgltr_max_volt[1];
};
struct power { bool valid_config; long config_val; };
struct io { int master_type; };
struct cam_eeprom_ctrl_t { struct io io_master_info; struct rail soc_info; };
struct cam_eeprom_memory_map_t {
    struct { u32 addr, data, addr_type, data_type; } poll;
};
static int reads, ready_at, fault_at;
static void usleep_range(int lo, int hi)
{
    assert(lo > 0 && lo <= hi && hi <= 1200);
}
static int camera_io_dev_read(struct io *io, u32 addr, u32 *data,
                              u32 at, u32 dt, bool probe)
{
    assert(io->master_type == CCI_MASTER && addr == 5);
    assert(at == 2 && dt == 1 && !probe);
    reads++;
    *data = reads == ready_at ? 1 : 0xff;
    return reads == fault_at ? -5 : 0;
}
"""
test += function(util, "static bool cam_nezha_shared_tele_rail(")
test += function(eeprom, "static int cam_nezha_tele_poll_retry(")
test += """
static void check(struct rail *soc_info, struct power *power_setting,
                  u32 min, u32 max)
{
    int vreg_idx = 0;
    u32 seq_min_volt, seq_max_volt;
""" + vote + """
    assert(seq_min_volt == min && seq_max_volt == max);
}
int main(void)
{
    struct rail r = {3, {"cam_v_custom1"}, {1800000}, {2800000}};
    struct power p = {true, 1800000};
    struct cam_eeprom_ctrl_t e = {{CCI_MASTER}, {.index = 3}};
    struct cam_eeprom_memory_map_t m = {{5, 1, 2, 1}};
    bool p1 = CONFIG_TARGET_PRODUCT_NEZHA;
    check(&r, &p, 1800000, p1 ? 2800000 : 1800000);
    p.config_val = 2800000;
    check(&r, &p, 2800000, 2800000);
    r.rgltr_name[0] = "cam_vaf";
    r.rgltr_max_volt[0] = 3304000;
    check(&r, &p, 2800000, p1 ? 3304000 : 2800000);
    r.index = 0;
    check(&r, &p, 2800000, 2800000);
    r.index = 3;
    r.rgltr_name[0] = "cam_vana";
    check(&r, &p, 2800000, 2800000);
    p.valid_config = false;
    p.config_val = 4000000;
    check(&r, &p, 1800000, 3304000);
    assert(!cam_nezha_shared_tele_rail(3, NULL));

    assert(cam_nezha_tele_poll_retry(&e, &m, 0) == 0);
    assert(cam_nezha_tele_poll_retry(&e, &m, -5) == -5);
    e.soc_info.index = 0;
    assert(cam_nezha_tele_poll_retry(&e, &m, 1) == 1);
    e.soc_info.index = 3;
    e.io_master_info.master_type = 0;
    assert(cam_nezha_tele_poll_retry(&e, &m, 1) == 1);
    e.io_master_info.master_type = CCI_MASTER;
    m.poll.addr = 6;
    assert(cam_nezha_tele_poll_retry(&e, &m, 1) == 1);
    m.poll.addr = 5;
    m.poll.data = 2;
    assert(cam_nezha_tele_poll_retry(&e, &m, 1) == 1);
    assert(!reads);
    m.poll.data = 1;
    assert(cam_nezha_tele_poll_retry(&e, &m, 1) == 1);
    assert(reads == (p1 ? 40 : 0));
    if (p1) {
        reads = 0;
        ready_at = 3;
        assert(!cam_nezha_tele_poll_retry(&e, &m, 1) && reads == 3);
        reads = 0;
        fault_at = 2;
        assert(cam_nezha_tele_poll_retry(&e, &m, 1) == -5 && reads == 2);
    }
}
"""

with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp) / "test"
    for mode in ("0", "1"):
        subprocess.run([os.getenv("CC", "cc"), "-std=c11", "-Wall", "-Werror",
                        "-DCONFIG_TARGET_PRODUCT_NEZHA=" + mode,
                        "-x", "c", "-", "-o", out], input=test, text=True, check=True)
        subprocess.run([out], check=True)

print("PASS P1/non-P1 shared votes, cold ready, timeout and I/O errors")
