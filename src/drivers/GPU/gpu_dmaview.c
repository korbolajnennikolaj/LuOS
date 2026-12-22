// SPDX-License-Identifier: MIT
/* Real DMA-BUF mappings. A token owns a retained VFS wrapper and each
 * admitted VMA owns another wrapper reference. Retirement revokes admission;
 * final wrapper release ends any abandoned CPU access and returns the charge. */
#include "drivers/GPU/gpu_dmaview.h"
#include "drivers/GPU/gpu_core.h"
#include "drivers/GPU/mesa.h"
#include "components/logger.h"
#include "components/RMI/rmi_proto.h"
#include "kernel/lkpi/lkpi.h"
#include "kernel/proc/vfs.h"
#include "kernel/scheduler/scheduler.h"
#include <string.h>
#define GPU_VIEW_SLOTS 32
#define GPU_VIEW_PER_OWNER 8
#define GPU_VIEW_LIMIT (64ULL*1024*1024)
#define GPU_VIEW_GLOBAL_LIMIT (256ULL*1024*1024)
#define GPU_VIEW_MAPS 8
struct view {
    int owner, busy, dying, retired, direction, gpu_pin;
    unsigned pitch;
    int64_t token;
    uint64_t bytes;
    struct ufile *file;
    void *lx;
};
static struct view views[GPU_VIEW_SLOTS];
static int64_t serial;
static volatile int dumb_alloc_busy;
static spinlock_t lock = SPINLOCK_INIT;

/* Called only on the last wrapper reference, after any retained device
 * VMAs have closed. The wrapper transfers its Linux file ref here. Do not
 * clear the charged slot until that ref and CPU-access bracket are retired. */
static void final_release(void *lx, void *cookie) {
    struct view *s=cookie;
    uint64_t f=spin_lock_irqsave(&lock);
    int direction=s->direction;
    spin_unlock_irqrestore(&lock,f);
    if(direction && lkpi_dma_view_sync(lx,direction,0))
        LOG_WARNING("gpu dmaview: abandoned CPU access could not be ended");
    lkpi_file_put(lx);
    f=spin_lock_irqsave(&lock);
    memset(s,0,sizeof(*s));
    spin_unlock_irqrestore(&lock,f);
}

/* Drop the token's reference exactly once, outside the manager lock. The
 * slot remains occupied and charged until final_release, including while a
 * mapping survives a deferred revocation. */
static struct ufile *retire_locked(struct view *s) {
    if(!s->dying || s->busy || s->gpu_pin || s->retired || !s->file) return NULL;
    struct ufile *file=s->file;
    s->retired=1;
    s->file=NULL;
    return file;
}

/* A published live token holds one wrapper ref. The only other references
 * are whole device VMAs. Mapping and direction transitions are serialized
 * by busy; concurrent unmaps can only reduce the refcount. */
static bool has_maps(const struct view *s) {
    return s->file && __atomic_load_n(&s->file->refs,__ATOMIC_ACQUIRE)>1;
}

static int quota_slot_locked(int owner,uint64_t bytes) {
    int n=0,free_slot=-1;
    uint64_t total=0,mine=0;
    for(int i=0;i<GPU_VIEW_SLOTS;++i) {
        if(!views[i].owner) { if(free_slot<0)free_slot=i; continue; }
        total+=views[i].bytes;
        if(views[i].owner==owner){++n;mine+=views[i].bytes;}
    }
    if(free_slot<0 || n>=GPU_VIEW_PER_OWNER || serial==INT64_MAX ||
       mine>GPU_VIEW_LIMIT || bytes>GPU_VIEW_LIMIT-mine ||
       total>GPU_VIEW_GLOBAL_LIMIT || bytes>GPU_VIEW_GLOBAL_LIMIT-total) return -1;
    return free_slot;
}

static int install(int owner, void *lx, uint64_t expected,unsigned pitch,int64_t *token) {
    /* Consumes the single file ref on all paths. */
    if(!lx)return RMI_ERR_NOENT;
    unsigned long long bytes=0;
    if(owner<=0 || !token || !expected || expected>GPU_VIEW_LIMIT || (expected&4095) ||
       lkpi_dma_view_size(lx,&bytes) || bytes!=expected) {lkpi_file_put(lx);return RMI_ERR_NOIMPL;}
    uint64_t f=spin_lock_irqsave(&lock);
    int i=quota_slot_locked(owner,bytes);
    /* The exact DMA-BUF file cannot be admitted twice under independent CPU /
     * GPU ownership brackets. Trusted producers must not export aliases of
     * the same backing through different dma_buf objects. */
    for(int j=0;j<GPU_VIEW_SLOTS;++j)if(views[j].owner && views[j].lx==lx)i=-1;
    if(i<0){spin_unlock_irqrestore(&lock,f);lkpi_file_put(lx);return RMI_ERR_NOSPACE;}
    struct view *s=&views[i];
    *s=(struct view){.owner=owner,.busy=1,.token=++serial,.bytes=bytes,.pitch=pitch,.lx=lx};
    spin_unlock_irqrestore(&lock,f);
    struct ufile *file=vfs_wrap_lx_file_retained(lx,LX_O_RDWR,final_release,s);
    f=spin_lock_irqsave(&lock);
    if(!file){memset(s,0,sizeof(*s));spin_unlock_irqrestore(&lock,f);lkpi_file_put(lx);return RMI_ERR_NOMEM;}
    s->file=file;s->busy=0;
    int rc=s->dying?RMI_ERR_CLOSED:RMI_OK;
    if(!rc)*token=s->token;
    struct ufile *drop=retire_locked(s);
    spin_unlock_irqrestore(&lock,f);
    if(drop)ufile_put(drop);
    return rc;
}
int gpu_dmaview_from_host(int owner,int hostfd,uint32_t epoch,uint64_t expected,int64_t *token) {
    if(owner<=0 || hostfd<0 || !token || !epoch) return RMI_ERR_INVAL;
    void *lx=mesa_pinned_file_ref(hostfd,epoch);
    return lx ? install(owner,lx,expected,0,token) : RMI_ERR_NOENT;
}
static int find_locked(int owner,int64_t token) {
    for(int i=0;i<GPU_VIEW_SLOTS;++i) if(views[i].owner==owner && views[i].token==token) return i;
    return -1;
}
/* A renderer takes this pin before recording/submitting use and releases it
 * only when completion, including any external ownership transfer, is known. */
int gpu_dmaview_gpu_enter(int owner,int64_t token) {
    if(owner<=0 || token<=0) return RMI_ERR_INVAL;
    uint64_t f=spin_lock_irqsave(&lock);int i=find_locked(owner,token),r=RMI_ERR_NOENT;
    if(i>=0 && !views[i].dying) {
        struct view *s=&views[i];r=RMI_ERR_BUSY;
        if(!s->busy && !s->direction && !s->gpu_pin && !has_maps(s)) {s->gpu_pin=1;r=RMI_OK;}
    }
    spin_unlock_irqrestore(&lock,f);return r;
}
int gpu_dmaview_gpu_ready(int owner,int64_t token) {
    if(owner<=0 || token<=0) return RMI_ERR_INVAL;
    uint64_t f=spin_lock_irqsave(&lock);int i=find_locked(owner,token),r=RMI_ERR_NOENT;
    if(i>=0 && !views[i].dying) r=(views[i].busy || views[i].direction || views[i].gpu_pin || has_maps(&views[i]))?RMI_ERR_BUSY:RMI_OK;
    spin_unlock_irqrestore(&lock,f);return r;
}
void gpu_dmaview_gpu_leave(int owner,int64_t token) {
    if(owner<=0 || token<=0)return;
    struct ufile *drop=NULL;
    uint64_t f=spin_lock_irqsave(&lock);int i=find_locked(owner,token);
    if(i>=0 && views[i].gpu_pin) {
        views[i].gpu_pin=0;
        drop=retire_locked(&views[i]);
    }
    spin_unlock_irqrestore(&lock,f);if(drop)ufile_put(drop);
}
int gpu_dmaview_revoke(int owner,int64_t token) {
    if(owner<=0 || token<=0)return RMI_ERR_INVAL;
    uint64_t f=spin_lock_irqsave(&lock);int i=find_locked(owner,token);
    if(i<0 || views[i].dying){spin_unlock_irqrestore(&lock,f);return RMI_ERR_NOENT;}
    struct view *s=&views[i];
    if(s->busy || s->gpu_pin){spin_unlock_irqrestore(&lock,f);return RMI_ERR_BUSY;}
    s->dying=1;
    struct ufile *drop=retire_locked(s);
    spin_unlock_irqrestore(&lock,f);if(drop)ufile_put(drop);
    return RMI_OK;
}
void gpu_dmaview_revoke_deferred(int owner,int64_t token) {
    if(owner<=0 || token<=0)return;
    struct ufile *drop=NULL;
    uint64_t f=spin_lock_irqsave(&lock);int i=find_locked(owner,token);
    if(i>=0){views[i].dying=1;drop=retire_locked(&views[i]);}
    spin_unlock_irqrestore(&lock,f);if(drop)ufile_put(drop);
}
void gpu_dmaview_owner_exit(int owner) {
    if(owner<=0)return;
    for(int i=0;i<GPU_VIEW_SLOTS;++i) {
        struct ufile *drop=NULL;uint64_t f=spin_lock_irqsave(&lock);
        if(views[i].owner==owner){views[i].dying=1;drop=retire_locked(&views[i]);}
        spin_unlock_irqrestore(&lock,f);if(drop)ufile_put(drop);
    }
}
static int alloc_image_impl(int owner,int dev,unsigned w,unsigned h,int64_t *token,
                       unsigned *pitch,uint64_t *length) {
    if(!w || !h || w>4096 || h>4096 || dev<0 || dev>=MAX_GPU_DEVICES) return RMI_ERR_INVAL;
    struct gpu_device *d=gpu_get_device(dev);
    if(!d || !d->primary_devt || !(d->flags&GPU_DEV_FLAG_BOUND)) return RMI_ERR_NOIMPL;
    void *card=NULL,*lx=NULL;
    if(lkpi_gpu_open_dev(d->primary_devt,LX_O_RDWR,&card)) return RMI_ERR_IO;
    gpu_drm_create_dumb_uapi buf={.width=w,.height=h,.bpp=32};
    int r=RMI_ERR_NOIMPL;
    if(!lkpi_gpu_ioctl(card,GPU_DRM_IOC_CREATE_DUMB,&buf) && buf.handle) {
        if(buf.pitch>=(uint64_t)w*4 && buf.size>=((uint64_t)buf.pitch*h) &&
           buf.size<=GPU_VIEW_LIMIT && !(buf.size&4095) &&
           !lkpi_gpu_dmabuf_export(card,buf.handle,&lx)) {
            r=install(owner,lx,buf.size,buf.pitch,token);
            if(!r){*pitch=buf.pitch;*length=buf.size;}
        }
        gpu_drm_destroy_dumb_uapi del={.handle=buf.handle};
        (void)lkpi_gpu_ioctl(card,GPU_DRM_IOC_DESTROY_DUMB,&del);
    }
    lkpi_gpu_close_dev(card);
    return r;
}
/* Bound outstanding dumb creations as well as persistent charges. Exact
 * pitch/size remains driver-defined and is checked by install. */
static int alloc_image(int owner,int dev,unsigned w,unsigned h,int64_t *token,
                       unsigned *pitch,uint64_t *length) {
    if(!w || !h || w>4096 || h>4096)return RMI_ERR_INVAL;
    if(__atomic_exchange_n(&dumb_alloc_busy,1,__ATOMIC_ACQ_REL))return RMI_ERR_BUSY;
    uint64_t f=spin_lock_irqsave(&lock);
    int slot=quota_slot_locked(owner,(uint64_t)w*h*4);
    spin_unlock_irqrestore(&lock,f);
    int rc=slot<0?RMI_ERR_NOSPACE:alloc_image_impl(owner,dev,w,h,token,pitch,length);
    __atomic_store_n(&dumb_alloc_busy,0,__ATOMIC_RELEASE);
    return rc;
}
/* Executed on the calling thread, not an RMI servant or a Mesa task. */
long gpu_dmaview_dispatch(struct process *p,const struct rmi_msg *m) {
    if(!p || p->exiting || p->abi!=PROC_ABI_RMI || !m) return RMI_ERR_ACCESS;
    unsigned long long op=m->aux[0]; int64_t t=(int64_t)m->space;
    if(op==RMI_GPU_DMA_ALLOC) {
        if(m->space || m->buf || m->aux[1]>=MAX_GPU_DEVICES ||
           m->aux[2]>4096 || m->aux[3]>4096) return RMI_ERR_INVAL;
        unsigned pitch=0;uint64_t len=0; int64_t token=0;
        int r=alloc_image(p->pid,(int)m->aux[1],(unsigned)m->aux[2],(unsigned)m->aux[3],&token,&pitch,&len);
        return r ? r : token;
    }
    if(t<=0) return RMI_ERR_INVAL;
    if(op==RMI_GPU_DMA_RELEASE) return gpu_dmaview_revoke(p->pid,t);
    if(op!=RMI_GPU_DMA_MAP && op!=RMI_GPU_DMA_BEGIN && op!=RMI_GPU_DMA_END &&
       op!=RMI_GPU_DMA_SIZE && op!=RMI_GPU_DMA_PITCH) return RMI_ERR_INVAL;
    uint64_t f=spin_lock_irqsave(&lock);
    int i=find_locked(p->pid,t);
    if(i<0 || views[i].dying){spin_unlock_irqrestore(&lock,f);return RMI_ERR_NOENT;}
    struct view *v=&views[i]; int access=(int)m->aux[1];
    if(op==RMI_GPU_DMA_SIZE || op==RMI_GPU_DMA_PITCH){
        long result=op==RMI_GPU_DMA_SIZE?(long)v->bytes:v->pitch;
        spin_unlock_irqrestore(&lock,f);return result;
    }
    if(v->busy || v->gpu_pin){spin_unlock_irqrestore(&lock,f);return RMI_ERR_BUSY;}
    if(op==RMI_GPU_DMA_MAP) {
        if(m->aux[1]!=v->bytes || !v->direction) {spin_unlock_irqrestore(&lock,f);return RMI_ERR_INVAL;}
        if(__atomic_load_n(&v->file->refs,__ATOMIC_ACQUIRE)>=1+GPU_VIEW_MAPS) {
            spin_unlock_irqrestore(&lock,f);return RMI_ERR_NOSPACE;
        }
    }
    if(op==RMI_GPU_DMA_END && has_maps(v)){spin_unlock_irqrestore(&lock,f);return RMI_ERR_BUSY;}
    if(op!=RMI_GPU_DMA_MAP && (m->aux[1]<1 || m->aux[1]>3 ||
       (op==RMI_GPU_DMA_BEGIN ? v->direction!=0 : v->direction!=access))) {
        spin_unlock_irqrestore(&lock,f);return RMI_ERR_INVAL;
    }
    v->busy=1;spin_unlock_irqrestore(&lock,f);
    long r;
    if(op==RMI_GPU_DMA_MAP) {
        uint32_t prot=LX_PROT_READ | ((v->direction & 2)?LX_PROT_WRITE:0);
        r=v->file->ops->mmap(v->file,0,v->bytes,prot,LX_MAP_SHARED,0);
        if(r<=0) {
            if(r==-LX_ENOMEM)r=RMI_ERR_NOMEM;
            else if(r==-LX_ENOSPC)r=RMI_ERR_NOSPACE;
            else if(r==-LX_EBUSY)r=RMI_ERR_BUSY;
            else if(r==-LX_EINVAL)r=RMI_ERR_INVAL;
            else r=RMI_ERR_NOIMPL;
        }
    } else {
        r=lkpi_dma_view_sync(v->lx,access,op==RMI_GPU_DMA_BEGIN);
        if(r) r=RMI_ERR_IO;
    }
    f=spin_lock_irqsave(&lock);
    if(r==RMI_OK && op!=RMI_GPU_DMA_MAP) v->direction=op==RMI_GPU_DMA_BEGIN?access:0;
    /* A failed exporter BEGIN may have partially prepared the resource.
     * Do not present it as GPU-ready or retry an uncertain CPU transaction. */
    if(r!=RMI_OK && op==RMI_GPU_DMA_BEGIN)v->dying=1;
    v->busy=0;
    struct ufile *drop=retire_locked(v);
    spin_unlock_irqrestore(&lock,f);if(drop)ufile_put(drop);
    return r;
}
