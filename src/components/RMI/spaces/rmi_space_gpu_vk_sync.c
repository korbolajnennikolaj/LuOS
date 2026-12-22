/* SPDX-License-Identifier: MIT */
#include "components/RMI/rmi_spaces.h"
#include "drivers/GPU/gpu_vk_session.h"
#include "drivers/GPU/gpu_core.h"
#include "drivers/GPU/mesa.h"
#include "drivers/GPU/mesa_vk_defs.h"
#include "kernel/proc/process.h"
/* Owner-only operations on the session's actual physical/device/queue.
 * No caller-supplied native handle or arbitrary procedure reaches Mesa. */
enum { VS_CHECK=0, VS_DEVICE_IDLE, VS_QUEUE_IDLE, VS_GET_QUEUE };
static int status(int r){switch(r){case GPU_OK:return RMI_OK;case GPU_ERR_STATE:return RMI_ERR_NOENT;case GPU_ERR_PARAM:return RMI_ERR_INVAL;case GPU_ERR_BUSY:return RMI_ERR_BUSY;case GPU_ERR_NOMEM:return RMI_ERR_NOMEM;case GPU_ERR_TIMEOUT:return RMI_ERR_TIMEOUT;default:return RMI_ERR_IO;}}
static int call(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap){
    (void)ctx;struct process *p=rmi_caller();if(!p||p->abi!=PROC_ABI_RMI||p->exiting||p->done)return RMI_ERR_ACCESS;
    if(!a||n!=4||a[0].type!=RMI_INT||a[0].u.i<=0||a[1].type!=RMI_INT||a[1].u.i<VS_CHECK||a[1].u.i>VS_GET_QUEUE||a[2].type!=RMI_INT||a[2].u.i<0||a[2].u.i>UINT32_MAX||a[3].type!=RMI_INT||a[3].u.i<0||a[3].u.i>UINT32_MAX)return RMI_ERR_INVAL;
    if(!ret||cap<1)return RMI_ERR_TOOBIG;
    if(a[1].u.i!=VS_GET_QUEUE&&(a[2].u.i||a[3].u.i))return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int r=status(gpu_vk_session_enter(p->pid,a[0].u.i,&v));if(r)return r;
    if(a[1].u.i==VS_CHECK){r=RMI_OK;goto done;}
    if(!v.device||!v.queue){r=RMI_ERR_IO;gpu_vk_session_poison();goto done;}
    if(a[1].u.i==VS_GET_QUEUE&&((uint32_t)a[2].u.i!=v.family||a[3].u.i)){r=RMI_ERR_INVAL;goto done;}
    struct mesa_dc *d=mesa_dc_new();if(!d){r=RMI_ERR_NOMEM;goto done;}
    uint64_t native=UINT64_MAX,queue=0;
    if(a[1].u.i==VS_GET_QUEUE){
        uint32_t o=mesa_dc_out(d,8);
        if(mesa_dc_call(d,"vkGetDeviceQueue",4,(uint64_t[]){v.device,v.family,0,o},8,0)<0){mesa_dc_free(d);r=RMI_ERR_NOMEM;goto done;}
        r=status(mesa_dc_run(d,&native,1,&queue,8,5000));mesa_dc_free(d);
        if(!r&&queue!=v.queue)r=RMI_ERR_IO;
    }else{
        bool device=a[1].u.i==VS_DEVICE_IDLE;
        if(mesa_dc_call(d,device?"vkDeviceWaitIdle":"vkQueueWaitIdle",1,(uint64_t[]){device?v.device:v.queue},0,0)<0){mesa_dc_free(d);r=RMI_ERR_NOMEM;goto done;}
        r=status(mesa_dc_run(d,&native,1,NULL,0,5000));mesa_dc_free(d);
        if(!r&&(int32_t)native!=VK_SUCCESS)r=(int32_t)native==-1||(int32_t)native==-2?RMI_ERR_NOMEM:RMI_ERR_IO;
    }
    /* If the host call may have failed or timed out, do not claim idle or
     * reuse an uncertain device. Retire the exclusive pinned service. */
    if(r)gpu_vk_session_poison();
done:
    gpu_vk_session_leave();if(r)return r;
    rmi_value_clear(ret);ret->type=RMI_INT;ret->u.i=0;return 1;
}
static const struct rmi_sym_def symbols[]={RMI_FUNC_DEF("call",RMI_ACCESS_PUBLIC_RW,call,NULL,"(session:int,op:int,family:int,index:int)->int"),RMI_SYM_LAST};
RMI_SPACE_REGISTER(gpu_vk_sync,"Owner-bound Vulkan queue identity and idle operations",RMI_ACCESS_PUBLIC_READ,symbols);
