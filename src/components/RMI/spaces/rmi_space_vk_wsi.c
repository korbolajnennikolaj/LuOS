// SPDX-License-Identifier: MIT
#include "components/RMI/rmi_spaces.h"
#include "drivers/GPU/gpu_core.h"
#include "drivers/GPU/gpu_vk_session.h"
#include "kernel/proc/process.h"
#include <string.h>
static int result(int r){
    switch(r){case GPU_OK:return RMI_OK;case GPU_ERR_PARAM:return RMI_ERR_INVAL;
    case GPU_ERR_BUSY:return RMI_ERR_BUSY;case GPU_ERR_NOMEM:return RMI_ERR_NOMEM;
    case GPU_ERR_OVERFLOW:return RMI_ERR_TOOBIG;case GPU_ERR_UNSUPPORTED:return RMI_ERR_NOIMPL;
    case GPU_ERR_TIMEOUT:return RMI_ERR_TIMEOUT;case GPU_ERR_STATE:return RMI_ERR_NOENT;
    default:return RMI_ERR_IO;}
}
static int owner(void){struct process *p=rmi_caller();return p&&!p->exiting&&!p->done?p->pid:-1;}
static bool numbers(const rmi_value_t *a,int n,int want,int cap,int out){
    if(!a||n!=want||cap<out)return false;for(int i=0;i<n;i++)if(a[i].type!=RMI_INT||a[i].u.i<0)return false;return true;
}
static int scalar(rmi_value_t *out,int64_t v){rmi_value_clear(out);out->type=RMI_INT;out->u.i=v;return 1;}
static int info(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap){
    (void)ctx;if(!numbers(a,n,1,cap,7)||!a[0].u.i)return RMI_ERR_INVAL;int p=owner();if(p<=0)return RMI_ERR_ACCESS;
    struct gpu_vk_wsi_info v;int r=gpu_vk_wsi_info(p,a[0].u.i,&v);if(r)return result(r);
    uint32_t fields[]={v.width,v.height,v.format,v.count,v.usage,v.family,v.mode};for(int i=0;i<7;i++)scalar(out+i,fields[i]);return 7;
}
static int create(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap){
    (void)ctx;if(!numbers(a,n,7,cap,1)||!a[0].u.i)return RMI_ERR_INVAL;for(int i=1;i<7;i++)if(a[i].u.i>UINT32_MAX)return RMI_ERR_INVAL;
    int p=owner();if(p<=0)return RMI_ERR_ACCESS;int64_t swap;
    int r=gpu_vk_wsi_create(p,a[0].u.i,a[1].u.i,a[2].u.i,a[3].u.i,a[4].u.i,a[5].u.i,a[6].u.i,&swap);return r?result(r):scalar(out,swap);
}
static int destroy(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap){
    (void)ctx;if(!numbers(a,n,2,cap,1)||!a[0].u.i||!a[1].u.i)return RMI_ERR_INVAL;int p=owner();if(p<=0)return RMI_ERR_ACCESS;
    int r=gpu_vk_wsi_destroy(p,a[0].u.i,a[1].u.i);return r?result(r):scalar(out,0);
}
static int images(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap){
    (void)ctx;if(!numbers(a,n,2,cap,3)||!a[0].u.i||!a[1].u.i)return RMI_ERR_INVAL;int p=owner();if(p<=0)return RMI_ERR_ACCESS;
    int64_t tokens[3];int r=gpu_vk_wsi_images(p,a[0].u.i,a[1].u.i,tokens);if(r)return result(r);
    for(int i=0;i<3;i++)scalar(out+i,tokens[i]);return 3;
}
static int view_create(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap){
    (void)ctx;if(!numbers(a,n,3,cap,1)||!a[0].u.i||!a[1].u.i||a[2].u.i>UINT32_MAX)return RMI_ERR_INVAL;int p=owner();if(p<=0)return RMI_ERR_ACCESS;
    int64_t view;int r=gpu_vk_wsi_view_create(p,a[0].u.i,a[1].u.i,a[2].u.i,&view);return r?result(r):scalar(out,view);
}
static int view_destroy(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap){
    (void)ctx;if(!numbers(a,n,2,cap,1)||!a[0].u.i||!a[1].u.i)return RMI_ERR_INVAL;int p=owner();if(p<=0)return RMI_ERR_ACCESS;
    int r=gpu_vk_wsi_view_destroy(p,a[0].u.i,a[1].u.i);return r?result(r):scalar(out,0);
}
static int acquire(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap){
    (void)ctx;if(!numbers(a,n,4,cap,1)||!a[0].u.i||!a[1].u.i)return RMI_ERR_INVAL;int p=owner();if(p<=0)return RMI_ERR_ACCESS;
    int index;int r=gpu_vk_wsi_acquire(p,a[0].u.i,a[1].u.i,a[2].u.i,a[3].u.i,&index);return r?result(r):scalar(out,index);
}
static int present(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap){
    (void)ctx;if(!a||n!=4||cap<1||a[0].type!=RMI_INT||a[0].u.i<=0||a[1].type!=RMI_INT||a[1].u.i<=0||
       a[2].type!=RMI_INT||a[2].u.i<0||a[2].u.i>=3||a[3].type!=RMI_BYTES||a[3].u.b.len>16*8||a[3].u.b.len%8||
       (a[3].u.b.len&&!a[3].u.b.data))return RMI_ERR_INVAL;
    int p=owner();if(p<=0)return RMI_ERR_ACCESS;uint64_t wait[16]={0};unsigned count=a[3].u.b.len/8;
    if(count)memcpy(wait,a[3].u.b.data,a[3].u.b.len);for(unsigned i=0;i<count;i++)if(!wait[i]||wait[i]>INT64_MAX)return RMI_ERR_INVAL;
    int64_t serial;int r=gpu_vk_wsi_present(p,a[0].u.i,a[1].u.i,a[2].u.i,wait,count,&serial);return r?result(r):scalar(out,serial);
}
static int features(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap){
    (void)ctx;if(!numbers(a,n,1,cap,3)||!a[0].u.i)return RMI_ERR_INVAL;
    int p=owner();if(p<=0)return RMI_ERR_ACCESS;uint32_t enabled[3];
    int r=gpu_vk_session_enabled_features(p,a[0].u.i,enabled);if(r)return result(r);
    for(int i=0;i<3;i++)scalar(out+i,enabled[i]);return 3;
}
static const struct rmi_sym_def symbols[]={
    RMI_FUNC_DEF("enabled_features",RMI_ACCESS_PUBLIC_READ,features,NULL,"(session:int) -> (api_version:int, robust_buffer_access:int, dynamic_rendering:int)"),
    RMI_FUNC_DEF("info",RMI_ACCESS_PUBLIC_READ,info,NULL,"(session:int) -> int[]"),
    RMI_FUNC_DEF("create",RMI_ACCESS_PUBLIC_RW,create,NULL,"(session:int,width:int,height:int,format:int,count:int,usage:int,mode:int) -> int"),
    RMI_FUNC_DEF("destroy",RMI_ACCESS_PUBLIC_RW,destroy,NULL,"(session:int,swap:int) -> int"),
    RMI_FUNC_DEF("images",RMI_ACCESS_PUBLIC_READ,images,NULL,"(session:int,swap:int) -> int[]"),
    RMI_FUNC_DEF("view_create",RMI_ACCESS_PUBLIC_RW,view_create,NULL,"(session:int,image:int,format:int) -> int"),
    RMI_FUNC_DEF("view_destroy",RMI_ACCESS_PUBLIC_RW,view_destroy,NULL,"(session:int,view:int) -> int"),
    RMI_FUNC_DEF("acquire",RMI_ACCESS_PUBLIC_RW,acquire,NULL,"(session:int,swap:int,semaphore:int,fence:int) -> int"),
    RMI_FUNC_DEF("present",RMI_ACCESS_PUBLIC_RW,present,NULL,"(session:int,swap:int,index:int,wait:bytes) -> int"),
    RMI_SYM_LAST,
};
RMI_SPACE_REGISTER(gpu_vk_wsi,"Owner-scoped managed Vulkan presentation objects",RMI_ACCESS_PUBLIC_READ,symbols);
