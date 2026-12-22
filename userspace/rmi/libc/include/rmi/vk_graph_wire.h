/* SPDX-License-Identifier: MIT
 * Vulkan graph wire v1. The schema contains only numeric native LP64 layouts,
 * and is shared by the client packer and independent server validator.
 */
#ifndef LUOS_VK_GRAPH_WIRE_H
#define LUOS_VK_GRAPH_WIRE_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#define VG_MAGIC 0x31474b56u
#define VG_DATA_MAX 4080u
#define VG_MAX_NODES 128u
#define VG_MAX_DEPTH 16u
#define VG_MAX_ARRAY 64u
#define VG_MAX_ARGS 12u
#define VG_GRAPH_FLAG 0x40000000u
#define VG_NULL_FIX 0x7fffffffu
#define VG_COUNT(a) (sizeof(a)/sizeof((a)[0]))
enum { VG_NEXT=1,VG_INLINE,VG_STRUCT,VG_BYTES,VG_STR,VG_STRV };
enum {VG_SCALAR=0,VG_IN,VG_OUT,VG_OUT_HANDLE,VG_NULL};
struct vg_type { uint16_t id,size; uint32_t stype; uint16_t first,n; uint8_t returned_only,has_stype; };
struct vg_field { uint16_t off, elem, sid, count_off, array; uint8_t kind,count_size,optional; };
struct vg_edge { uint16_t child,root; };
struct vg_arg { uint8_t kind; uint16_t sid; uint8_t optional; };
struct vg_command {const char *name; uint8_t argc,has_ret; struct vg_arg a[VG_MAX_ARGS];};
#include "vk_graph_schema.h"
static inline const struct vg_type *vg_type_id(uint16_t id) {
    for(size_t i=0;i<VG_COUNT(vg_types);++i) if(vg_types[i].id==id)return vg_types+i;
    return NULL;
}
static inline const struct vg_type *vg_type_st(uint32_t st) {
    if(st)for(size_t i=0;i<VG_COUNT(vg_types);++i)if(vg_types[i].stype==st)return vg_types+i;
    return NULL;
}
static inline const struct vg_command *vg_command_find(const char *n) {
    for(size_t i=0;i<VG_COUNT(vg_commands);++i)if(!strcmp(vg_commands[i].name,n))return vg_commands+i;
    return NULL;
}
static inline bool vg_extends(uint16_t node,uint16_t root) {
    for(size_t i=0;i<VG_COUNT(vg_edges);++i) if(vg_edges[i].child==node && vg_edges[i].root==root)return true;
    return false;
}
static inline uint64_t vg_get(const void *p,size_t n) { uint64_t v=0; memcpy(&v,p,n);return v; }
static inline void vg_put(void *p,uint64_t v) { memcpy(p,&v,8); }
/* Entire graph data (excluding 8-byte magic/length header) is returned as one
 * bounded output area, with all pointer slots zeroed. These fixups are computed
 * by the server, not trusted from the caller. */
struct vg_fix { uint16_t where,target; };
struct vg_region { uint16_t off,len; };
struct vg_plan { uint16_t nr,nf; struct vg_region r[VG_MAX_NODES]; struct vg_fix f[VG_MAX_NODES]; };
struct vg_check { const uint8_t *d; uint32_t len; struct vg_plan *plan; };
static inline bool vg_claim(struct vg_check *v,uint32_t off,uint32_t len) {
    if(off<8 || (off&7) || !len || off>v->len || len>v->len-off || v->plan->nr>=VG_MAX_NODES)return false;
    for(unsigned i=0;i<v->plan->nr;++i){const struct vg_region *r=&v->plan->r[i];if(off<r->off+r->len && r->off<off+len)return false;}
    v->plan->r[v->plan->nr++]=(struct vg_region){(uint16_t)off,(uint16_t)len};return true;
}
static inline bool vg_fix_add(struct vg_check *v,uint32_t where,uint64_t target) {
    if(where+8>v->len || target>v->len || v->plan->nf>=VG_MAX_NODES)return false;
    v->plan->f[v->plan->nf++]=(struct vg_fix){(uint16_t)where,(uint16_t)target};return true;
}
static inline bool vg_wire_str(struct vg_check *v,uint32_t off) {
    if(off>=v->len)return false;
    const uint8_t *e=(const uint8_t*)memchr(v->d+off,0,v->len-off);
    return e && vg_claim(v,off,(uint32_t)(e-v->d-off+1));
}
static inline bool vg_scan(struct vg_check *v,uint32_t off,const struct vg_type *t,bool out,
                           uint16_t root,uint16_t *chain,unsigned level,unsigned depth) {
    if(!t || depth>=VG_MAX_DEPTH || level>=VG_MAX_DEPTH || off>v->len || t->size>v->len-off || (!out && t->returned_only))return false;
    if(t->has_stype && vg_get(v->d+off,4)!=t->stype)return false;
    chain[level]=t->id;
    for(unsigned i=0;i<t->n;++i){
        const struct vg_field *f=vg_fields+t->first+i; uint32_t at=off+f->off;
        if(f->kind==VG_INLINE){
            const struct vg_type *u=vg_type_id(f->sid);uint16_t c[VG_MAX_DEPTH];
            if(!u || !f->array || f->off+(uint32_t)u->size*f->array>t->size)return false;
            for(unsigned k=0;k<f->array;++k)if(!vg_scan(v,at+k*u->size,u,out,u->id,c,0,depth+1))return false;
            continue;
        }
        if(f->off+8>t->size)return false;
        uint64_t dst=vg_get(v->d+at,8), count=f->count_size?vg_get(v->d+off+f->count_off,f->count_size):1;
        if(!vg_fix_add(v,at,dst))return false;
        if(!dst){if(f->kind==VG_NEXT || f->optional || !count)continue;return false;}
        if(dst>=v->len || (out && f->kind!=VG_NEXT))return false;
        if(f->kind==VG_NEXT){
            if(v->len-dst<4)return false;
            const struct vg_type *u=vg_type_st((uint32_t)vg_get(v->d+(uint32_t)dst,4));
            if(!u || !vg_extends(u->id,root))return false;
            for(unsigned k=0;k<=level;++k)if(chain[k]==u->id)return false;
            if(!vg_claim(v,(uint32_t)dst,u->size) || !vg_scan(v,(uint32_t)dst,u,out,root,chain,level+1,depth+1))return false;
        }else if(f->kind==VG_STR){if(!vg_wire_str(v,(uint32_t)dst))return false;}
        else if(f->kind==VG_STRV){
            if(!count || count>VG_MAX_ARRAY || !vg_claim(v,(uint32_t)dst,(uint32_t)count*8))return false;
            for(unsigned k=0;k<count;++k){uint32_t a=(uint32_t)dst+k*8;uint64_t p=vg_get(v->d+a,8);if(p>=v->len || !p || !vg_fix_add(v,a,p) || !vg_wire_str(v,(uint32_t)p))return false;}
        }else if(f->kind==VG_BYTES || f->kind==VG_STRUCT){
            if(!count || count>VG_MAX_ARRAY || !f->elem || !vg_claim(v,(uint32_t)dst,(uint32_t)count*f->elem))return false;
            if(f->kind==VG_STRUCT){const struct vg_type *u=vg_type_id(f->sid);uint16_t c[VG_MAX_DEPTH];if(!u || u->size!=f->elem)return false;
                for(unsigned k=0;k<count;++k)if(!vg_scan(v,(uint32_t)dst+k*u->size,u,false,u->id,c,0,depth+1))return false;}
        }else return false;
    }
    return true;
}
static inline bool vg_validate(const struct vg_command *cmd,const uint64_t *a,unsigned argc,
                               const uint8_t *p,uint32_t plen,struct vg_plan *plan) {
    if(!cmd || !a || argc!=cmd->argc || !p || plen<16 || plen>VG_DATA_MAX+8 || vg_get(p,4)!=VG_MAGIC || vg_get(p+4,4)!=plen-8)return false;
    memset(plan,0,sizeof(*plan));struct vg_check v={p+8,plen-8,plan};
    if(vg_get(v.d,8)!=0)return false;
    for(unsigned k=0;k<argc;++k){const struct vg_arg *t=cmd->a+k;uint64_t off=a[k];
        if(t->kind==VG_SCALAR)continue;
        if(t->kind==VG_NULL){if(off)return false;continue;}
        if(!off && t->optional)continue;
        if(off>=v.len || off<8)return false;
        if(t->kind==VG_OUT_HANDLE){if(!vg_claim(&v,(uint32_t)off,8))return false;continue;}
        const struct vg_type *u=vg_type_id(t->sid);uint16_t chain[VG_MAX_DEPTH];
        if(!u || !vg_claim(&v,(uint32_t)off,u->size) || !vg_scan(&v,(uint32_t)off,u,t->kind==VG_OUT,u->id,chain,0,0))return false;
    }
    return true;
}
#endif
