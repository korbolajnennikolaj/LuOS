/* SPDX-License-Identifier: MIT
 * Use the real RMI adapters; no host test executes kernel syscalls. */
#include "../../src/components/RMI/spaces/rmi_space_gpu.c"
#include <assert.h>
static struct process client={.pid=17};
static int opened,frames,closed;
struct process *rmi_caller(void) { return &client; }
void rmi_value_clear(rmi_value_t *v) { memset(v,0,sizeof(*v)); }
int gpu_scanout_open(int owner,int dev,int mon,int64_t *h,int *mode,int *w,int *height) {
    assert(owner==17 && dev==1 && mon==2); ++opened;*h=51;*mode=1;*w=800;*height=600;return 0;
}
int gpu_scanout_frame(int owner,int64_t h,uint32_t rgb,const void *p,uint32_t bytes) {
    assert(rgb==123 && p && bytes==24); if(owner!=17 || h!=51) return GPU_ERR_STATE;
    ++frames;return 0;
}
int gpu_scanout_close(int owner,int64_t h) {if(owner!=17 || h!=51) return GPU_ERR_STATE; ++closed;return 0;}
static rmi_value_t val(int64_t n) {return (rmi_value_t){.type=RMI_INT,.u.i=n};}
int main(void) {
    rmi_value_t a[]={val(1),val(1),val(2),val(1)},r[4]={0};
    assert(scanout_open(0,a,4,r,1)==RMI_ERR_TOOBIG);
    a[3]=val(0);assert(scanout_open(0,a,4,r,4)==RMI_ERR_INVAL);
    a[3]=val(1);a[1]=val(1LL<<32);assert(scanout_open(0,a,4,r,4)==RMI_ERR_INVAL);
    a[1]=val(1);a[1].type=RMI_FLOAT;assert(scanout_open(0,a,4,r,4)==RMI_ERR_INVAL);
    assert(!opened);a[1]=val(1);assert(scanout_open(0,a,4,r,4)==4 && r[0].u.i==51 && r[2].u.i==800);
    uint8_t v[24]={0};a[0]=val(51);a[1]=val(123);a[2]=(rmi_value_t){.type=RMI_BYTES,.u.b={.data=v,.len=24}};
    assert(scanout_frame(0,a,3,r,0)==RMI_ERR_TOOBIG);
    client.pid=18;assert(scanout_frame(0,a,3,r,1)==RMI_ERR_NOENT && !frames);
    client.pid=17;assert(scanout_frame(0,a,3,r,1)==1 && frames==1);
    a[0]=val(52);assert(scanout_close(0,a,1,r,1)==RMI_ERR_NOENT && !closed);
    a[0]=val(51);assert(scanout_close(0,a,1,r,1)==1 && closed==1);
    puts("scanout RMI wire: PASS"); return 0;
}
