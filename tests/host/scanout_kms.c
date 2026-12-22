/* SPDX-License-Identifier: MIT
 * Exercise the production KMS lease code against a scripted DRM file. */
#include "../../src/drivers/GPU/gpu_core.c"
#include <assert.h>

static int flip_count, poll_count, polls_before_event, closefb_count, close_count, sets, no_master, cloned;
static uint32_t front = 25, pending;
static uint64_t cookie;
static int wanted_poll_rc = 1;
static int token;
int lkpi_gpu_open_dev(unsigned int devt, unsigned int flags, void **file) {
    assert(devt == 12 && (flags & 04000)); *file=&token; return 0;
}
void lkpi_gpu_close_dev(void *f) { assert(f==&token); close_count++; }
void scheduler_sleep_ms(uint64_t ms) { assert(ms==1); }
int lkpi_gpu_flip_poll(void *f, unsigned int crtc, unsigned long long c) {
    assert(f==&token && crtc==19 && c==cookie);
    if (++poll_count <= polls_before_event || !wanted_poll_rc) return 0;
    if (wanted_poll_rc<0) return -1;
    front=pending; pending=0; return 1;
}
long lkpi_gpu_ioctl(void *f,unsigned int cmd,void *arg) {
    assert(f==&token);
    if (cmd==GPU_DRM_IO(0x1e)) return no_master ? -16 : 0;
    if (cmd==GPU_DRM_IOWR(0xa0,gpu_drm_card_res_uapi)) {
        gpu_drm_card_res_uapi *r=arg;
        uint32_t *ids=(void*)(uintptr_t)r->connector_id_ptr;
        ids[0]=10; ids[1]=11; r->count_connectors=2; return 0;
    }
    if (cmd==GPU_DRM_IOC_GETCONNECTOR) {
        gpu_drm_get_connector_uapi *c=arg; c->connection=GPU_DRM_CONN_CONNECTED;
        c->encoder_id=c->connector_id==10 ? 2 : (cloned ? 3 : 0); return 0;
    }
    if (cmd==GPU_DRM_IOC_GETENCODER) { ((gpu_drm_get_encoder_uapi*)arg)->crtc_id=19; return 0; }
    if (cmd==GPU_DRM_IOC_GETCRTC) {
        gpu_drm_crtc_uapi *c=arg; c->mode_valid=1; c->fb_id=front;
        c->mode.hdisplay=800; c->mode.vdisplay=600; return 0;
    }
    if (cmd==GPU_DRM_IOC_PAGE_FLIP) {
        gpu_drm_page_flip_uapi *q=arg; assert(!pending && q->crtc_id==19 && q->flags==GPU_DRM_PAGE_FLIP_EVENT);
        assert(q->user_data); cookie=q->user_data; pending=q->fb_id; ++flip_count; return 0;
    }
    if (cmd==GPU_DRM_IOC_SETCRTC) {
        gpu_drm_crtc_uapi *c=arg; assert(c->fb_id==25 && c->count_connectors==1);
        sets++; front=25; pending=0; return 0;
    }
    if ((cmd&255)==0xd0) { ++closefb_count; return 0; }
    assert(!"unexpected ioctl (no RMFB, dirtyfb, dumb buffer or forced takeover)"); return -1;
}

int main(void) {
    gpu_present p;
    gpu_device_count=gpu_mon_count=1; gpu_devices[0].valid=1; gpu_devices[0].primary_devt=12;
    gpu_mons[0]=(gpu_monitor){.connected=1,.enabled=1,.crtc_id=19,.fb_id=25,.connector_id=10,.mode_count=1};
    gpu_mons[0].modes[0].hdisplay=800;gpu_mons[0].modes[0].vdisplay=600;
    no_master=1; assert(gpu_present_lease_open(&p,0,0)==GPU_ERR_BUSY && !flip_count);
    no_master=0; cloned=1; assert(gpu_present_lease_open(&p,0,0)==GPU_ERR_BUSY && !flip_count);
    cloned=0; assert(!gpu_present_lease_open(&p,0,0) && !flip_count);
    p.zc_count=2;p.zc_fb[0]=30;p.zc_fb[1]=31;
    polls_before_event=3;assert(!lease_flip(&p,30) && poll_count==4 && p.lease_front==30 && !p.lease_pending);
    assert(!lease_flip(&p,31) && p.lease_front==31);
    assert(!gpu_present_lease_close(&p) && front==25 && closefb_count==2 && !sets);
    assert(!gpu_present_lease_open(&p,0,0));
    p.zc_count=1;p.zc_fb[0]=32; wanted_poll_rc=0;
    assert(lease_flip(&p,32)==GPU_ERR_TIMEOUT && p.lease_pending==32 && p.lease_front==25);
    assert(lease_flip(&p,32)==GPU_ERR_STATE); /* never render another frame on this lease */
    assert(!gpu_present_lease_close(&p) && sets==1 && front==25 && closefb_count==3);
    wanted_poll_rc=1; assert(!gpu_present_lease_open(&p,0,0));
    p.zc_count=1;p.zc_fb[0]=33; assert(!lease_flip(&p,33));
    front=77; assert(!gpu_present_lease_alive(&p));
    assert(gpu_present_lease_close(&p)!=GPU_OK && sets==1 && front==77); /* don't take over a changed head */
    assert(close_count==5);
    puts("scanout KMS: PASS"); return 0;
}
