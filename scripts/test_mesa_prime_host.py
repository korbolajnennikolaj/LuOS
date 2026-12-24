#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise production PRIME publication, reservation and Mesa start joining on host fixtures."""
from pathlib import Path
import subprocess
import tempfile

ROOT=Path(__file__).resolve().parents[1]
source=(ROOT/'src/drivers/GPU/mesa_translator.c').read_text()


def fn(signature):
    start=source.index(signature)
    pos=source.index('{',start)+1
    depth=1
    while depth:
        depth+=(source[pos]=='{')-(source[pos]=='}')
        pos+=1
    return source[start:pos]


body=r'''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#define MAX(a,b) ((a)>(b)?(a):(b))
#include "drivers/GPU/gpu_core.h"
#define MESA_PRIME_AUTO (-1)
#define MESA_PRIME_LLVM 0
#define MESA_HOST_BOOT_MS 120000
#define MESA_HOST_STALE_GRACE_MS 1500
#define MESA_HOST_STALE_KILL_MS 10000
#define LOG_INFO(...) do {} while(0)
#define LOG_WARNING(...) do {} while(0)
#define spin_lock_irqsave(l) fake_lock()
#define spin_unlock_irqrestore(l,f) fake_unlock(f)
static int locked;
static uint64_t fake_lock(void) { assert(!locked); locked=1; return 0; }
static void fake_unlock(uint64_t f) { assert(locked && !f); locked=0; }
static uint64_t mesa_prime_state;
static uint64_t mesa_policy_revision,mesa_policy_applied,mesa_policy_reprobe,mesa_host_serial,mesa_host_policy_revision;
static uint32_t mesa_host_gen;
static int mesa_prime_sel=MESA_PRIME_AUTO,mesa_rejected_card,mesa_prime_boot_fails;
static int host_pinned,mesa_host_pid,mesa_host_card,mesa_host_starting;
static bool mesa_host_retiring,mesa_boot_done,mesa_failed_v;
static char mesa_host_drm_node[16],mesa_host_driver[24];
static struct gpu_device devices[3];
static uint64_t fake_now,observed_generation;
static int mutate_policy,check_published,task_starts,kills,sleeps,spawn_behavior;
int gpu_get_device_count(void) { return 3; }
struct gpu_device *gpu_get_device(int i) { return i>=0&&i<3?&devices[i]:NULL; }
void gpu_core_refresh(void) {
    assert(!locked);
    if(check_published) assert((mesa_prime_state>>32)==observed_generation);
    if(mutate_policy) {mesa_prime_sel=MESA_PRIME_LLVM;++mesa_policy_revision;mutate_policy=0;}
}
void mesa_host_task(void *a) { (void)a; }
struct task { int stub; };
struct task *task_create_ex(const char *n,void(*fn)(void*),void *a,int p,int c,unsigned s) {
    (void)n;(void)fn;(void)a;(void)p;(void)c;(void)s;
    static struct task t;
    assert(!locked);task_starts++;
    return &t;
}
static bool mesa_ready(void) { return mesa_host_pid && mesa_boot_done; }
static uint64_t sys_monotonic_ns(void) { return fake_now; }
static void scheduler_sleep_ms(uint64_t ms) {
    assert(!locked); (void)ms; ++sleeps; fake_now+=1000000000ULL;
    if (mesa_host_starting && spawn_behavior==1) {
        mesa_host_starting=0;mesa_host_pid=123;mesa_boot_done=true;
    } else if (mesa_host_starting && spawn_behavior==2) {
        mesa_host_starting=0;mesa_host_pid=0;mesa_failed_v=true;
    }
}
static void mesa_host_kill(uint64_t serial) {
    assert(!locked && serial==mesa_host_serial);++kills;
    mesa_host_pid=0;mesa_boot_done=false;mesa_host_starting=0;mesa_failed_v=false;
}
'''
for sig in ('static uint64_t mesa_prime_snapshot(void)', 'static int mesa_prime_snapshot_card(',
            'static uint32_t mesa_prime_snapshot_gen(', 'static uint64_t mesa_prime_publish_locked(',
            'static int mesa_prime_note_exit_locked(',
            'static int mesa_start_async_impl(', 'static int mesa_ensure_prime(',
            'int mesa_prime_count(', 'int mesa_prime_set(', 'void mesa_prime_refresh(',
            'int mesa_prime_route(', 'int mesa_start(void)'):
    body+='\n'+fn(sig)
body+=r'''
static void idle(void) { mesa_host_pid=mesa_host_starting=mesa_host_retiring=mesa_failed_v=mesa_boot_done=0; }
int main(void) {
    uint32_t g=99;
    assert(mesa_prime_route(&g)==-1 && g==0);
    devices[0].flags=devices[1].flags=devices[2].flags=GPU_DEV_FLAG_BOUND|GPU_DEV_FLAG_MODESET;
    strcpy(devices[0].driver,"simpledrm"); strcpy(devices[1].driver,"virtio_gpu"); strcpy(devices[2].driver,"amdgpu");
    strcpy(devices[1].render,"renderD129");strcpy(devices[2].render,"renderD130");
    observed_generation=0;check_published=1;
    assert(mesa_ensure_prime()==2 && mesa_prime_route(&g)==1 && g==1);
    observed_generation=g;
    assert(mesa_ensure_prime()==2 && mesa_prime_route(&g)==1 && g==1); /* no transient LLVM or generation */
    check_published=0;
    mesa_rejected_card=2; ++mesa_policy_revision;
    assert(mesa_ensure_prime()==3 && mesa_prime_route(&g)==2 && g==2);
    mesa_prime_sel=1;++mesa_policy_revision;
    assert(mesa_ensure_prime()==0 && mesa_prime_route(&g)==-1 && g==3); /* explicit rejection never selects another card */
    assert(mesa_prime_set(1)==GPU_OK && mesa_prime_route(&g)==1 && g==4); /* explicit retry clears rejection */
    mesa_prime_refresh();
    assert(mesa_prime_route(&g)==1 && g==5); /* same index reprobe invalidates host */
    mutate_policy=1;
    assert(mesa_ensure_prime()==0 && mesa_prime_route(&g)==-1 && g==6); /* stale resolution discarded */
    assert(mesa_prime_set(1)==GPU_OK);
    assert(mesa_prime_route(&g)==1);
    assert(!mesa_prime_note_exit_locked(2,g,mesa_policy_revision-1,false)); /* stale policy doesn't reject */
    assert(mesa_prime_note_exit_locked(2,g,mesa_policy_revision,false)==1);
    assert(mesa_prime_note_exit_locked(2,g,mesa_policy_revision,false)==2);
    assert(mesa_rejected_card==2 && mesa_prime_route(&g)==-1);
    assert(mesa_prime_set(1)==GPU_OK && mesa_prime_route(&g)==1);
    uint64_t serial=0;
    assert(mesa_start_async_impl(false,&serial)==GPU_OK && serial>0 && mesa_host_card==2 && mesa_host_starting);
    assert(!strcmp(mesa_host_drm_node,"renderD129")&&!strcmp(mesa_host_driver,"virtio_gpu"));
    assert(mesa_prime_set(0)==GPU_OK && mesa_prime_route(&g)==-1);
    assert(mesa_host_card==2 && !strcmp(mesa_host_drm_node,"renderD129")); /* immutable reserved launch */
    idle();
    spawn_behavior=1;
    assert(mesa_start_async_impl(false,&serial)==GPU_OK && mesa_host_pid==0);
    int launches=task_starts;
    assert(mesa_start()==GPU_OK && task_starts==launches); /* join PID-less boot */
    idle();
    assert(mesa_start_async_impl(false,&serial)==GPU_OK);
    assert(mesa_prime_set(1)==GPU_OK);
    launches=task_starts;
    assert(mesa_start()==GPU_OK && task_starts==launches+1 && kills==1 && mesa_host_card==2); /* stale launch retired, fresh hardware host */
    idle();
    mesa_host_retiring=true;
    assert(mesa_start_async_impl(false,&serial)==GPU_ERR_BUSY);
    idle();spawn_behavior=2;
    assert(mesa_start_async_impl(false,&serial)==GPU_OK);
    launches=task_starts;
    assert(mesa_start()==GPU_ERR_NO_TRANSLATOR && task_starts==launches); /* joined failed boot, no retry loop */
    puts("MESA_PRIME_HOST PASS");
}
'''
with tempfile.TemporaryDirectory() as td:
    c=Path(td)/'prime.c'; exe=c.with_suffix('')
    c.write_text(body)
    subprocess.run(['cc','-std=gnu11','-Wall','-Wextra','-Werror','-I',str(ROOT/'src'),str(c),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
