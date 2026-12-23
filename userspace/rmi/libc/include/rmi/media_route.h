// SPDX-License-Identifier: MIT
#ifndef LUOS_RMI_MEDIA_ROUTE_H
#define LUOS_RMI_MEDIA_ROUTE_H
#include "rmi.h"

/* Read-only hint; no probing or PRIME changes. Reopen GPU resources on their
 * owner thread if the target or selection generation changes. Successful
 * query alone does not establish that the real GL/Vulkan backend can open. */
typedef struct rmi_render_route {
    int device, monitor;
    uint32_t generation;
} rmi_render_route_t;

static inline rmi_value_t rmi_media_int(int64_t v) {
    rmi_value_t r={0};r.type=RMI_INT;r.u.i=v;return r;
}
static inline int rmi_render_route_query(rmi_space_t gpu,int preferred_monitor,rmi_render_route_t *out) {
    if(!gpu||!out||preferred_monitor< -1)return RMI_ERR_INVAL;
    rmi_value_t a=rmi_media_int(preferred_monitor),v[3]={{0}};int n=0;
    int r=rmi_call(gpu,"render_target",&a,1,v,3,&n);
    if(r)return r;
    if(n!=3||v[0].type!=RMI_INT||v[1].type!=RMI_INT||v[2].type!=RMI_INT||
       v[0].u.i< -1||v[0].u.i>2147483647||v[1].u.i< -1||v[1].u.i>2147483647||
       ((v[0].u.i==-1)!=(v[1].u.i==-1))||v[2].u.i<0||v[2].u.i>UINT32_MAX)return RMI_ERR_PROTO;
    out->device=(int)v[0].u.i;out->monitor=(int)v[1].u.i;out->generation=(uint32_t)v[2].u.i;
    return RMI_OK;
}

/* S16_LE interleaved PCM; a sink belongs to one audio thread. The kernel
 * pins the resolved default device to the process-owned token; a route
 * change cannot make an old token write into the new default device.
 * Supply frame-aligned chunks of at most 64 KiB. A zero-byte write due
 * to backpressure is success; keep any unwritten bytes for the next call. */
typedef struct rmi_pcm_sink {
    rmi_space_t audio;
    unsigned rate, channels;
    int device;
    int64_t token;
} rmi_pcm_sink_t;

static inline void rmi_pcm_sink_init(rmi_pcm_sink_t *s,rmi_space_t audio,unsigned rate,unsigned channels) {
    if(!s)return;
    s->audio=audio;s->rate=rate;s->channels=channels;s->device=-1;s->token=0;
}
static inline int rmi_pcm_sink_release(rmi_pcm_sink_t *s) {
    if(!s||!s->token)return RMI_OK;
    rmi_value_t a=rmi_media_int(s->token),v={0};int n=0;
    int r=rmi_call(s->audio,"pcm_close",&a,1,&v,1,&n);
    if(r==RMI_ERR_ACCESS||r==RMI_ERR_NOENT){s->token=0;s->device=-1;return RMI_OK;}
    if(r)return r;
    if(n!=1||v.type!=RMI_INT||v.u.i!=0)return RMI_ERR_PROTO;
    s->token=0;s->device=-1;return RMI_OK;
}
static inline void rmi_pcm_sink_close(rmi_pcm_sink_t *s) { (void)rmi_pcm_sink_release(s); }
static inline int rmi_pcm_sink_open(rmi_pcm_sink_t *s) {
    rmi_value_t a[]={rmi_media_int(-1),rmi_media_int(s->rate),rmi_media_int(s->channels)},v[2]={{0}};int n=0;
    int r=rmi_call(s->audio,"pcm_open",a,3,v,2,&n);
    if(r)return r;
    if(n!=2||v[0].type!=RMI_INT||v[0].u.i<=0||v[1].type!=RMI_INT||v[1].u.i<0||v[1].u.i>2147483647)return RMI_ERR_PROTO;
    s->token=v[0].u.i;s->device=(int)v[1].u.i;return RMI_OK;
}
static inline int rmi_pcm_sink_write(rmi_pcm_sink_t *s,const void *data,uint32_t bytes,uint32_t *written) {
    if(written)*written=0;
    if(!s||!s->audio||!written||s->rate<4000||s->rate>192000||s->channels<1||s->channels>8||
       !data||!bytes||bytes>65536||bytes%(s->channels*2u))return RMI_ERR_INVAL;
    for(int attempt=0;attempt<2;attempt++) {
        if(!s->token){int r=rmi_pcm_sink_open(s);if(r)return r;}
        rmi_value_t a[2]={rmi_media_int(s->token),{0}},v={0};int n=0;
        a[1].type=RMI_BYTES;a[1].u.b.data=(const uint8_t*)data;a[1].u.b.len=bytes;
        int r=rmi_call(s->audio,"pcm_write",a,2,&v,1,&n);
        if(r==RMI_ERR_AGAIN||r==RMI_ERR_ACCESS){r=rmi_pcm_sink_release(s);if(r)return r;continue;}
        if(r==RMI_ERR_IO){(void)rmi_pcm_sink_release(s);return r;}
        if(r)return r;
        if(n!=1||v.type!=RMI_INT||v.u.i<0||v.u.i>bytes||v.u.i%(s->channels*2u))return RMI_ERR_PROTO;
        *written=(uint32_t)v.u.i;return RMI_OK;
    }
    return RMI_ERR_AGAIN;
}
#endif
