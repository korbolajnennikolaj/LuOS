/* SPDX-License-Identifier: MIT
 * Native client graph encoding. Include alongside official Vulkan headers; no
 * Mesa private structs needed. The SDK trusts the caller's local C pointers,
 * never sends them, and retains them solely to copy back output structures.
 */
#ifndef LUOS_VK_GRAPH_H
#define LUOS_VK_GRAPH_H
#include "vk_graph_wire.h"
#if UINTPTR_MAX != UINT64_MAX
#error "LuOS Vulkan graph v1 requires a native 64-bit client"
#endif
struct vg_local_region { void *p; uint16_t off,len; };
struct vg_local_ptr { void *field; uint64_t value; };
struct vg_packet {
    uint8_t bytes[VG_DATA_MAX+8]; uint64_t args[VG_MAX_ARGS];
    uint16_t len,nout,np; uint8_t argc,has_ret;
    struct vg_plan plan;
    struct vg_local_region outs[VG_MAX_NODES]; struct vg_local_ptr ptrs[VG_MAX_NODES];
};
static inline uint32_t vg_alloc(struct vg_packet *p,uint32_t n) {
    uint32_t off=(p->len+7u)&~7u;if(!n || off>VG_DATA_MAX || n>VG_DATA_MAX-off)return 0;
    memset(p->bytes+8+p->len,0,off+n-p->len);p->len=(uint16_t)(off+n);return off;
}
static inline bool vg_local_out(struct vg_packet *p,void *v,uint32_t off,uint32_t len) {
    if(p->nout>=VG_MAX_NODES)return false;
    p->outs[p->nout++]=(struct vg_local_region){v,(uint16_t)off,(uint16_t)len};return true;
}
static inline bool vg_preserve(struct vg_packet *p,void *f,uint64_t val) {
    if(p->np>=VG_MAX_NODES)return false;
    p->ptrs[p->np++]=(struct vg_local_ptr){f,val};return true;
}
static inline uint32_t vg_local_str(struct vg_packet *p,const char *s) {
    if(!s)return 0;
    size_t n=0;while(n<VG_DATA_MAX && s[n])++n;
    if(n==VG_DATA_MAX)return 0;
    uint32_t off=vg_alloc(p,(uint32_t)n+1);if(off)memcpy(p->bytes+8+off,s,n+1);return off;
}
static inline bool vg_pack_fields(struct vg_packet *p,const void *src,uint32_t off,
    const struct vg_type *t,bool out,uint16_t root,uint16_t *chain,unsigned level,unsigned depth) {
    if(!t || !src || depth>=VG_MAX_DEPTH || level>=VG_MAX_DEPTH || (!out && t->returned_only))return false;
    const uint8_t *s=(const uint8_t*)src;uint8_t *d=p->bytes+8+off; chain[level]=t->id;
    if(t->has_stype && vg_get(s,4)!=t->stype)return false;
    if(out && t->has_stype)memcpy(d,s,4);
    if(!out)memcpy(d,s,t->size);
    for(unsigned i=0;i<t->n;++i){const struct vg_field *f=vg_fields+t->first+i;
        if(f->kind==VG_INLINE){const struct vg_type *u=vg_type_id(f->sid);uint16_t c[VG_MAX_DEPTH];if(!u)return false;
            for(unsigned k=0;k<f->array;++k)if(!vg_pack_fields(p,s+f->off+k*u->size,off+f->off+k*u->size,u,out,u->id,c,0,depth+1))return false;
            continue;}
        uint64_t n=f->count_size?vg_get(s+f->count_off,f->count_size):1, ptr=vg_get(s+f->off,8);uint32_t dst=0;
        if(out && !vg_preserve(p,(void*)(s+f->off),ptr))return false;
        if(!ptr){vg_put(d+f->off,0);if(f->kind==VG_NEXT || f->optional || !n)continue;return false;}
        if(out && f->kind!=VG_NEXT)return false;
        const uint8_t *u=(const uint8_t*)(uintptr_t)ptr;
        if(f->kind==VG_NEXT){const struct vg_type *x=vg_type_st((uint32_t)vg_get(u,4));
            if(!x || !vg_extends(x->id,root))return false;
            for(unsigned k=0;k<=level;++k)if(chain[k]==x->id)return false;
            dst=vg_alloc(p,x->size);if(!dst || (out && !vg_local_out(p,(void*)u,dst,x->size)) || !vg_pack_fields(p,u,dst,x,out,root,chain,level+1,depth+1))return false;
        }else if(f->kind==VG_STR){dst=vg_local_str(p,(const char*)u);}
        else if(f->kind==VG_STRV){if(!n || n>VG_MAX_ARRAY)return false;dst=vg_alloc(p,(uint32_t)n*8);if(!dst)return false;
            for(unsigned k=0;k<n;++k){const char *str=(const char*)(uintptr_t)vg_get(u+k*8,8);uint32_t x=vg_local_str(p,str);if(!x)return false;vg_put(p->bytes+8+dst+k*8,x);}
        }else if(f->kind==VG_BYTES || f->kind==VG_STRUCT){if(!n || n>VG_MAX_ARRAY || !f->elem)return false;dst=vg_alloc(p,(uint32_t)n*f->elem);if(!dst)return false;
            if(f->kind==VG_BYTES)memcpy(p->bytes+8+dst,u,(size_t)n*f->elem);
            else {const struct vg_type *x=vg_type_id(f->sid);uint16_t c[VG_MAX_DEPTH];if(!x || x->size!=f->elem)return false;
                for(unsigned k=0;k<n;++k)if(!vg_pack_fields(p,u+k*x->size,dst+k*x->size,x,false,x->id,c,0,depth+1))return false;}
        }else return false;
        if(!dst)return false;
        vg_put(d+f->off,dst);
    }
    return true;
}
/* args contain native scalars/handles or native pointers cast via uintptr_t. */
static inline bool vg_pack(struct vg_packet *p,const char *name,const uint64_t *a,unsigned argc) {
    const struct vg_command *cmd=name?vg_command_find(name):NULL;if(!p || !a || !cmd || argc!=cmd->argc)return false;
    memset(p,0,sizeof(*p));p->len=8;p->argc=(uint8_t)argc;p->has_ret=cmd->has_ret;
    for(unsigned k=0;k<argc;++k){const struct vg_arg *t=cmd->a+k;uint64_t x=a[k];
        if(t->kind==VG_SCALAR){p->args[k]=x;continue;}
        if(t->kind==VG_NULL){if(x)return false;continue;}
        if(!x){if(t->optional)continue;return false;}
        void *v=(void*)(uintptr_t)x;uint32_t off;
        if(t->kind==VG_OUT_HANDLE){off=vg_alloc(p,8);if(!off || !vg_local_out(p,v,off,8))return false;}
        else{const struct vg_type *u=vg_type_id(t->sid);uint16_t chain[VG_MAX_DEPTH];if(!u)return false;off=vg_alloc(p,u->size);
            if(!off || (t->kind==VG_OUT && !vg_local_out(p,v,off,u->size)) || !vg_pack_fields(p,v,off,u,t->kind==VG_OUT,u->id,chain,0,0))return false;}
        p->args[k]=off;
    }
    uint32_t h=VG_MAGIC,l=p->len;memcpy(p->bytes,&h,4);memcpy(p->bytes+4,&l,4);
    return vg_validate(cmd,p->args,argc,p->bytes,p->len+8,&p->plan);
}
/* Driver results are a full data blob plus optional native result (low 32-bit
 * signed VkResult). Pointer slots have been scrubbed by the trusted host;
 * restore only the original local pointer words. */
static inline bool vg_unpack(struct vg_packet *p,const uint8_t *r,uint32_t len,int32_t *vkresult) {
    if(!p || !r || len!=(uint32_t)p->len+(p->has_ret?8u:0u))return false;
    for(unsigned i=0;i<p->plan.nf;++i)if(vg_get(r+p->plan.f[i].where,8)!=0)return false;
    int32_t rc=p->has_ret?(int32_t)vg_get(r+p->len,4):0;
    if(vkresult)*vkresult=rc;
    if(rc<0)return true;
    for(unsigned i=0;i<p->nout;++i){struct vg_local_region *o=p->outs+i;memcpy(o->p,r+o->off,o->len);}
    for(unsigned i=0;i<p->np;++i)vg_put(p->ptrs[i].field,p->ptrs[i].value);
    return true;
}
#endif
