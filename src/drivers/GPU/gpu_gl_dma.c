/* SPDX-License-Identifier: MIT */
#include "drivers/GPU/gpu_gl_dma.h"
#include "drivers/GPU/gpu_dmaview.h"
#include "drivers/GPU/gpu_core.h"
#include "drivers/GPU/mesa.h"
#include "components/RMI/rmi.h"
#include <stdint.h>
#include <string.h>

#define SLOTS 4
#define MAX_SIZE (64ULL*1024*1024)
#define TOTAL_MAX (128ULL*1024*1024)
#define DC_TIMEOUT 5000
#define ARGB8888 0x34325241u
#define GBM_FLAGS 0x15u /* SCANOUT | RENDERING | LINEAR */
#define EGL_NATIVE_PIXMAP_KHR 0x30B0u
#define EGL_IMAGE_PRESERVED_KHR 0x30D2u
#define EGL_NONE 0x3038u
#define GL_RENDERBUFFER 0x8D41u
#define GL_RENDERBUFFER_BINDING 0x8CA7u
#define GL_FRAMEBUFFER 0x8D40u
#define GL_READ_FRAMEBUFFER 0x8CA8u
#define GL_DRAW_FRAMEBUFFER 0x8CA9u
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAAu
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6u
#define GL_COLOR_ATTACHMENT0 0x8CE0u
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5u
#define GL_SCISSOR_TEST 0x0C11u
#define GL_FRAMEBUFFER_SRGB 0x8DB9u
#define GL_COLOR_WRITEMASK 0x0C23u
#define GL_COLOR 0x1800u
#define GL_DRAW_BUFFER0 0x8825u
#define GL_COLOR_BUFFER_BIT 0x4000u
#define GL_NEAREST 0x2600u

struct owned {
    int owner;
    int64_t session,token,view;
    uint32_t epoch,width,height,pitch,fbo,rb;
    uint64_t size,dpy,bo,image;
};
/* Private GL lease gate serializes all access. No names/pointers exported.
 * Never reuse tokens even after lease teardown. */
static struct owned objects[SLOTS];
static int64_t serial;
struct gl_state {uint32_t read,draw,rb;uint8_t mask[4];bool scissor,srgb;};
static int rmi_gpuerr(int r){switch(r){case GPU_OK:return RMI_OK;case GPU_ERR_BUSY:return RMI_ERR_BUSY;case GPU_ERR_NOMEM:return RMI_ERR_NOMEM;case GPU_ERR_PARAM:return RMI_ERR_INVAL;case GPU_ERR_TIMEOUT:return RMI_ERR_TIMEOUT;case GPU_ERR_STATE:return RMI_ERR_NOENT;case GPU_ERR_UNSUPPORTED:return RMI_ERR_NOIMPL;default:return RMI_ERR_IO;}}
static int run(struct mesa_dc *d,uint64_t *rets,int n,void *out,uint32_t size,bool *uncertain){
    if(!d)return RMI_ERR_NOMEM;
    int r=mesa_dc_run(d,rets,n,out,size,DC_TIMEOUT);mesa_dc_free(d);
    if(r){*uncertain=true;return rmi_gpuerr(r);}return RMI_OK;
}
static int call(const char *name,int argc,const uint64_t *args,uint64_t *ret,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    if(mesa_dc_call(d,name,(uint8_t)argc,args,0,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    return run(d,ret,ret?1:0,NULL,0,uncertain);
}
static int gl_error(bool *uncertain){uint64_t e=0;int r=call("glGetError",0,NULL,&e,uncertain);return r?r:(uint32_t)e?RMI_ERR_IO:RMI_OK;}
static int glcall(const char *name,int argc,const uint64_t *args,bool *uncertain){int r=call(name,argc,args,NULL,uncertain);return r?r:gl_error(uncertain);}
static int gl_out(const char *name,uint64_t arg,void *out,uint32_t bytes,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t o=mesa_dc_out(d,bytes);
    if(mesa_dc_call(d,name,2,(uint64_t[]){arg,o},2,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    int r=run(d,NULL,0,out,bytes,uncertain);return r?r:gl_error(uncertain);
}
static int gl_input(const char *name,uint64_t arg,const void *data,uint32_t bytes,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    uint32_t o=mesa_dc_in(d,data,bytes);
    if(mesa_dc_call(d,name,2,(uint64_t[]){arg,o},2,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    int r=run(d,NULL,0,NULL,0,uncertain);return r?r:gl_error(uncertain);
}
static int save_state(struct gl_state *s,bool *uncertain){
    int r=gl_error(uncertain);if(r)return r;
    if((r=gl_out("glGetIntegerv",GL_READ_FRAMEBUFFER_BINDING,&s->read,4,uncertain))||
       (r=gl_out("glGetIntegerv",GL_DRAW_FRAMEBUFFER_BINDING,&s->draw,4,uncertain))||
       (r=gl_out("glGetIntegerv",GL_RENDERBUFFER_BINDING,&s->rb,4,uncertain))||
       (r=gl_out("glGetBooleanv",GL_COLOR_WRITEMASK,s->mask,4,uncertain)))return r;
    uint64_t enabled=0;r=call("glIsEnabled",1,(uint64_t[]){GL_SCISSOR_TEST},&enabled,uncertain);if(r)return r;
    r=gl_error(uncertain);if(r)return r;s->scissor=(enabled&0xff)!=0;
    r=call("glIsEnabled",1,(uint64_t[]){GL_FRAMEBUFFER_SRGB},&enabled,uncertain);if(r)return r;
    r=gl_error(uncertain);if(!r)s->srgb=(enabled&0xff)!=0;return r;
}
static int restore_state(const struct gl_state *s,bool *uncertain){
    int r=glcall("glBindFramebuffer",2,(uint64_t[]){GL_READ_FRAMEBUFFER,s->read},uncertain);if(r)return r;
    if((r=glcall("glBindFramebuffer",2,(uint64_t[]){GL_DRAW_FRAMEBUFFER,s->draw},uncertain))||
       (r=glcall("glBindRenderbuffer",2,(uint64_t[]){GL_RENDERBUFFER,s->rb},uncertain))||
       (r=glcall("glColorMask",4,(uint64_t[]){s->mask[0],s->mask[1],s->mask[2],s->mask[3]},uncertain))||
       (r=glcall(s->scissor?"glEnable":"glDisable",1,(uint64_t[]){GL_SCISSOR_TEST},uncertain))||
       (r=glcall(s->srgb?"glEnable":"glDisable",1,(uint64_t[]){GL_FRAMEBUFFER_SRGB},uncertain)))return r;
    return RMI_OK;
}
static int neutral_state(bool *uncertain){int r=glcall("glDisable",1,(uint64_t[]){GL_SCISSOR_TEST},uncertain);if(r)return r;r=glcall("glDisable",1,(uint64_t[]){GL_FRAMEBUFFER_SRGB},uncertain);if(r)return r;return glcall("glColorMask",4,(uint64_t[]){1,1,1,1},uncertain);}
static int bo_value(const char *n,uint64_t bo,uint64_t *value,bool *uncertain){return call(n,1,(uint64_t[]){bo},value,uncertain);}
static int make_bo(const struct gpu_gl_dma_session_view *v,struct owned *o,bool *uncertain){
    int r=call("gbm_bo_create",5,(uint64_t[]){v->gbm,v->width,v->height,ARGB8888,GBM_FLAGS},&o->bo,uncertain);
    if(r)return r;
    if(!o->bo)return RMI_ERR_NOIMPL;
    uint64_t stride=0,planes=0,modifier=UINT64_MAX,offset=1,format=0,w=0,h=0;
    if((r=bo_value("gbm_bo_get_stride",o->bo,&stride,uncertain))||
       (r=bo_value("gbm_bo_get_plane_count",o->bo,&planes,uncertain))||
       (r=bo_value("gbm_bo_get_modifier",o->bo,&modifier,uncertain))||
       (r=bo_value("gbm_bo_get_format",o->bo,&format,uncertain))||
       (r=bo_value("gbm_bo_get_width",o->bo,&w,uncertain))||
       (r=bo_value("gbm_bo_get_height",o->bo,&h,uncertain)))return r;
    r=call("gbm_bo_get_offset",2,(uint64_t[]){o->bo,0},&offset,uncertain);if(r)return r;
    /* Refuse padding as well as compressed/tiled layouts. That makes every
     * exposed byte a pixel written by full-frame clear, no uninitialized
     * inter-row or tail storage is admitted to the owner. */
    if((uint32_t)stride!=v->width*4u||(uint32_t)planes!=1||modifier!=0||(uint32_t)offset!=0||(uint32_t)format!=ARGB8888||(uint32_t)w!=v->width||(uint32_t)h!=v->height)return RMI_ERR_NOIMPL;
    o->pitch=(uint32_t)stride;o->size=(uint64_t)o->pitch*v->height;
    if(!o->size||o->size>MAX_SIZE||(o->size&4095))return RMI_ERR_NOIMPL;
    return RMI_OK;
}
static int make_image(const struct gpu_gl_dma_session_view *v,struct owned *o,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    int32_t attrs[]={EGL_IMAGE_PRESERVED_KHR,1,EGL_NONE};uint32_t a=mesa_dc_in(d,attrs,sizeof(attrs));
    if(mesa_dc_call(d,"eglCreateImageKHR",5,(uint64_t[]){v->dpy,0,EGL_NATIVE_PIXMAP_KHR,o->bo,a},1u<<4,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    int r=run(d,&o->image,1,NULL,0,uncertain);return r?r:o->image?RMI_OK:RMI_ERR_NOIMPL;
}
static int attach_clear(struct owned *o,bool *uncertain){
    struct gl_state state={0};int r=save_state(&state,uncertain);if(r)return r;
    if((r=gl_out("glGenRenderbuffers",1,&o->rb,4,uncertain))||!o->rb)goto fail;
    if((r=glcall("glBindRenderbuffer",2,(uint64_t[]){GL_RENDERBUFFER,o->rb},uncertain))||
       (r=glcall("glEGLImageTargetRenderbufferStorageOES",2,(uint64_t[]){GL_RENDERBUFFER,o->image},uncertain))||
       (r=gl_out("glGenFramebuffers",1,&o->fbo,4,uncertain))||!o->fbo)goto fail;
    if((r=glcall("glBindFramebuffer",2,(uint64_t[]){GL_FRAMEBUFFER,o->fbo},uncertain))||
       (r=glcall("glFramebufferRenderbuffer",4,(uint64_t[]){GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_RENDERBUFFER,o->rb},uncertain))||
       (r=glcall("glReadBuffer",1,(uint64_t[]){GL_COLOR_ATTACHMENT0},uncertain))||
       (r=glcall("glDrawBuffer",1,(uint64_t[]){GL_COLOR_ATTACHMENT0},uncertain)))goto fail;
    uint64_t status=0;r=call("glCheckFramebufferStatus",1,(uint64_t[]){GL_FRAMEBUFFER},&status,uncertain);
    if(r)goto fail;
    if((uint32_t)status!=GL_FRAMEBUFFER_COMPLETE){r=RMI_ERR_NOIMPL;goto fail;}
    if((r=gl_error(uncertain))||(r=neutral_state(uncertain)))goto fail;
    /* ARGB8888, exact pitch, exact backing length checked before publication;
     * reset all color components and wait for actual GPU completion. */
    float zeros[4]={0};struct mesa_dc *d=mesa_dc_new();if(!d){r=RMI_ERR_NOMEM;goto fail;}
    uint32_t z=mesa_dc_in(d,zeros,sizeof(zeros));
    if(mesa_dc_call(d,"glClearBufferfv",3,(uint64_t[]){GL_COLOR,0,z},4,0)<0){mesa_dc_free(d);r=RMI_ERR_NOMEM;goto fail;}
    r=run(d,NULL,0,NULL,0,uncertain);if(r)goto fail;
    if((r=gl_error(uncertain))||(r=glcall("glFinish",0,NULL,uncertain)))goto fail;
fail:
    if(!r&&(!o->rb||!o->fbo))r=RMI_ERR_NOIMPL;
    if(!*uncertain){int rr=restore_state(&state,uncertain);if(rr){*uncertain=true;if(!r)r=rr;}}
    return r;
}
static int export_view(const struct gpu_gl_dma_session_view *v,struct owned *o,bool *uncertain){
    uint64_t ret=UINT64_MAX;int r=bo_value("gbm_bo_get_fd",o->bo,&ret,uncertain);if(r)return r;
    int fd=(int32_t)ret;if(fd<0)return RMI_ERR_NOIMPL;
    uint64_t size=0;r=call("lseek",3,(uint64_t[]){(uint64_t)fd,0,2},&size,uncertain);
    if(!r){if(size!=o->size)r=RMI_ERR_NOIMPL;else r=gpu_dmaview_from_host(v->owner,fd,v->epoch,size,&o->view);}
    if(!*uncertain){ret=UINT64_MAX;int rr=call("close",1,(uint64_t[]){(uint64_t)fd},&ret,uncertain);if(rr||(int32_t)ret){*uncertain=true;if(!r)r=rr?rr:RMI_ERR_IO;}}
    if(!r&&o->view<=0)r=RMI_ERR_PROTO;
    return r;
}
static bool destroy(struct owned *o,bool host){
    bool uncertain=false,ok=true;
    if(o->view){int r=gpu_dmaview_revoke(o->owner,o->view);if(r!=RMI_OK&&r!=RMI_ERR_NOENT){gpu_dmaview_revoke_deferred(o->owner,o->view);ok=false;}}
    if(host&&ok){
        if(o->fbo&&gl_input("glDeleteFramebuffers",1,&o->fbo,4,&uncertain))ok=false;
        if(ok&&o->rb&&gl_input("glDeleteRenderbuffers",1,&o->rb,4,&uncertain))ok=false;
        if(ok&&o->image){uint64_t r=0;if(call("eglDestroyImageKHR",2,(uint64_t[]){o->dpy,o->image},&r,&uncertain)||!(uint32_t)r)ok=false;}
        if(ok&&o->bo&&call("gbm_bo_destroy",1,&o->bo,NULL,&uncertain))ok=false;
    }
    memset(o,0,sizeof(*o));return ok&&!uncertain;
}
int gpu_gl_dma_acquire(int owner,int64_t session,int64_t *object,int64_t *view,uint32_t *pitch,uint64_t *size){
    if(owner<=0||session<=0||!object||!view||!pitch||!size)return RMI_ERR_INVAL;
    *object=*view=0;*pitch=0;*size=0;struct gpu_gl_dma_session_view v;int rr=gpu_gl_dma_session_enter(owner,session,true,&v);if(rr)return rmi_gpuerr(rr);
    int r=RMI_ERR_BUSY,slot=-1;uint64_t total=0;bool uncertain=false;
    for(int i=0;i<SLOTS;++i){if(!objects[i].token){if(slot<0)slot=i;}else total+=objects[i].size;}
    if(!v.gbm||!v.dpy||!v.target_fbo||!v.width||!v.height||v.width>4096||v.height>4096){r=RMI_ERR_NOIMPL;goto done;}
    uint64_t bytes=(uint64_t)v.width*v.height*4u;
    if(bytes>MAX_SIZE||(bytes&4095)){r=RMI_ERR_NOIMPL;goto done;}
    if(slot<0||serial==INT64_MAX||total>TOTAL_MAX||bytes>TOTAL_MAX-total)goto done;
    struct owned o={.owner=owner,.session=session,.epoch=v.epoch,.width=v.width,.height=v.height,.dpy=v.dpy};
    if((r=make_bo(&v,&o,&uncertain))||(r=make_image(&v,&o,&uncertain)))goto fail;
    if((r=attach_clear(&o,&uncertain))){if(r==RMI_ERR_IO&&!uncertain)r=RMI_ERR_NOIMPL;goto fail;}
    if((r=export_view(&v,&o,&uncertain)))goto fail;
    o.token=++serial;objects[slot]=o;*object=o.token;*view=o.view;*pitch=o.pitch;*size=o.size;r=RMI_OK;goto done;
fail:
    if(!destroy(&o,!uncertain))uncertain=true;
    if(uncertain)gpu_gl_dma_session_poison();
done:gpu_gl_dma_session_leave();return r;
}
static struct owned *lookup(int owner,int64_t session,int64_t token){for(int i=0;i<SLOTS;++i)if(objects[i].owner==owner&&objects[i].session==session&&objects[i].token==token)return &objects[i];return NULL;}
int gpu_gl_dma_copy(int owner,int64_t session,int64_t token,bool flip_y){
    if(owner<=0||session<=0||token<=0)return RMI_ERR_INVAL;
    struct gpu_gl_dma_session_view v;int rr=gpu_gl_dma_session_enter(owner,session,true,&v);if(rr)return rmi_gpuerr(rr);
    int r=RMI_ERR_NOENT;struct owned *o=lookup(owner,session,token);
    if(!o||o->epoch!=v.epoch||o->width!=v.width||o->height!=v.height||!v.target_fbo||o->fbo==v.target_fbo)goto done;
    r=gpu_dmaview_gpu_enter(owner,o->view);if(r)goto done;
    struct gl_state state={0};bool uncertain=false,state_saved=false;
    if((r=save_state(&state,&uncertain)))goto finish;
    state_saved=true;
    if((r=glcall("glBindFramebuffer",2,(uint64_t[]){GL_READ_FRAMEBUFFER,o->fbo},&uncertain))||
       (r=glcall("glBindFramebuffer",2,(uint64_t[]){GL_DRAW_FRAMEBUFFER,v.target_fbo},&uncertain)))goto finish;
    uint32_t draw=0;r=gl_out("glGetIntegerv",GL_DRAW_BUFFER0,&draw,4,&uncertain);if(r)goto finish;
    if(draw!=GL_COLOR_ATTACHMENT0){r=RMI_ERR_INVAL;goto finish;}
    if((r=neutral_state(&uncertain)))goto finish;
    r=glcall("glBlitFramebuffer",10,(uint64_t[]){0,flip_y?v.height:0,v.width,flip_y?0:v.height,0,0,v.width,v.height,GL_COLOR_BUFFER_BIT,GL_NEAREST},&uncertain);
    /* A reported GL error does not prove a fence-complete transfer. Retire on
     * any failure after issuing the copy rather than expose the source early. */
    if(r){uncertain=true;goto finish;}
    r=glcall("glFinish",0,NULL,&uncertain);if(r)uncertain=true;
finish:
    if(state_saved&&!uncertain){int cr=restore_state(&state,&uncertain);if(cr){uncertain=true;if(!r)r=cr;}}
    if(uncertain){gpu_dmaview_revoke_deferred(owner,o->view);gpu_gl_dma_session_poison();}
    gpu_dmaview_gpu_leave(owner,o->view);
done:gpu_gl_dma_session_leave();return r;
}
int gpu_gl_dma_release(int owner,int64_t session,int64_t token){
    if(owner<=0||session<=0||token<=0)return RMI_ERR_INVAL;
    struct gpu_gl_dma_session_view v;int rr=gpu_gl_dma_session_enter(owner,session,false,&v);if(rr)return rmi_gpuerr(rr);
    int r=RMI_ERR_NOENT;struct owned *o=lookup(owner,session,token);
    if(o){r=gpu_dmaview_revoke(owner,o->view);if(r!=RMI_ERR_BUSY){
        if(r!=RMI_OK&&r!=RMI_ERR_NOENT)gpu_gl_dma_session_poison();
        else{o->view=0;if(!destroy(o,true)){gpu_gl_dma_session_poison();r=RMI_ERR_IO;}else r=RMI_OK;}
    }}
    gpu_gl_dma_session_leave();return r;
}
bool gpu_gl_dmabufs_drop(int owner,int64_t session,bool host_alive){
    bool ok=true;for(int i=0;i<SLOTS;++i){struct owned *o=&objects[i];if(o->owner==owner&&o->session==session&&o->token&&!destroy(o,host_alive&&ok))ok=false;}return ok;
}
