/* SPDX-License-Identifier: MIT */
#include "drivers/GPU/gpu_vk_descriptors.h"
#include "drivers/GPU/gpu_vk_resources.h"
#include "drivers/GPU/gpu_core.h"
#include "drivers/GPU/mesa.h"
#include "drivers/GPU/mesa_vk_defs.h"
#include "drivers/GPU/mesa_vk_uapi.h"
#include "components/RMI/rmi.h"
#include <stddef.h>
#include <string.h>
#define DESC_LAYOUTS 8u
#define DESC_POOLS 8u
#define DESC_SETS 32u
#define DESC_MASK ((1u<<RMI_VK_DESC_MAX_BINDINGS)-1u)
#define DESC_TIMEOUT 5000
struct basis {int owner;int64_t session,token;uint64_t device,native;};
struct dlayout {struct basis b;uint32_t vertex,fragment,refs;};
struct dpool {struct basis b;uint32_t max_sets,max_descriptors,flags,sets,descriptors;};
struct dset {struct basis b;int64_t layout,pool;uint32_t refs,bound;int64_t buffers[RMI_VK_DESC_MAX_BINDINGS];};
static struct dlayout layouts[DESC_LAYOUTS];
static struct dpool pools[DESC_POOLS];
static struct dset sets[DESC_SETS];
static int64_t serial=0x4000000000000000LL;
static unsigned bits(uint32_t n){unsigned c=0;while(n){c+=n&1;n>>=1;}return c;}
static int err(int r){switch(r){case GPU_OK:return RMI_OK;case GPU_ERR_BUSY:return RMI_ERR_BUSY;case GPU_ERR_NOMEM:return RMI_ERR_NOMEM;case GPU_ERR_TIMEOUT:return RMI_ERR_TIMEOUT;case GPU_ERR_STATE:return RMI_ERR_NOENT;case GPU_ERR_PARAM:return RMI_ERR_INVAL;case GPU_ERR_UNSUPPORTED:return RMI_ERR_NOIMPL;default:return RMI_ERR_IO;}}
static int enter(int owner,int64_t session,struct gpu_vk_session_view *v){return err(gpu_vk_session_enter(owner,session,v));}
static int leave(int r,bool uncertain){if(uncertain)gpu_vk_session_poison();gpu_vk_session_leave();return r;}
static bool match(const struct basis *b,const struct gpu_vk_session_view *v,int64_t token){return token>0&&b->token==token&&b->owner==v->owner&&b->session==v->session&&b->device==v->device;}
static struct basis basis(const struct gpu_vk_session_view *v,uint64_t native){return (struct basis){.owner=v->owner,.session=v->session,.token=++serial,.device=v->device,.native=native};}
static struct dlayout *layout(const struct gpu_vk_session_view *v,int64_t token){for(unsigned i=0;i<DESC_LAYOUTS;++i)if(match(&layouts[i].b,v,token))return &layouts[i];return NULL;}
static struct dpool *pool(const struct gpu_vk_session_view *v,int64_t token){for(unsigned i=0;i<DESC_POOLS;++i)if(match(&pools[i].b,v,token))return &pools[i];return NULL;}
static struct dset *set(const struct gpu_vk_session_view *v,int64_t token){for(unsigned i=0;i<DESC_SETS;++i)if(match(&sets[i].b,v,token))return &sets[i];return NULL;}
static int run(struct mesa_dc *d,bool result,void *out,uint32_t len,bool *uncertain){
    uint64_t native=0;int r=mesa_dc_run(d,&native,1,out,len,DESC_TIMEOUT);mesa_dc_free(d);
    if(r){*uncertain=true;return err(r);}
    if(!result||(int32_t)native==VK_SUCCESS)return RMI_OK;
    switch((int32_t)native){case -1:case -2:return RMI_ERR_NOMEM;case -4:*uncertain=true;return RMI_ERR_IO;case -1000069000:case -12:return RMI_ERR_NOSPACE;default:return RMI_ERR_IO;}
}
static int destroy(const char *name,uint64_t dev,uint64_t obj,bool *uncertain){
    struct mesa_dc *d=mesa_dc_new();if(!d)return RMI_ERR_NOMEM;
    if(mesa_dc_call(d,name,3,(uint64_t[]){dev,obj,0},0,0)<0){mesa_dc_free(d);return RMI_ERR_NOMEM;}
    return run(d,false,NULL,0,uncertain);
}
int gpu_vk_descriptor_layout_create(int owner,int64_t session,uint32_t vertex,uint32_t fragment,int64_t *token){
    uint32_t mask=vertex|fragment;if(!mask||(mask&~DESC_MASK)||!token)return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    unsigned slot=0;while(slot<DESC_LAYOUTS&&layouts[slot].b.token)slot++;
    if(slot==DESC_LAYOUTS||serial==INT64_MAX)return leave(RMI_ERR_NOSPACE,false);
    VkDescriptorSetLayoutBinding bindings[RMI_VK_DESC_MAX_BINDINGS]={0};uint32_t n=0;
    for(uint32_t i=0;i<RMI_VK_DESC_MAX_BINDINGS;++i)if(mask&(1u<<i)){
        bindings[n++]=(VkDescriptorSetLayoutBinding){.binding=i,.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .descriptorCount=1,.stageFlags=((vertex&(1u<<i))?VK_SHADER_STAGE_VERTEX_BIT:0)|
                ((fragment&(1u<<i))?VK_SHADER_STAGE_FRAGMENT_BIT:0)};
    }
    VkDescriptorSetLayoutCreateInfo info={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,.bindingCount=n};
    struct mesa_dc *d=mesa_dc_new();if(!d)return leave(RMI_ERR_NOMEM,false);
    uint32_t b=mesa_dc_in(d,bindings,n*sizeof(*bindings)),i=mesa_dc_in(d,&info,sizeof(info)),o=mesa_dc_out(d,8);
    mesa_dc_fix(d,i+offsetof(VkDescriptorSetLayoutCreateInfo,pBindings),b);
    if(mesa_dc_call(d,"vkCreateDescriptorSetLayout",4,(uint64_t[]){v.device,i,0,o},10,0)<0){mesa_dc_free(d);return leave(RMI_ERR_NOMEM,false);}
    uint64_t native=0;bool uncertain=false;r=run(d,true,&native,8,&uncertain);
    if(!r&&!native){r=RMI_ERR_IO;uncertain=true;}if(r)return leave(r,uncertain);
    layouts[slot]=(struct dlayout){.b=basis(&v,native),.vertex=vertex,.fragment=fragment};
    *token=layouts[slot].b.token;return leave(RMI_OK,false);
}
int gpu_vk_descriptor_layout_destroy(int owner,int64_t session,int64_t token){
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    struct dlayout *l=layout(&v,token);if(!l)return leave(RMI_ERR_NOENT,false);
    if(l->refs)return leave(RMI_ERR_BUSY,false);
    bool uncertain=false;r=destroy("vkDestroyDescriptorSetLayout",v.device,l->b.native,&uncertain);
    if(!r)memset(l,0,sizeof(*l));
    return leave(r,uncertain);
}
int gpu_vk_descriptor_pool_create(int owner,int64_t session,uint32_t max_sets,uint32_t descriptors,uint32_t flags,int64_t *token){
    if(!token||!max_sets||max_sets>DESC_SETS||!descriptors||descriptors>DESC_SETS*RMI_VK_DESC_MAX_BINDINGS||
        (flags&~VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT))return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    unsigned slot=0;while(slot<DESC_POOLS&&pools[slot].b.token)slot++;
    if(slot==DESC_POOLS||serial==INT64_MAX)return leave(RMI_ERR_NOSPACE,false);
    VkDescriptorPoolSize ps={.type=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.descriptorCount=descriptors};
    VkDescriptorPoolCreateInfo info={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,.flags=flags,.maxSets=max_sets,.poolSizeCount=1};
    struct mesa_dc *d=mesa_dc_new();if(!d)return leave(RMI_ERR_NOMEM,false);
    uint32_t b=mesa_dc_in(d,&ps,sizeof(ps)),i=mesa_dc_in(d,&info,sizeof(info)),o=mesa_dc_out(d,8);
    mesa_dc_fix(d,i+offsetof(VkDescriptorPoolCreateInfo,pPoolSizes),b);
    if(mesa_dc_call(d,"vkCreateDescriptorPool",4,(uint64_t[]){v.device,i,0,o},10,0)<0){mesa_dc_free(d);return leave(RMI_ERR_NOMEM,false);}
    uint64_t native=0;bool uncertain=false;r=run(d,true,&native,8,&uncertain);
    if(!r&&!native){r=RMI_ERR_IO;uncertain=true;}if(r)return leave(r,uncertain);
    pools[slot]=(struct dpool){.b=basis(&v,native),.max_sets=max_sets,.max_descriptors=descriptors,.flags=flags};
    *token=pools[slot].b.token;return leave(RMI_OK,false);
}
static void forget_set(const struct gpu_vk_session_view *v,struct dset *s){
    for(unsigned i=0;i<RMI_VK_DESC_MAX_BINDINGS;++i)if(s->buffers[i])gpu_vk_resource_buffer_unref_locked(v,s->buffers[i]);
    struct dlayout *l=layout(v,s->layout);struct dpool *p=pool(v,s->pool);
    if(l){if(l->refs)l->refs--;if(p){p->sets--;p->descriptors-=bits(l->vertex|l->fragment);}}
    memset(s,0,sizeof(*s));
}
int gpu_vk_descriptor_pool_destroy(int owner,int64_t session,int64_t token){
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    struct dpool *p=pool(&v,token);if(!p)return leave(RMI_ERR_NOENT,false);
    for(unsigned i=0;i<DESC_SETS;++i)if(sets[i].pool==token&&sets[i].refs)return leave(RMI_ERR_BUSY,false);
    bool uncertain=false;r=destroy("vkDestroyDescriptorPool",v.device,p->b.native,&uncertain);
    if(!r){for(unsigned i=0;i<DESC_SETS;++i)if(sets[i].pool==token)forget_set(&v,&sets[i]);memset(p,0,sizeof(*p));}
    return leave(r,uncertain);
}
int gpu_vk_descriptor_sets_allocate(int owner,int64_t session,int64_t pt,const int64_t *lt,uint32_t n,int64_t *tokens){
    if(!n||n>RMI_VK_DESC_MAX_SETS||!lt||!tokens)return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    struct dpool *p=pool(&v,pt);if(!p)return leave(RMI_ERR_NOENT,false);
    if(n>p->max_sets-p->sets || serial>INT64_MAX-(int64_t)n)return leave(RMI_ERR_NOSPACE,false);
    struct dlayout *l[RMI_VK_DESC_MAX_SETS];uint64_t native[RMI_VK_DESC_MAX_SETS];unsigned slot[RMI_VK_DESC_MAX_SETS],ns=0,needed=0;
    for(unsigned i=0;i<DESC_SETS&&ns<n;++i)if(!sets[i].b.token)slot[ns++]=i;
    if(ns<n)return leave(RMI_ERR_NOSPACE,false);
    for(unsigned i=0;i<n;++i){l[i]=layout(&v,lt[i]);if(!l[i])return leave(RMI_ERR_NOENT,false);native[i]=l[i]->b.native;needed+=bits(l[i]->vertex|l[i]->fragment);}
    if(needed>p->max_descriptors-p->descriptors)return leave(RMI_ERR_NOSPACE,false);
    VkDescriptorSetAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,.descriptorPool=p->b.native,.descriptorSetCount=n};
    struct mesa_dc *d=mesa_dc_new();if(!d)return leave(RMI_ERR_NOMEM,false);
    uint32_t b=mesa_dc_in(d,native,n*8),i=mesa_dc_in(d,&ai,sizeof(ai)),o=mesa_dc_out(d,n*8);
    mesa_dc_fix(d,i+offsetof(VkDescriptorSetAllocateInfo,pSetLayouts),b);
    if(mesa_dc_call(d,"vkAllocateDescriptorSets",3,(uint64_t[]){v.device,i,o},6,0)<0){mesa_dc_free(d);return leave(RMI_ERR_NOMEM,false);}
    memset(native,0,sizeof(native));bool uncertain=false;r=run(d,true,native,n*8,&uncertain);
    if(r)return leave(r,uncertain);
    for(unsigned j=0;j<n;++j)if(!native[j])return leave(RMI_ERR_IO,true);
    for(unsigned j=0;j<n;++j){sets[slot[j]]=(struct dset){.b=basis(&v,native[j]),.layout=lt[j],.pool=pt};
        l[j]->refs++;tokens[j]=sets[slot[j]].b.token;}
    p->sets+=n;p->descriptors+=needed;return leave(RMI_OK,false);
}
int gpu_vk_descriptor_sets_free(int owner,int64_t session,int64_t pt,const int64_t *tokens,uint32_t n){
    if(n>RMI_VK_DESC_MAX_SETS||(!tokens&&n))return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    struct dpool *p=pool(&v,pt);if(!p)return leave(RMI_ERR_NOENT,false);
    if(!(p->flags&VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT))return leave(RMI_ERR_INVAL,false);
    struct dset *s[RMI_VK_DESC_MAX_SETS];uint64_t native[RMI_VK_DESC_MAX_SETS];unsigned m=0;
    for(unsigned i=0;i<n;++i){if(!tokens[i])continue;struct dset *x=set(&v,tokens[i]);if(!x||x->pool!=pt)return leave(RMI_ERR_NOENT,false);
        if(x->refs)return leave(RMI_ERR_BUSY,false);
        for(unsigned j=0;j<m;++j)if(s[j]==x)return leave(RMI_ERR_INVAL,false);
        s[m]=x;native[m++]=x->b.native;}
    if(!m)return leave(RMI_OK,false);
    struct mesa_dc *d=mesa_dc_new();if(!d)return leave(RMI_ERR_NOMEM,false);
    uint32_t b=mesa_dc_in(d,native,m*8);
    if(mesa_dc_call(d,"vkFreeDescriptorSets",4,(uint64_t[]){v.device,p->b.native,m,b},8,0)<0){mesa_dc_free(d);return leave(RMI_ERR_NOMEM,false);}
    bool uncertain=false;r=run(d,true,NULL,0,&uncertain);
    if(!r)for(unsigned j=0;j<m;++j)forget_set(&v,s[j]);
    return leave(r,uncertain);
}
int gpu_vk_descriptor_update(int owner,int64_t session,const struct rmi_vk_descriptor_write *w,uint32_t n){
    if(n>RMI_VK_DESC_MAX_WRITES||(!w&&n))return RMI_ERR_INVAL;
    struct gpu_vk_session_view v;int r=enter(owner,session,&v);if(r)return r;
    if(!n)return leave(RMI_OK,false);
    VkPhysicalDeviceProperties p={0};
    struct mesa_dc *d=mesa_dc_new();if(!d)return leave(RMI_ERR_NOMEM,false);
    uint32_t o=mesa_dc_out(d,sizeof(p));
    if(mesa_dc_call(d,"vkGetPhysicalDeviceProperties",2,(uint64_t[]){v.physical,o},2,0)<0){mesa_dc_free(d);return leave(RMI_ERR_NOMEM,false);}
    bool uncertain=false;r=run(d,false,&p,sizeof(p),&uncertain);if(r)return leave(r,uncertain);
    uint64_t align=p.limits.minUniformBufferOffsetAlignment;
    if(!align||(align&(align-1))||p.limits.maxUniformBufferRange<RMI_VK_DESC_RANGE)return leave(RMI_ERR_IO,true);
    struct dset *s[RMI_VK_DESC_MAX_WRITES];VkDescriptorBufferInfo bi[RMI_VK_DESC_MAX_WRITES]={0};
    VkWriteDescriptorSet native[RMI_VK_DESC_MAX_WRITES]={0};unsigned got=0;
    for(unsigned i=0;i<n;++i){
        if(w[i].binding>=RMI_VK_DESC_MAX_BINDINGS||w[i].reserved||w[i].offset%align){r=RMI_ERR_INVAL;goto rollback;}
        s[i]=set(&v,w[i].set);if(!s[i]){r=RMI_ERR_NOENT;goto rollback;}
        if(s[i]->refs){r=RMI_ERR_BUSY;goto rollback;}
        struct dlayout *l=layout(&v,s[i]->layout);
        if(!l||!((l->vertex|l->fragment)&(1u<<w[i].binding))){r=RMI_ERR_INVAL;goto rollback;}
        for(unsigned j=0;j<i;++j)if(s[j]==s[i]&&w[j].binding==w[i].binding){r=RMI_ERR_INVAL;goto rollback;}
        uint64_t buf=0;r=gpu_vk_resource_buffer_ref_locked(&v,w[i].buffer,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,w[i].offset,RMI_VK_DESC_RANGE,&buf);
        if(r)goto rollback;
        got++;
        bi[i]=(VkDescriptorBufferInfo){.buffer=buf,.offset=w[i].offset,.range=RMI_VK_DESC_RANGE};
        native[i]=(VkWriteDescriptorSet){.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=s[i]->b.native,.dstBinding=w[i].binding,
            .descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER};
    }
    d=mesa_dc_new();if(!d){r=RMI_ERR_NOMEM;goto rollback;}
    uint32_t b=mesa_dc_in(d,bi,n*sizeof(*bi)),i=mesa_dc_in(d,native,n*sizeof(*native));
    for(unsigned j=0;j<n;++j)mesa_dc_fix(d,i+j*sizeof(*native)+offsetof(VkWriteDescriptorSet,pBufferInfo),b+j*sizeof(*bi));
    if(mesa_dc_call(d,"vkUpdateDescriptorSets",5,(uint64_t[]){v.device,n,i,0,0},4,0)<0){mesa_dc_free(d);r=RMI_ERR_NOMEM;goto rollback;}
    r=run(d,false,NULL,0,&uncertain);if(r)goto rollback;
    for(unsigned j=0;j<n;++j){unsigned binding=w[j].binding;int64_t previous=s[j]->buffers[binding];
        s[j]->buffers[binding]=w[j].buffer;s[j]->bound|=1u<<binding;
        if(previous)gpu_vk_resource_buffer_unref_locked(&v,previous);}
    return leave(RMI_OK,false);
rollback:
    for(unsigned i=0;i<got;++i)gpu_vk_resource_buffer_unref_locked(&v,w[i].buffer);
    return leave(r,uncertain);
}
int gpu_vk_descriptor_layout_ref_locked(const struct gpu_vk_session_view *v,int64_t token,uint64_t *native,uint32_t *mask,uint32_t *vertex,uint32_t *fragment){
    struct dlayout *l=layout(v,token);if(!l)return RMI_ERR_NOENT;
    if(!native||!mask||!vertex||!fragment||l->refs==UINT32_MAX)return RMI_ERR_INVAL;
    l->refs++;*native=l->b.native;*vertex=l->vertex;*fragment=l->fragment;*mask=l->vertex|l->fragment;return RMI_OK;
}
void gpu_vk_descriptor_layout_unref_locked(const struct gpu_vk_session_view *v,int64_t token){struct dlayout *l=layout(v,token);if(l&&l->refs)l->refs--;}
int gpu_vk_descriptor_set_ref_locked(const struct gpu_vk_session_view *v,int64_t token,int64_t lt,uint64_t *native,uint32_t *bound_mask){
    struct dset *s=set(v,token);struct dlayout *l=layout(v,lt);
    if(!s||!l||s->layout!=lt)return RMI_ERR_NOENT;
    if(!native||!bound_mask||s->refs==UINT32_MAX||s->bound!=(l->vertex|l->fragment))return RMI_ERR_INVAL;
    s->refs++;*native=s->b.native;*bound_mask=s->bound;return RMI_OK;
}
void gpu_vk_descriptor_set_unref_locked(const struct gpu_vk_session_view *v,int64_t token){struct dset *s=set(v,token);if(s&&s->refs)s->refs--;}
#include "gpu_vk_mixed.inc"
bool gpu_vk_descriptors_drop(int owner,int64_t session,bool host){
    bool uncertain=false;
    host=mixed_drop(owner,session,host,&uncertain);
    for(unsigned i=0;i<DESC_POOLS;++i){struct dpool *p=&pools[i];if(!p->b.token||p->b.owner!=owner||p->b.session!=session)continue;
        struct gpu_vk_session_view v={.owner=owner,.session=session,.device=p->b.device};
        for(unsigned j=0;j<DESC_SETS;++j)if(sets[j].pool==p->b.token&&sets[j].refs)host=false;
        if(host&&destroy("vkDestroyDescriptorPool",v.device,p->b.native,&uncertain))host=false;
        for(unsigned j=0;j<DESC_SETS;++j)if(sets[j].pool==p->b.token)forget_set(&v,&sets[j]);
        memset(p,0,sizeof(*p));
    }
    for(unsigned i=0;i<DESC_LAYOUTS;++i){struct dlayout *l=&layouts[i];if(!l->b.token||l->b.owner!=owner||l->b.session!=session)continue;
        if(host&&(l->refs||destroy("vkDestroyDescriptorSetLayout",l->b.device,l->b.native,&uncertain)))host=false;
        memset(l,0,sizeof(*l));
    }
    return host&&!uncertain;
}
