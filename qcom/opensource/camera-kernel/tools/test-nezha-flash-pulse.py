#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the camera driver's 407 fire parser, dispatch and LED/timer code with modeled I/O."""
import os
from pathlib import Path
import struct
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
base = root / 'drivers/cam_sensor_module/cam_flash'
core = (base / 'cam_flash_core.c').read_text()
header = (base / 'cam_flash_dev.h').read_text()
uapi = (root / 'include/uapi/camera/media/cam_sensor.h').read_text()
common = (base.parent / 'cam_sensor_utils/cam_sensor_cmn_header.h').read_text()

def definition(source, name, end):
    start = source.index(name)
    return source[start:source.index(end, start) + len(end)] + '\n'

preamble = r"""
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <errno.h>
#include <limits.h>
#include <string.h>
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64;
typedef u8 __u8; typedef uint16_t __u16; typedef u32 __u32; typedef u64 __u64;
#define CAM_FLASH_MAX_LED_TRIGGERS 2
#define KTIME_MAX INT64_MAX
#define USEC_PER_SEC 1000000
#define NSEC_PER_USEC 1000
#define UA_PER_MA 1000
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define CAM_ERR(...) ((void)0)
#define CAM_DBG(...) ((void)0)
#define CAM_WARN(...) ((void)0)
#define IS_REACHABLE(x) 1
#define div_u64(a,b) ((a)/(b))
#define ns_to_ktime(x) (x)
#define min(a,b) ((a)<(b)?(a):(b))
#define set_bit(i,p) (*(p)|=1ul<<(i))
#define clear_bit(i,p) (*(p)&=~(1ul<<(i)))
#define for_each_set_bit(i,p,n) for ((i)=0;(i)<(n);(i)++) if (*(p)&(1ul<<(i)))
#define container_of(p,type,member) ((type*)((char*)(p)-offsetof(type,member)))
enum cam_flash_flush_type { FLUSH_ALL, FLUSH_REQ };
enum led_brightness { LED_OFF, LED_FULL=255 };
enum hrtimer_restart { HRTIMER_NORESTART };
enum { HRTIMER_MODE_REL, system_highpri_wq, CAM_FLASH_STATE_START=3, CAM_PKT_NOP_OPCODE=0x7f };
struct work_struct {void (*run)(struct work_struct *);bool queued;};
struct hrtimer {enum hrtimer_restart (*run)(struct hrtimer *);u64 delay;bool armed;};
#define INIT_WORK(w,f) ((w)->run=(f))
static void cam_hrtimer_setup(struct hrtimer *a, struct hrtimer *b,
    enum hrtimer_restart (*first)(struct hrtimer*),enum hrtimer_restart (*last)(struct hrtimer*))
{a->run=first;b->run=last;}
static bool in_timer;
static void hrtimer_start(struct hrtimer *t,u64 ns,int mode){t->armed=true;t->delay=ns;}
static void hrtimer_cancel(struct hrtimer *t){t->armed=false;}
static void queue_work(int queue,struct work_struct *w){w->queued=true;}
static void cancel_work_sync(struct work_struct *w){w->queued=false;}
static void expire(struct hrtimer *t){assert(t->armed);t->armed=false;in_timer=true;t->run(t);in_timer=false;}
static void run(struct work_struct *w){assert(w->queued);w->queued=false;w->run(w);}
struct led_classdev { int id,level; };
struct led_classdev_flash {struct {u32 min,step,max;} brightness,timeout;u32 ua,us;int id;bool strobe;};
static int available=1000,read_error,fail_on=-1,off_count;
static int qcom_flash_led_get_max_avail_current(struct led_classdev *l,int *ma)
{assert(!in_timer);*ma=available;return read_error;}
static int led_set_brightness_sync(struct led_classdev *l,enum led_brightness value)
{assert(!in_timer);l->level=value;if(!value)off_count++;return value&&l->id==fail_on?-EIO:0;}
static int led_set_flash_brightness(struct led_classdev_flash *l,u32 v)
{assert(!in_timer&&v>=l->brightness.min);l->ua=v;return 0;}
static int led_set_flash_timeout(struct led_classdev_flash *l,u32 v)
{assert(!in_timer&&v<=l->timeout.max);l->us=v;return 0;}
static int led_set_flash_strobe(struct led_classdev_flash *l,bool on)
{assert(!in_timer);l->strobe=on;if(!on)off_count++;return on&&l->id==fail_on?-EIO:0;}
"""
parts = [preamble,
    definition(uapi, 'enum camera_sensor_cmd_type {', '\n};'),
    definition(common, 'enum camera_flash_opcode {', '\n};'),
    definition(uapi, 'struct cam_flash_set_on_off {', '__attribute__((packed));'),
    definition(header, 'struct cam_flash_common_attr {', '\n};'),
    definition(header, 'struct cam_flash_frame_setting {', '\n};'),
    definition(header, 'struct precise_flash_ctrl_t {', '\n};'),
    r"""
#define MAX_PER_FRAME_ARRAY 8
struct cam_flash_private_soc {u32 torch_max_current[2],flash_max_current[2];};
struct cam_flash_ctrl {
    struct precise_flash_ctrl_t precise_flash;
    struct {struct cam_flash_private_soc *soc_private;} soc_info;
    struct led_classdev *pmic_lcdev[2];struct led_classdev_flash *pmic_flcdev[2];
    unsigned flash_num_sources;int flash_state,led_cldev_en;
    struct cam_flash_frame_setting nrt_info,per_frame[MAX_PER_FRAME_ARRAY];
};
""",
    core[core.index('static int cam_flash_direct_off('):core.index('static void cam_flash_set_brightness(')],
    definition(core, 'static int cam_flash_decode_fire(', '\n}'),
    r"""
#define cam_flash_low(f,d) cam_flash_direct_fire(f,d,CAMERA_SENSOR_FLASH_OP_FIRELOW)
#define cam_flash_high(f,d) cam_flash_direct_fire(f,d,CAMERA_SENSOR_FLASH_OP_FIREHIGH)
#define cam_flash_duration(f,d) cam_flash_direct_fire(f,d,CAMERA_SENSOR_FLASH_OP_FIREDURATION)
#define cam_flash_off(f) cam_flash_cancel_pulse(f)
#define cam_flash_ops cam_flash_direct_fire
#define usleep_range(a,b) ((void)0)
#define cam_flash_pmic_delete_req(f,id) ((void)0)
#define cam_flash_pmic_flush_nrt(f) ((void)0)
""",
    definition(core, 'int cam_flash_pmic_flush_request(', '\n}'),
    definition(core, 'int cam_flash_pmic_apply_setting(', '\n}')]
# 407 FirePMIC reserves eight DWORDs, writes opcode at 4, type at 5 and
# nanosecond duration/wait at 16/24. The values are test cases.
def packet(kind, op, current, duration=0, wait=0):
    return struct.pack('<IBBHIIQQ', 2, op, kind, 0, *current, duration, wait)

for name, buf in {
    'low': packet(11,5,(50,100),12000000000,4000000),
    'mainflash': packet(11,4,(180,0),200000,0),
    'delayed': packet(11,4,(180,210),3000000,250000),
    'widget': packet(14,5,(50,0),1000000),
    'initial': packet(16,5,(0,50),2000000),
    'off': packet(11,1,(0,0)),
}.items():
    parts.append('static const u8 '+name+'[]={' + ','.join(map(str,buf)) + '};\n')
parts.append(r"""
int main(void) {
    struct cam_flash_private_soc soc={{250000,250000},{500000,500000}};
    struct led_classdev l[2]={{.id=0},{.id=1}};
    struct led_classdev_flash led[2]={
        {.id=0,.brightness={10000,10000,500000},.timeout.max=800000},
        {.id=1,.brightness={10000,10000,500000},.timeout.max=1000000}};
    struct cam_flash_ctrl f={.soc_info={&soc},.pmic_lcdev={l,l+1},.pmic_flcdev={led,led+1},
        .flash_num_sources=2,.flash_state=CAM_FLASH_STATE_START,.led_cldev_en=1};
    struct precise_flash_ctrl_t *p=&f.precise_flash;
    struct cam_flash_frame_setting *d=&f.per_frame[1];
    _Static_assert(sizeof(struct cam_flash_set_on_off)==32,"407 PMIC fire descriptor");
    cam_flash_init_pulse(&f);
    for (size_t n=0;n<32;n++) assert(cam_flash_decode_fire(low,n,11,1,d)==-EINVAL);
    u8 invalid[32];memcpy(invalid,low,32);invalid[0]=3;
    assert(cam_flash_decode_fire(invalid,32,11,1,d)==-EINVAL);
    invalid[0]=2;invalid[4]=6;assert(cam_flash_decode_fire(invalid,32,11,1,d)==-EINVAL);
    assert(cam_flash_decode_fire(low,32,14,1,d)==-EINVAL);
    assert(!cam_flash_decode_fire(low,32,11,1,d)&&!cam_flash_pmic_apply_setting(&f,1));
    assert(l[0].level==51 && l[1].level==102 && !led[0].strobe && p->off_timer.delay==12000000000ULL);
    expire(&p->off_timer);assert(l[0].level==51);run(&p->off_work);assert(!l[0].level&&!l[1].level);
    assert(!cam_flash_decode_fire(widget,32,14,0,&f.nrt_info)&&!cam_flash_pmic_apply_setting(&f,0));
    assert(l[0].level&&!l[1].level);
    assert(!cam_flash_decode_fire(initial,32,16,0,&f.nrt_info)&&!cam_flash_pmic_apply_setting(&f,0));
    assert(!l[0].level&&l[1].level&&p->off_timer.delay==2000000);
    assert(!cam_flash_decode_fire(mainflash,32,11,1,d)&&!cam_flash_pmic_apply_setting(&f,1));
    assert(!l[1].level&&led[0].strobe&&!led[1].strobe&&led[0].ua==180000&&p->off_timer.delay==200000);
    expire(&p->off_timer);run(&p->off_work);assert(!led[0].strobe);
    assert(!cam_flash_decode_fire(delayed,32,11,1,d)&&!cam_flash_pmic_apply_setting(&f,1));
    assert(!led[0].strobe&&p->on_timer.delay==250000);
    expire(&p->on_timer);assert(!led[0].strobe&&p->on_work.queued);cam_flash_cancel_pulse(&f);
    assert(!p->on_work.queued&&!p->off_timer.armed&&!led[0].strobe);
    assert(!cam_flash_pmic_apply_setting(&f,1));expire(&p->on_timer);run(&p->on_work);
    assert(led[0].strobe&&led[1].strobe);
    expire(&p->off_timer);assert(!cam_flash_decode_fire(off,32,11,1,d)&&!cam_flash_pmic_apply_setting(&f,1));
    assert(!p->off_work.queued&&!led[0].strobe&&!led[1].strobe);
    available=75;assert(!cam_flash_decode_fire(low,32,11,1,d)&&!cam_flash_pmic_apply_setting(&f,1));
    assert(l[0].level==25&&l[1].level==51);
    available=0;assert(cam_flash_pmic_apply_setting(&f,1)==-ERANGE&&!l[0].level&&!l[1].level);
    available=1000;read_error=-EIO;assert(cam_flash_pmic_apply_setting(&f,1)==-EIO);read_error=0;
    fail_on=1;assert(cam_flash_pmic_apply_setting(&f,1)==-EIO&&!p->active&&!l[0].level&&!l[1].level);
    fail_on=-1;
    assert(!cam_flash_decode_fire(delayed,32,11,9,d)&&!cam_flash_pmic_apply_setting(&f,9));
    assert(!cam_flash_pmic_flush_request(&f,FLUSH_REQ,1)&&p->on_timer.armed&&d->cmn_attr.is_settings_valid);
    assert(!cam_flash_pmic_flush_request(&f,FLUSH_REQ,9)&&!p->on_timer.armed&&!d->cmn_attr.is_settings_valid);
    assert(!cam_flash_decode_fire(low,32,11,1,d)&&!cam_flash_pmic_apply_setting(&f,1));
    assert(!cam_flash_pmic_flush_request(&f,FLUSH_ALL,0)&&!p->off_timer.armed&&!l[0].level);
    assert(!cam_flash_decode_fire(low,32,11,1,d));d->flash_active_time_ns=0;assert(cam_flash_pmic_apply_setting(&f,1)==-ERANGE);
    /* 407 routes each rear camera flash to one logical PMH0101 LED. */
    f.flash_num_sources=1; f.pmic_lcdev[1]=NULL; f.pmic_flcdev[1]=NULL;
    assert(!cam_flash_decode_fire(mainflash,32,11,1,d));
    assert(!cam_flash_pmic_apply_setting(&f,1));
    assert(led[0].strobe && led[0].ua==180000 && !led[1].strobe);
    assert(!cam_flash_decode_fire(low,32,11,1,d));
    assert(!cam_flash_pmic_apply_setting(&f,1));
    assert(!led[0].strobe && l[0].level==51 && !l[1].level);
    available=30;
    assert(!cam_flash_pmic_apply_setting(&f,1) && l[0].level==30 && !l[1].level);
    assert(!cam_flash_decode_fire(initial,32,16,0,&f.nrt_info));
    assert(cam_flash_pmic_apply_setting(&f,0)==-ENODEV && !p->active);
    assert(!cam_flash_decode_fire(low,32,11,1,d));
    d->led_current_ma[0]=d->led_current_ma[1]=0;
    assert(!cam_flash_pmic_apply_setting(&f,1) && !p->active && !p->on_timer.armed);
    d->cmn_attr.count=3;
    assert(cam_flash_pmic_apply_setting(&f,1)==-EINVAL && !p->active);
    d->cmn_attr.count=1; d->led_current_ma[0]=50; f.flash_num_sources=0;
    assert(cam_flash_pmic_apply_setting(&f,1)==-ENODEV && !p->active);
    return 0;
}
""")
with tempfile.TemporaryDirectory() as folder:
    source, exe = Path(folder)/'flash.c', Path(folder)/'flash'
    source.write_text('\n'.join(parts))
    subprocess.run([os.environ.get('CC','cc'),'-O1','-g','-fsanitize=address,undefined',
        '-fno-omit-frame-pointer',str(source),'-o',str(exe)],check=True)
    subprocess.run([exe],check=True)
print('PASS 407 PMIC packet, INIT/WIDGET/FIRE dispatch, both timer edges, cancellation and current limits')
