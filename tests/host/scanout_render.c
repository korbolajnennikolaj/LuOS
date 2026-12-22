/* SPDX-License-Identifier: MIT
 * Production frame encoder and lease ownership, with a recording GPU.
 * This is a command/order test, not a graphics driver or visual test. */
#include "../../src/drivers/GPU/gpu_demo_gl.c"
#include <assert.h>

static int draws, blits, finishes, completed, flips, fail, drops, upload_bytes;
static const unsigned char vertices[24]={0};
int gpu_cmd_begin(int cl) {assert(cl==8); return 0;}
int gpu_cmd_abort(int cl) {(void)cl;return 0;}
int gpu_cmd_gl(int cl,uint16_t op,uint8_t argc,const uint64_t *a,const void *p,uint16_t n,uint16_t cap) {
    (void)cap; assert(cl==8);
    switch (op) {
    case GPU_CMD_GL_BIND_FRAMEBUFFER: case GPU_CMD_GL_CLEAR: case GPU_CMD_GL_CLEAR_COLOR:
    case GPU_CMD_GL_GET_ERROR: break;
    case GPU_CMD_GL_BUFFER_DATA:assert(argc==4 && a[1]==24 && p==vertices && n==24);upload_bytes+=n;break;
    case GPU_CMD_GL_DRAW_ARRAYS:assert(argc==3 && a[0]==GL_TRIANGLES && a[2]==3);draws++;break;
    case GPU_CMD_GL_BLIT_FRAMEBUFFER:assert(draws && n==32);blits++;break;
    case GPU_CMD_GL_FINISH:assert(draws);finishes++;break;
    default:assert(!"unexpected GPU opcode (no CPU readback)");return -1;
    }
    return 0;
}
int gpu_flush(int cl,uint32_t ms) {assert(cl==8 && ms);if(fail) return GPU_ERR_TIMEOUT;completed=finishes;return 0;}
int gpu_result(int cl,uint16_t idx,void *out,uint16_t cap,uint16_t *n) {
    assert(cl==8 && idx==0 && cap>=4); memset(out,0,4);*n=4;return 0;
}
uint32_t mesa_epoch_get(void) {return 1;}
bool mesa_ready(void) {return true;}
int gpu_present_lease_alive(gpu_present *p) {(void)p;return 1;}
int gpu_present_zc_show(gpu_present *p,int slot) {assert(p==&lease.pt && slot==lease.z.cur && completed==flips+1);++flips;return 0;}
int gpu_present_lease_close(gpu_present *p) {(void)p;++drops;return 0;}
void mesa_unpin_host(void) {}
void mesa_retire_pinned_host(void) {}
int gpu_client_close(int cl) {assert(cl==8);return 0;}
struct mesa_dc *mesa_dc_new(void) {return NULL;}
uint32_t mesa_dc_in(struct mesa_dc *d,const void *p,uint32_t n) {(void)d;(void)p;(void)n;return 0;}
void mesa_dc_free(struct mesa_dc *d) {(void)d;}
int mesa_dc_call(struct mesa_dc *d,const char *s,uint8_t c,const uint64_t *a,uint32_t p,uint32_t r) {
    (void)d;(void)s;(void)c;(void)a;(void)p;(void)r;return -1;
}
int mesa_dc_run(struct mesa_dc *d,uint64_t *r,int n,void *o,uint32_t l,uint32_t ms) {
    (void)d;(void)r;(void)n;(void)o;(void)l;(void)ms;return -1;
}
void scheduler_sleep_ms(uint64_t ms) {(void)ms;}
int main(void) {
    lease.pid=41;lease.h=57;lease.g.cl=8;lease.g.epoch=1;lease.pt.lease_card=&lease;
    lease.z.n=3;lease.z.slot[0]=0;lease.z.slot[1]=1;lease.z.slot[2]=2;
    lease.z.w=800;lease.z.h=600;
    assert(gpu_scanout_frame(42,57,0,vertices,24)==GPU_ERR_STATE);
    assert(gpu_scanout_frame(41,58,0,vertices,24)==GPU_ERR_STATE);
    assert(gpu_scanout_frame(41,57,0,vertices,23)==GPU_ERR_PARAM);
    assert(gpu_scanout_frame(41,57,0,vertices,12288+24)==GPU_ERR_PARAM);
    assert(gpu_scanout_frame(41,57,0,NULL,24)==GPU_ERR_PARAM && !flips && !draws);
    assert(!gpu_scanout_frame(41,57,0,vertices,24) && flips==1 && blits==0);
    lease.z.copy=true;
    assert(!gpu_scanout_frame(41,57,0,vertices,24) && flips==2 && blits==1 && upload_bytes==48);
    fail=1;assert(gpu_scanout_frame(41,57,0,vertices,24)==GPU_ERR_DRM && flips==2 && drops==1);
    assert(gpu_scanout_frame(41,57,0,vertices,24)==GPU_ERR_STATE);
    puts("scanout render/ownership: PASS");return 0;
}
