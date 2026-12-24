#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compile the actual route-selection functions against controlled monitor/console fixtures.

This exercises selection and refusal rules without pretending to execute DRM.
The real ring-3 transport is covered by gpu_route_test in a booted guest.
"""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def function(path, signature):
    source = (ROOT / path).read_text()
    start = source.index(signature)
    opening = source.index('{', start)
    depth = 1
    pos = opening + 1
    while depth:
        depth += (source[pos] == '{') - (source[pos] == '}')
        pos += 1
    return source[start:pos]


GPU_CORE = 'src/drivers/GPU/gpu_core.c'
RMI = 'src/components/RMI/spaces/rmi_space_gpu.c'
CONSOLE = 'linux/kpi/src/console.c'

# Use real kernel types, error codes, and production function bodies.
core = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define MAX(a,b) ((a)>(b)?(a):(b))
#include "drivers/GPU/gpu_core.h"
#include "components/RMI/rmi.h"
void rmi_value_clear(rmi_value_t *v) { memset(v,0,sizeof(*v)); }
static struct gpu_device devices[2];
static gpu_monitor monitors[3];
static int stack, count, prime, console_status, console_calls;
void scheduler_sleep_ms(uint64_t ms) { (void)ms; }
int gpu_monitor_count(void) { return count; }
const gpu_monitor *gpu_monitor_get(int i) { return i>=0 && i<count ? &monitors[i] : NULL; }
struct gpu_device *gpu_get_device(int i) { return i>=0 && i<2 ? &devices[i] : NULL; }
bool gpu_stack_started(void) { return stack; }
int mesa_prime_route(uint32_t *gen) { *gen=42; return prime; }
int lkpi_console_route(unsigned int d, unsigned int co, unsigned int *crtc,
                       unsigned int *fb, unsigned int *w, unsigned int *h) {
    console_calls++;
    if(d!=1 || co!=10) return 0;
    if(console_status!=1) return console_status;
    *crtc=50; *fb=60; *w=1024; *h=768;
    return 1;
}
'''
core += '\n'.join(function(GPU_CORE,s) for s in ('static int lease_target_once(', 'static int lease_target(', 'int gpu_monitor_lease_target('))
core += '\n'+function(RMI,'static int ret_int(')
core += '\n'+function(RMI,'static int rgba_target(')+'\n'+function(RMI,'static int render_target(')
core += r'''
int main(void) {
    rmi_value_t a={.type=RMI_INT,.u.i=-1},v[3]={{0}};
    gpu_present p={0};
    prime=0; count=0;
    assert(render_target(NULL,&a,1,v,3)==3 && v[0].u.i==-1 && v[1].u.i==-1);
    assert(!console_calls && rgba_target(NULL,&a,1,v,2)==RMI_ERR_NOENT);
    stack=1;
    devices[0].flags=devices[1].flags=GPU_DEV_FLAG_BOUND|GPU_DEV_FLAG_MODESET;
    devices[0].primary_devt=1; devices[1].primary_devt=2;
    count=1; monitors[0]=(gpu_monitor){.dev_idx=0,.connected=1,.connector_id=10};
    console_status=1;
    assert(render_target(NULL,&a,1,v,3)==3 && v[0].u.i==0 && v[1].u.i==0 && v[2].u.i==42);
    assert(rgba_target(NULL,&a,1,v,2)==2 && v[0].u.i==0 && v[1].u.i==0);
    assert(lease_target(0,0,&p)==GPU_OK && p.lease_orig==60 && p.lease_front==60 && p.crtc_id==50 && p.fb_w==1024 && p.fb_h==768);
    assert(!monitors[0].enabled && !monitors[0].fb_id); /* never adopts console storage into managed monitor */
    console_status=-16;
    assert(render_target(NULL,&a,1,v,3)==RMI_ERR_BUSY);
    console_status=0;
    assert(render_target(NULL,&a,1,v,3)==RMI_ERR_NOENT);
    console_status=1;
    assert(lease_target(1,0,&p)==GPU_ERR_UNSUPPORTED); /* not this device */
    monitors[0].cloned=1;
    assert(render_target(NULL,&a,1,v,3)==RMI_ERR_NOENT);
    monitors[0].cloned=0;
    monitors[1]=(gpu_monitor){.dev_idx=0,.connected=1,.enabled=1,.connector_id=11,.crtc_id=51,.fb_id=61,.mode_current=0,.mode_count=1};
    monitors[1].modes[0].hdisplay=1280; monitors[1].modes[0].vdisplay=720;
    count=2;
    assert(render_target(NULL,&a,1,v,3)==RMI_ERR_BUSY); /* ambiguous */
    assert(rgba_target(NULL,&a,1,v,2)==2 && v[1].u.i==1); /* old managed route wins */
    monitors[2]=monitors[1]; monitors[2].connector_id=12; count=3;
    assert(rgba_target(NULL,&a,1,v,2)==RMI_ERR_BUSY); /* two managed heads */
    count=2;
    a.u.i=0;
    assert(rgba_target(NULL,&a,1,v,2)==2 && v[1].u.i==0); /* explicit console head */
    a.u.i=1;
    assert(render_target(NULL,&a,1,v,3)==3 && v[1].u.i==1);
    assert(lease_target(0,1,&p)==GPU_OK && p.lease_orig==61 && p.fb_w==1280);
    monitors[1].fb_id=0;
    assert(render_target(NULL,&a,1,v,3)==RMI_ERR_NOENT); /* no fallback for malformed managed head */
    a.u.i=-1; prime=1;
    assert(render_target(NULL,&a,1,v,3)==RMI_ERR_NOENT); /* never selects other GPU */
    prime=-1;
    assert(render_target(NULL,&a,1,v,3)==3 && v[0].u.i==-1 && v[1].u.i==-1);
    puts("RMI_ROUTE_HOST PASS");
}
'''

# Verify the real LKPI read-only predicate, including held connector refusal.
console = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stddef.h>
#include <errno.h>
struct mutex { int unavailable, held; };
static int mutex_trylock(struct mutex *m) { if(m->unavailable) return 0; assert(!m->held); m->held=1; return 1; }
static void mutex_unlock(struct mutex *m) { assert(m->held); m->held=0; }
struct base { unsigned id; };
struct drm_device { unsigned devt; };
struct drm_crtc { struct base base; };
struct drm_framebuffer { struct base base; unsigned width,height; };
struct drm_display_mode { unsigned hdisplay,vdisplay; };
#define connector_status_connected 1
struct drm_connector { struct base base; int status; };
struct drm_mode_set { struct drm_framebuffer *fb; struct drm_crtc *crtc; struct drm_display_mode *mode; unsigned x,y; struct drm_connector **connectors; size_t num_connectors; };
struct drm_client_dev { struct drm_device *dev; struct mutex modeset_mutex; struct drm_mode_set *modesets; };
struct drm_client_buffer { struct drm_framebuffer *fb; };
struct luos_con { struct drm_client_dev client; struct mutex lock; struct drm_client_buffer *buffer; int attached; };
static struct luos_con *con_active;
static struct mutex con_global_lock;
static unsigned con_devt(struct drm_device *d) { return d->devt; }
static int held;
static int con_modeset_held(struct luos_con *c, struct drm_mode_set *m) { (void)c;(void)m;return held; }
#define drm_client_for_each_modeset(ms,client) for(ms=(client)->modesets; ms->crtc; ms++)
'''
console += '\n'+function(CONSOLE,'int lkpi_console_route(')
console += r'''
int main(void) {
    struct drm_device d={1};
    struct drm_crtc crtc={{50}};
    struct drm_framebuffer fb={{60},1024,768}, other={{70},1024,768};
    struct drm_display_mode mode={1024,768};
    struct drm_connector co={{10},connector_status_connected};
    struct drm_connector *connectors[]={&co};
    struct drm_mode_set ms[]={{.fb=&fb,.crtc=&crtc,.mode=&mode,.connectors=connectors,.num_connectors=1},{0}};
    struct drm_client_buffer buffer={.fb=&fb};
    struct luos_con con={.client={.dev=&d,.modesets=ms},.buffer=&buffer,.attached=1};
    unsigned c=0,f=0,w=0,h=0;
#define ROUTE() lkpi_console_route(1,10,&c,&f,&w,&h)
    assert(ROUTE()==0); con_active=&con;
    assert(ROUTE()==1 && c==50 && f==60 && w==1024 && h==768);
    held=1; assert(ROUTE()==0); held=0; /* explicitly held/off */
    ms[0].num_connectors=2; assert(ROUTE()==0); ms[0].num_connectors=1; /* cloned */
    ms[0].x=5; assert(ROUTE()==0); ms[0].x=0;
    ms[0].fb=&other; assert(ROUTE()==0); ms[0].fb=&fb; /* non-console FB */
    fb.width=2048; assert(ROUTE()==0); fb.width=1024; /* shared desktop */
    co.status=0; assert(ROUTE()==0); co.status=1;
    assert(!lkpi_console_route(2,10,&c,&f,&w,&h));
    con_global_lock.unavailable=1; assert(ROUTE()==-EBUSY); con_global_lock.unavailable=0;
    con.lock.unavailable=1; assert(ROUTE()==-EBUSY); con.lock.unavailable=0;
    con.client.modeset_mutex.unavailable=1; assert(ROUTE()==-EBUSY); con.client.modeset_mutex.unavailable=0;
    assert(!con_global_lock.held && !con.lock.held && !con.client.modeset_mutex.held);
    assert(ROUTE()==1);
    puts("LKPI_CONSOLE_ROUTE_HOST PASS");
}
'''
with tempfile.TemporaryDirectory() as td:
    for name, body in [('core',core),('console',console)]:
        c=Path(td)/f'{name}.c'; exe=c.with_suffix('')
        c.write_text(body)
        subprocess.run(['cc','-std=gnu11','-Wall','-Wextra','-Werror','-I',str(ROOT/'src'),str(c),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
