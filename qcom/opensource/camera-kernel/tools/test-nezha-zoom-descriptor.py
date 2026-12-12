#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the actual zoom slave-info parser against exact-size heap allocations."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
core = (root / 'drivers/cam_sensor_module/cam_zoom/cam_zoom_core.c').read_text()
parser = core[core.index('int32_t cam_zoom_slaveInfo_pkt_parser('):]
parser = parser[:parser.index('\n}')+2]
guard = core[core.index('if (!z_ctrl->noupdate_fw_flash &&'):]
assert guard.index('cam_sem1218s_zoom_fw_download(z_ctrl)') < guard.index('\n\t\t}')
assert core.count('cam_sem1218s_zoom_fw_download(z_ctrl)') == 1
uapi = (root / 'include/uapi/camera/media/cam_sensor.h').read_text()
cmd = re.search(r'struct cam_cmd_zoom_info \{.*?\} __attribute__\(\(packed\)\);', uapi, re.S)[0]
model = r'''
#include <stdint.h>
#include <stddef.h>
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#define MAX_ZOOM_NAME_SIZE 64
#define ZOOM_NAME_LEN 64
#define CCI_MASTER 1
#define I2C_MASTER 2
#define IS_ENABLED(x) (x)
#define CAM_ERR(...) ((void)0)
#define CAM_DBG(...) ((void)0)
typedef uint8_t __u8;
typedef uint16_t __u16;
typedef uint32_t __u32;
struct cci { int sid, i2c_freq_mode; };
struct qup { struct { int addr; } *i2c_client; };
struct cam_zoom_ctrl_t {
    struct { int master_type; struct cci *cci_client; struct qup *qup_client; } io_master_info;
    unsigned zoom_3polefw_version, zoom_5polefw_version, zoom_5poleP2fw_version;
    unsigned zoom_5poleP2Recalfw_version, zoom_hw_version;
    unsigned noupdate_fw_flash;
    char zoom_name[64];
};
'''
test = r'''
int main(void)
{
    struct cam_cmd_zoom_info info = {
        .slave_addr=0x54, .zoom_hw_version=3, .zoom_3polefw_version=7,
    };
    _Static_assert(sizeof(info)==93, "zoom ABI");
    memset(info.zoom_name,'Z',sizeof(info.zoom_name));
    for (size_t n=0; n<=96; n++) {
        struct cci client = {.sid=9};
        struct cam_zoom_ctrl_t z = {.io_master_info={CCI_MASTER,&client,NULL}};
        void *buf = calloc(1,n ? n : 1);
        memcpy(buf,&info,n<sizeof(info) ? n : sizeof(info));
        int rc=cam_zoom_slaveInfo_pkt_parser(&z,buf,n);
        if(n<93 && !(CONFIG_TARGET_PRODUCT_NEZHA && n==92)) {
            assert(rc==-EINVAL && client.sid==9 && !z.zoom_hw_version);
        } else {
            assert(!rc && client.sid==0x2a && z.zoom_hw_version==3);
            assert(z.zoom_3polefw_version==7 && strlen(z.zoom_name)==63);
            assert(z.noupdate_fw_flash==(n==92));
        }
        free(buf);
    }
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'test.c'
    binary = Path(tmp) / 'test'
    src.write_text(model + cmd + '\n' + parser + test)
    for mode in (0, 1):
        subprocess.run([os.getenv('CC', 'cc'), '-std=c11', '-fsanitize=address,undefined',
                        '-DCONFIG_TARGET_PRODUCT_NEZHA=' + str(mode),
                        str(src), '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
print('PASS complete, word-sized and malformed zoom descriptors on P1 and generic builds')
