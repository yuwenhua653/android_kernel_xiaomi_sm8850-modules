#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the P1 DAC, mute and read-only PAL callbacks without I2C."""
import os
from pathlib import Path
import subprocess
import tempfile

d = Path(__file__).resolve().parents[1] / 'asoc/codecs/tas25xx/src'
codec = (d / 'tas25xx-codec.c').read_text()
logic = (d / 'tas25xx-logic.c').read_text()
assert codec.index('p_tas25xx->device_used = 1;') < codec.index('INIT_DELAYED_WORK(&p_tas25xx->fw_load_work')
for attr in ('iv_vbat', 'drv_opmode'):
    assert 'DEVICE_ATTR_RO(' + attr + ')' in logic

def fn(src, sig):
    body = src[src.index('static ' + sig + '('):]
    return body[:body.index('\n}')+2] + '\n'

model = r'''
#include <errno.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
typedef unsigned u32;
#define CONFIG_TARGET_PRODUCT_NEZHA 1
#define IS_ENABLED(x) (x)
#define guard(x) mutex_lock
#define mutex_lock(x) ((void)0)
#define mutex_unlock(x) ((void)0)
#define atomic_read(p) (*(p))
#define dev_info(...) ((void)0)
#define dev_err(...) ((void)0)
#define dev_dbg(...) ((void)0)
#define dev_warn(...) ((void)0)
#define fw_load_required(t) 0
#define tas25xx_start_fw_load(t,n) 1
#define sysfs_emit(buf, ...) snprintf(buf, 32, __VA_ARGS__)
enum { SND_SOC_DAPM_POST_PMU, SND_SOC_DAPM_PRE_PMD, TAS_POWER_ACTIVE,
       TAS_POWER_MUTE, TAS_POWER_SHUTDOWN, SNDRV_PCM_STREAM_PLAYBACK };
struct linux_platform { int unused; };
struct device_attribute;
struct snd_kcontrol;
struct tas25xx_priv {
    void *platform_data;
    int dev_init_status, m_power_state, dac_power, curr_mn_iv_width, curr_mn_vbat;
};
struct device { struct tas25xx_priv *data; };
struct snd_soc_component { struct tas25xx_priv *data; };
struct snd_soc_dapm_widget { struct snd_soc_component *dapm; };
struct snd_soc_dai { struct snd_soc_component *component; };
#define dev_get_drvdata(d) ((d)->data)
#define snd_soc_dapm_to_component(d) (d)
#define snd_soc_component_get_drvdata(c) ((c)->data)
static int calls, mode;
static int tas25xx_get_drv_channel_opmode(void) { return mode; }
static int tas25xx_set_power_state(struct tas25xx_priv *t,int state,unsigned mask)
{
    assert(mask==0xffff && t->dev_init_status==1);
    t->m_power_state=state;
    ++calls;
    return 0;
}
'''
test = r'''
int main(void)
{
    struct tas25xx_priv t={.m_power_state=TAS_POWER_SHUTDOWN};
    struct device d={&t};
    struct snd_soc_component c={&t};
    struct snd_soc_dapm_widget w={&c};
    struct snd_soc_dai dai={&c};
    char out[32];

    assert(iv_vbat_show(&d,NULL,out)==-EAGAIN);
    assert(drv_opmode_show(&d,NULL,out)==-EAGAIN);
    assert(tas25xx_dac_event(&w,NULL,SND_SOC_DAPM_POST_PMU)==-EAGAIN);
    assert(!calls && !t.dac_power);
    t.dev_init_status=1;
    t.curr_mn_iv_width=16;
    t.curr_mn_vbat=1;
    assert(iv_vbat_show(&d,NULL,out)>0 && !strcmp(out,"0x10010\n"));
    mode=3;
    assert(drv_opmode_show(&d,NULL,out)>0 && !strcmp(out,"0x3\n"));
    mode=1;
    assert(drv_opmode_show(&d,NULL,out)>0 && !strcmp(out,"0x1\n"));
    assert(!tas25xx_mute_stream(&dai,0,SNDRV_PCM_STREAM_PLAYBACK) && !calls);
    assert(!tas25xx_dac_event(&w,NULL,SND_SOC_DAPM_POST_PMU));
    assert(t.dac_power && t.m_power_state==TAS_POWER_ACTIVE);
    assert(!tas25xx_mute_stream(&dai,1,SNDRV_PCM_STREAM_PLAYBACK) && calls==1);
    assert(!tas25xx_dac_event(&w,NULL,SND_SOC_DAPM_PRE_PMD));
    assert(!tas25xx_mute_stream(&dai,0,SNDRV_PCM_STREAM_PLAYBACK));
    assert(!t.dac_power && t.m_power_state==TAS_POWER_SHUTDOWN && calls==2);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'test.c'
    binary = Path(tmp) / 'test'
    src.write_text(model + fn(codec, 'int tas25xx_dac_event') +
                   fn(codec, 'int tas25xx_mute_stream') +
                   fn(logic, 'ssize_t iv_vbat_show') + fn(logic, 'ssize_t drv_opmode_show') + test)
    subprocess.run([os.getenv('CC', 'cc'), '-std=c11', '-fsanitize=address,undefined',
                    str(src), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print('PASS P1 DAC power sequencing, readiness, late mute and active PAL format')
