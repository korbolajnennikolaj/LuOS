/* SPDX-License-Identifier: MIT */
/* Separate from luosValidateShaderSpirv's historical vec4-only profile.
 * No unvalidated binary reaches the driver. Khronos validates the original,
 * then its robust-access optimizer clamps private/buffer indices. We validate
 * the exact transformed module again, enforce an expanded finite control-flow budget
 * and reflect the resources which MUST match the pipeline before drawing. */
#include "../rmi/libc/include/rmi/vk_bounded_wire.h"
#define kDefaultMaxIdBound luos_bounded_header_default_id_bound
#include <spirv-tools/libspirv.h>
#undef kDefaultMaxIdBound
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#define B_IDS 8192u
/* Unrolled 4x4 luminance metering uses 322 forward-only basic blocks.
 * Instruction, ID, local-storage and call expansion quotas stay unchanged. */
#define B_BLOCKS LUOS_BOUNDED_BLOCKS
#define B_FUNCS 32u
#define B_INST 8192u
#define B_LOCAL 16384u
#define B_MEMBERS 512u
enum { O_VOID=19,O_BOOL=20,O_INT=21,O_FLOAT=22,O_VEC=23,O_MAT=24,O_IMAGE=25,O_SAMPLE=27,O_ARRAY=28,
       O_RUNTIME=29,O_STRUCT=30,O_PTR=32,O_FUN_TYPE=33,O_CONST=43,O_FUNC=54,O_PARAM=55,O_END=56,O_CALL=57,
       O_VAR=59,O_LOAD=61,O_STORE=62,O_ACCESS=65,O_INACCESS=66,O_DEC=71,O_MEMBER=72,O_LABEL=248 };
enum { S_SAMPLER=0,S_INPUT=1,S_UNIFORM=2,S_OUTPUT=3,S_PRIVATE=6,S_LOCAL=7,S_PUSH=9,S_SSBO=12 };
enum { DEC_BLOCK=2,DEC_BUFFER=3,DEC_ARRAY_STRIDE=6,DEC_BUILTIN=11,DEC_FLAT=14,DEC_LOCATION=30,DEC_BINDING=33,DEC_SET=34,DEC_OFFSET=35 };
struct b_id {uint32_t off,type;uint16_t op,wc;int16_t fn;uint16_t dec;uint32_t location,set,binding,builtin,stride;};
struct b_member {uint32_t id,member;uint32_t offset,matrix_stride,builtin_kind;bool has_offset,builtin;};
struct b_func {uint32_t id,words,total;uint16_t calls[B_FUNCS];};
struct b_loop {uint32_t start,end,back,pre,head,weight;};
struct b_pass {unsigned nl;struct b_loop loop[8];const uint32_t *w;size_t size,cursor;uint32_t features,bound,entry,stage,blocks,nf,nm,extent_steps;
    struct b_id *id;struct b_member member[B_MEMBERS];struct b_func f[B_FUNCS];};
enum { D_LOC=1,D_SET=2,D_BIND=4,D_BI=8,D_FLAT=16,D_BLOCK=32,D_BUFFER=64,D_STRIDE=128 };
static struct b_member *member(struct b_pass *p,uint32_t id,uint32_t m,bool make){
    for(unsigned i=0;i<p->nm;i++)if(p->member[i].id==id&&p->member[i].member==m)return p->member+i;
    if(!make||p->nm==B_MEMBERS)return NULL;
    struct b_member *x=p->member+p->nm++;x->id=id;x->member=m;return x;
}
static spv_result_t collect(void *ctx,const spv_parsed_instruction_t *i){
    struct b_pass *p=ctx;unsigned off=p->cursor,n=i->num_words;const uint32_t *a=p->w+off;
    if(!n||p->cursor+n>p->size)return SPV_ERROR_INVALID_BINARY;p->cursor+=n;
    if(i->result_id){if(i->result_id>=p->bound||i->type_id>=p->bound)return SPV_ERROR_INVALID_ID;
        struct b_id *x=p->id+i->result_id;if(x->wc)return SPV_ERROR_INVALID_ID;
        x->off=off;x->op=i->opcode;x->wc=n;x->type=i->type_id;
        if(i->opcode==O_FUNC){if(p->nf==B_FUNCS)return SPV_ERROR_INVALID_BINARY;
            x->fn=(int16_t)p->nf;p->f[p->nf++].id=i->result_id;}
    }
    if(i->opcode==O_LABEL&&++p->blocks>B_BLOCKS)return SPV_ERROR_INVALID_BINARY;
    if(i->opcode==O_DEC){
        if(n<3||a[1]>=p->bound)return SPV_ERROR_INVALID_BINARY;struct b_id *x=p->id+a[1];
        unsigned mask=0;uint32_t *dest=NULL;
        switch(a[2]){case DEC_LOCATION:mask=D_LOC;dest=&x->location;break;case DEC_SET:mask=D_SET;dest=&x->set;break;
        case DEC_BINDING:mask=D_BIND;dest=&x->binding;break;case DEC_BUILTIN:mask=D_BI;dest=&x->builtin;break;
        case DEC_ARRAY_STRIDE:mask=D_STRIDE;dest=&x->stride;break;case DEC_FLAT:mask=D_FLAT;break;
        case DEC_BLOCK:mask=D_BLOCK;break;case DEC_BUFFER:mask=D_BUFFER;break;
        case 0:case 24:case 25:return SPV_SUCCESS; /* RelaxedPrecision, NonWritable, NonReadable */
        default:return SPV_ERROR_INVALID_BINARY;}
        if((dest?n!=4:n!=3)||(x->dec&mask))return SPV_ERROR_INVALID_BINARY;x->dec|=mask;if(dest)*dest=a[3];
    }else if(i->opcode==O_MEMBER){
        if(n<4||a[1]>=p->bound||a[2]>=32)return SPV_ERROR_INVALID_BINARY;
        struct b_member *m=member(p,a[1],a[2],true);if(!m)return SPV_ERROR_INVALID_BINARY;
        switch(a[3]){
        case DEC_OFFSET:if(n!=5||m->has_offset)return SPV_ERROR_INVALID_BINARY;m->has_offset=true;m->offset=a[4];break;
        case 7:if(n!=5||!a[4]||a[4]>4096||m->matrix_stride)return SPV_ERROR_INVALID_BINARY;m->matrix_stride=a[4];break;
        case DEC_BUILTIN:if(n!=5||a[4]>4)return SPV_ERROR_INVALID_BINARY;m->builtin=true;m->builtin_kind=a[4];break;
        case 0:case 5:case 24:case 25:if(n!=4)return SPV_ERROR_INVALID_BINARY;break;
        default:return SPV_ERROR_INVALID_BINARY;}
    }
    return SPV_SUCCESS;
}
static uint32_t scalar(const struct b_pass *p,uint32_t id){
    if(!id||id>=p->bound)return 0;
    const struct b_id *x=p->id+id;const uint32_t *a=p->w+x->off;
    if(x->op==O_FLOAT&&a[2]==32)return 1;if(x->op==O_INT&&a[2]==32)return a[3]?2:3;return 0;
}
static uint32_t shape(const struct b_pass *p,uint32_t t){
    if(!t||t>=p->bound)return 0;const struct b_id *x=p->id+t;const uint32_t *a=p->w+x->off;
    uint32_t s=scalar(p,t);if(s)return s|16;
    if(x->op==O_VEC&&a[3]>=2&&a[3]<=4&&(s=scalar(p,a[2])))return s|(a[3]<<4);return 0;
}
static uint32_t extent(struct b_pass *p,uint32_t t,bool layout,uint32_t stride,unsigned depth){
    if(!t||t>=p->bound||depth>=12||++p->extent_steps>131072)return 0;
    const struct b_id *x=p->id+t;const uint32_t *a=p->w+x->off;uint64_t size=0;
    switch(x->op){
    case O_BOOL:size=4;break;
    case O_INT:case O_FLOAT:if(scalar(p,t))size=4;break;
    case O_VEC:if(a[3]>=2&&a[3]<=4&&extent(p,a[2],false,0,depth+1)==4)size=4*a[3];break;
    case O_MAT:{
        uint32_t col=extent(p,a[2],layout,0,depth+1);
        if(!col||a[3]<2||a[3]>4||(layout&&(!stride||stride<col)))break;
        size=(uint64_t)(stride?stride:col)*(a[3]-1)+col;break;}
    case O_ARRAY:{
        if(a[3]>=p->bound)break;const struct b_id *k=p->id+a[3];if(k->op!=O_CONST||k->wc!=4)break;
        uint32_t count=p->w[k->off+3],el=extent(p,a[2],layout,stride,depth+1);
        if(!el||!count||count>4096||(layout&&(!(x->dec&D_STRIDE)||x->stride<el)))break;
        size=(uint64_t)((x->dec&D_STRIDE)?x->stride:el)*(count-1)+el;break;}
    case O_STRUCT:
        if(x->wc<3||x->wc-2>32)return 0;
        for(unsigned i=0;i<(unsigned)x->wc-2;i++){
            struct b_member *m=member(p,t,i,false);if(layout&&(!m||!m->has_offset))return 0;
            uint32_t el=extent(p,a[2+i],layout,m?m->matrix_stride:0,depth+1);if(!el)return 0;
            uint64_t position=(m&&m->has_offset)?m->offset:((size+15)&~(uint64_t)15);
            if(layout&&position<size)return 0;uint64_t end=position+el;if(end>size)size=end;
        }break;
    default:break;
    }
    return size<=65536?(uint32_t)size:0;
}
/* Prefix members have bounded, nonoverlapping explicit layouts. Exactly
 * one final runtime array is permitted. min_size includes the prefix and
 * one complete element so robust indexing has a valid last element. */
static uint32_t storage_extent(struct b_pass *p,uint32_t t,uint32_t *stride){
    if(!(p->features&LUOS_SHADER_READONLY_BUFFER)||!t||t>=p->bound)return 0;
    const struct b_id *block=p->id+t;const uint32_t *a=p->w+block->off;
    if(block->op!=O_STRUCT||!(block->dec&D_BUFFER)||(block->dec&D_BLOCK)||block->wc<3||block->wc>34)return 0;
    unsigned last=block->wc-3;uint32_t end=0;
    uint32_t last_type=a[2+last];if(!last_type||last_type>=p->bound)return 0;
    if(p->id[last_type].op!=O_RUNTIME){*stride=0;return extent(p,t,true,0,0);}

    for(unsigned j=0;j<=last;j++){
        struct b_member *m=member(p,t,j,false);uint32_t id=a[2+j];
        if(!m||!m->has_offset||m->offset<end||m->offset>65536||!id||id>=p->bound)return 0;
        if(j<last){uint32_t sz=extent(p,id,true,m->matrix_stride,0);
            if(!sz||sz>65536-m->offset)return 0;end=m->offset+sz;continue;}
        const struct b_id *tail=p->id+id;const uint32_t *ar=p->w+tail->off;
        if(m->matrix_stride||tail->op!=O_RUNTIME||!(tail->dec&D_STRIDE)||
           !tail->stride||tail->stride>4096||tail->stride%4||m->offset%4)return 0;
        uint32_t el=extent(p,ar[2],true,0,0);if(!el||el>tail->stride)return 0;
        *stride=tail->stride;return m->offset+tail->stride;
    }
    return 0;
}
static bool literal(const uint32_t *p,unsigned words,const char *text){
    size_t n=strlen(text)+1;return words*4>=n&&memcmp(p,text,n)==0;
}
#include "mesa_bounded_loops.inc"
static bool branch_forward(const struct b_pass *p,uint32_t target,size_t at){
    if(target>=p->bound||p->id[target].op!=O_LABEL)return false;
    if(p->id[target].off>at)return true;
    for(unsigned i=0;i<p->nl;i++)if(at==p->loop[i].back&&target==p->loop[i].head)return true;
    return false;
}
static bool safe_op(uint16_t op){
    switch(op){
    case 0:case 3:case 4:case 5:case 6:case 7:case 8:case 11:case 12:case 14:case 15:case 16:case 17:
    case O_VOID:case O_BOOL:case O_INT:case O_FLOAT:case O_VEC:case O_MAT:case O_IMAGE:case O_SAMPLE:case O_ARRAY:
    case O_RUNTIME:case 68:case O_STRUCT:case O_PTR:case O_FUN_TYPE:case 41:case 42:case O_CONST:case 44:case 46:
    case O_FUNC:case O_PARAM:case O_END:case O_CALL:case O_VAR:case O_LOAD:case O_STORE:case O_ACCESS:case O_INACCESS:
    case O_DEC:case O_MEMBER:case 79:case 80:case 81:case 82:case 83:case 84:case 87:case 88:case 89:case 90:case 95:case 96:case 100:
    case 103:case 104:case 109:case 110:case 111:case 112:case 113:case 114:case 115:case 124:
    case 126:case 127:case 128:case 129:case 130:case 131:case 132:case 133:case 134:case 135:case 136:
    case 137:case 138:case 139:case 140:case 141:case 142:case 143:case 144:case 145:case 146:case 147:case 148:
    case 154:case 155:case 156:case 157:case 164:case 165:case 166:case 167:case 168:case 169:
    case 170:case 171:case 172:case 173:case 174:case 175:case 176:case 177:case 178:case 179:
    case 180:case 181:case 182:case 183:case 184:case 185:case 186:case 187:case 188:case 189:
    case 190:case 191:case 194:case 195:case 196:case 197:case 198:case 199:case 200:case 207:case 208:case 209:
    case 245:case 246:case 247:case O_LABEL:case 249:case 250:case 251:case 252:case 253:case 254:case 317:case 330:return true;
    default:return false;
    }
}
static bool storage_ok(uint32_t s){return s==S_SAMPLER||s==S_INPUT||s==S_UNIFORM||s==S_OUTPUT||s==S_PRIVATE||s==S_LOCAL||s==S_PUSH;}
static bool resource(struct b_pass *p,struct luos_shader_info *out,uint32_t id,uint32_t storage,uint32_t t){
    struct b_id *x=p->id+id,*type=p->id+t;const uint32_t *a=p->w+type->off;
    if(storage==S_LOCAL||storage==S_PRIVATE)return true;
    if(storage==S_INPUT||storage==S_OUTPUT){
        if(x->dec&D_BI){
            /* Input may use exactly the vertex/instance index and finite fixed-function fragment values. */
            if(storage==S_INPUT)return (p->stage==1&&(x->builtin==42||x->builtin==43)) ||
                (p->stage==16&&(x->builtin==15||x->builtin==17));
            return p->stage==1&&x->builtin<=1;
        }
        if(type->op==O_STRUCT&&(type->dec&D_BLOCK)&&storage==S_OUTPUT&&p->stage==1){
            for(unsigned i=0;i<(unsigned)type->wc-2;i++){struct b_member *m=member(p,t,i,false);if(!m||!m->builtin)return false;}return true;
        }
        if(!(x->dec&D_LOC)||x->location>=LUOS_BOUNDED_IO)return false;
        /* A 32-bit matrix vertex attribute consumes one location per
         * column. Require every column in the real Vk vertex layout and
         * reject overlaps, overflow and any non-vector column type. */
        if(type->op==O_MAT){
            if(storage!=S_INPUT||p->stage!=1||type->wc!=4||a[3]<2||a[3]>4||
               x->dec&D_FLAT||x->location>LUOS_BOUNDED_IO-a[3])return false;
            uint32_t column=shape(p,a[2]);
            if((column&15)!=1||column<32)return false;
            for(unsigned i=0;i<a[3];i++)if(out->input[x->location+i])return false;
            for(unsigned i=0;i<a[3];i++)out->input[x->location+i]=column;
            return true;
        }
        uint32_t s=shape(p,t);if(!s)return false;
        uint32_t *slot=(storage==S_INPUT?out->input:out->output)+x->location;
        if(*slot)return false;*slot=s|((x->dec&D_FLAT)?256:0);return true;
    }
    if(storage==S_PUSH){
        if(out->push_bytes||type->op!=O_STRUCT||!(type->dec&D_BLOCK))return false;
        out->push_bytes=extent(p,t,true,0,0);return out->push_bytes&&out->push_bytes<=256;
    }
    if(!(x->dec&D_SET)||!(x->dec&D_BIND)||x->set>=8||x->binding>=256||out->resources==LUOS_BOUNDED_RES)return false;
    for(unsigned i=0;i<out->resources;i++)if(out->resource[i].set==x->set&&out->resource[i].binding==x->binding)return false;
    struct luos_shader_resource r={.set=x->set,.binding=x->binding};
    if(storage==S_SAMPLER){
        if(type->op!=O_SAMPLE||a[2]>=p->bound)return false;
        const struct b_id *im=p->id+a[2];if(im->op!=O_IMAGE)return false;const uint32_t *b=p->w+im->off;
        uint32_t s=scalar(p,b[2]);if(!s||b[3]!=1||b[4]>1||b[5]>1||b[6]||b[7]!=1||b[8])return false;
        r.type=1;r.shape=s|(b[5]<<4)|(b[4]<<5);
    }else if(storage==S_UNIFORM){
        if(type->dec&D_BUFFER){
            r.type=7;r.min_size=storage_extent(p,t,&r.shape);
        }else{
            if(type->op!=O_STRUCT||!(type->dec&D_BLOCK))return false;
            r.type=6;r.min_size=extent(p,t,true,0,0);
        }
        if(!r.min_size)return false;
    }else return false;
    out->resource[out->resources++]=r;return true;
}
#include "mesa_bounded_flow.inc"
static bool inspect(struct b_pass *p,bool final,struct luos_shader_info *out){
    if(!p->nf||!p->blocks||(final&&p->nf!=1))return false;
    int fn=-1;uint32_t insts=0,entries=0,local=0,import=0,cap=0;
    for(size_t at=5;at<p->size;){
        const uint32_t *a=p->w+at;unsigned n=a[0]>>16,op=a[0]&65535;
        if(!n||n>p->size-at||++insts>B_INST||!safe_op(op))return false;
        if(fn>=0)p->f[fn].words++;
        switch(op){
        case 11:if(import||!literal(a+2,n-2,"GLSL.std.450"))return false;import=a[1];break;
        case 12:if(n<6||a[3]!=import||!((a[4]>=1&&a[4]<=34)||(a[4]>=37&&a[4]<=50)||(a[4]==53||a[4]==64)||(a[4]>=66&&a[4]<=72)))return false;break;
        case 14:if(n!=3||a[1]||a[2]!=1)return false;break;
        case 15:if(++entries!=1||n<5||!literal(a+3,n-3,"main")||(a[1]!=0&&a[1]!=4))return false;p->entry=a[2];p->stage=a[1]==0?1:16;break;
        case 16:if(n!=3||a[1]!=p->entry||p->stage!=16||(a[2]!=7&&a[2]!=9))return false;break;
        case 17:if(a[1]!=1&&a[1]!=50)return false;if(a[1]==1)cap++;break;
        case 46:if(n!=3||a[1]>=p->bound||(!shape(p,a[1])&&p->id[a[1]].op!=O_BOOL))return false;break; /* Numeric scalar/vector zero; never a null pointer. */
        case O_INT:case O_FLOAT:if(!scalar(p,a[1]))return false;break;
        case O_RUNTIME:{const struct b_id *ar=p->id+a[1];if(!(p->features&LUOS_SHADER_READONLY_BUFFER)||
            !(ar->dec&D_STRIDE)||!ar->stride||ar->stride>4096||ar->stride%4||!extent(p,a[2],true,0,0))return false;break;}
        case O_STRUCT:if(p->id[a[1]].dec&D_BUFFER){uint32_t stride=0;if(!storage_extent(p,a[1],&stride))return false;break;}
            /* fall through */
        case O_VEC:case O_MAT:case O_ARRAY:if(!extent(p,a[1],false,0,0))return false;break;
        case O_IMAGE:if(n!=9||a[3]!=1||a[4]>1||a[5]>1||a[6]||a[7]!=1||a[8])return false;break;
        case O_PTR:if(!storage_ok(a[2]))return false;break;
        case O_FUNC:if(fn>=0)return false;fn=p->id[a[2]].fn;break;
        case O_END:if(fn<0)return false;fn=-1;break;
        case O_PARAM:if(final)return false;break;
        case O_CALL:{if(final||fn<0||a[3]>=p->bound||p->id[a[3]].op!=O_FUNC)return false;
            unsigned j=(unsigned)p->id[a[3]].fn;if(++p->f[fn].calls[j]>128)return false;break;}
        case O_VAR:{
            if(a[1]>=p->bound||p->id[a[1]].op!=O_PTR||!storage_ok(a[3]))return false;
            uint32_t t=p->w[p->id[a[1]].off+3];if(t>=p->bound)return false;
            if(a[3]==S_PRIVATE||a[3]==S_LOCAL){uint32_t bytes=extent(p,t,false,0,0);if(!bytes||bytes>B_LOCAL-local)return false;local+=bytes;}
            if(final&&!resource(p,out,a[2],a[3],t))return false;break;}
        case 68:{ /* OpArrayLength emitted by the robust-access pass. */
            if(n!=5||a[3]>=p->bound||scalar(p,a[1])!=3)return false;
            struct b_id *var=p->id+a[3];if(var->op!=O_VAR||p->w[var->off+3]!=S_UNIFORM||!var->type||
                var->type>=p->bound||p->id[var->type].op!=O_PTR)return false;
            uint32_t stride=0,t=p->w[p->id[var->type].off+3];if(!storage_extent(p,t,&stride)||!stride||a[4]!=p->id[t].wc-3u)return false;break;}
        case O_LOAD:if(n!=4||p->id[a[1]].op==O_PTR)return false;break;
        case O_STORE:{
            if(n!=3||a[1]>=p->bound)return false;unsigned pt=p->id[a[1]].type;
            if(!pt||pt>=p->bound||p->id[pt].op!=O_PTR)return false;
            unsigned storage=p->w[p->id[pt].off+2];if(storage!=S_LOCAL&&storage!=S_PRIVATE&&storage!=S_OUTPUT)return false;break;}
        /* LOD zero always exists in the view. Coordinates are protected by
         * Vulkan core robustImageAccess enabled on this actual device; do
         * not confuse this with robustBufferAccess. No offsets or samples. */
        case 95:if(!(p->features&LUOS_SHADER_ROBUST_IMAGE)||n!=7||a[5]!=2||a[6]>=p->bound||
            p->id[a[6]].op!=O_CONST||p->id[a[6]].wc!=4||p->w[p->id[a[6]].off+3]!=0)return false;break;
        /* Filtered 2D gather through a reflected combined sampler, no
         * optional offsets or implicit memory reads. A fixed component
         * selects only one of the image's four logical RGBA channels. */
        case 96:if(!(p->features&LUOS_SHADER_ROBUST_IMAGE)||n!=6||a[5]>=p->bound||
            p->id[a[5]].op!=O_CONST||p->id[a[5]].wc!=4||p->w[p->id[a[5]].off+3]>3)return false;break;
        case 103:if(n!=5||a[4]>=p->bound||p->id[a[4]].op!=O_CONST||p->id[a[4]].wc!=4||p->w[p->id[a[4]].off+3]!=0)return false;break;
        case 104:return false; /* unsized/image query without an explicit level */
        case 207:case 208:case 209:if(p->stage!=16)return false;break;
        case 249:if(!branch_forward(p,a[1],at))return false;break;
        case 250:if(!branch_forward(p,a[2],at)||!branch_forward(p,a[3],at))return false;break;
        case 251:if(n>35||!branch_forward(p,a[2],at))return false;for(unsigned i=4;i<n;i+=2)if(!branch_forward(p,a[i],at))return false;break;
        default:break;
        }
        at+=n;
    }
    if(fn>=0||!cap||entries!=1||p->entry>=p->bound||p->id[p->entry].op!=O_FUNC)return false;
    /* Bound inlining expansion before invoking an optimizer pass; reject
     * recursion and mutually recursive or deeply repeated call trees. */
    for(unsigned round=0;round<p->nf;round++){
        bool progress=false;
        for(unsigned i=0;i<p->nf;i++){struct b_func *f=p->f+i;if(f->total)continue;uint64_t total=f->words+1;
            bool ready=true;for(unsigned j=0;j<p->nf;j++)if(f->calls[j]){
                if(!p->f[j].total){ready=false;break;}total+=(uint64_t)f->calls[j]*p->f[j].total;}
            if(ready){if(total>B_INST)return false;f->total=(uint32_t)total;progress=true;}}
        if(!progress)break;
    }
    for(unsigned i=0;i<p->nf;i++)if(!p->f[i].total)return false;
    if(final){if(!check_flow(p))return false;out->version=1;out->words=(uint32_t)p->size;out->stage=p->stage;out->blocks=p->blocks;}
    return true;
}
static bool validated(spv_context ctx,spv_validator_options vo,const uint32_t *words,size_t count,bool final,uint32_t features,struct luos_shader_info *info){
    if(!words||count<6||count>(final?LUOS_BOUNDED_CANON_WORDS:LUOS_BOUNDED_WORDS)||words[0]!=0x07230203||words[1]!=0x10000||words[3]<2||words[3]>B_IDS||words[4])return false;
    spv_const_binary_t bin={words,count};spv_diagnostic diag=NULL;
    spv_result_t s=spvValidateWithOptions(ctx,vo,&bin,&diag);if(diag)spvDiagnosticDestroy(diag);if(s!=SPV_SUCCESS)return false;
    struct b_pass *p=calloc(1,sizeof(*p));if(!p)return false;
    p->features=features;p->cursor=5;p->w=words;p->size=count;p->bound=words[3];p->id=calloc(p->bound,sizeof(*p->id));
    bool ok=p->id&&spvBinaryParse(ctx,p,words,count,NULL,collect,NULL)==SPV_SUCCESS&&p->cursor==count&&proven_loops(p)&&inspect(p,final,info);
    free(p->id);free(p);return ok;
}
int luos_bounded_prepare_features(const uint32_t *words,uint32_t count,struct luos_shader_info *out,spv_binary *canonical,uint32_t features){
    if(!out||!canonical||(features&~(LUOS_SHADER_ROBUST_IMAGE|LUOS_SHADER_READONLY_BUFFER|LUOS_SHADER_PROVEN_LOOPS)))return 0;memset(out,0,sizeof(*out));*canonical=NULL;
    spv_context ctx=spvContextCreate(SPV_ENV_VULKAN_1_0);spv_validator_options vo=spvValidatorOptionsCreate();
    spv_optimizer_t *opt=NULL;spv_optimizer_options oo=NULL;spv_binary result=NULL;int ok=0;
    if(!ctx||!vo)goto done;spvValidatorOptionsSetUniversalLimit(vo,spv_validator_limit_max_id_bound,B_IDS);
    if(!validated(ctx,vo,words,count,false,features,out))goto done;
    const char *passes[]={"--strip-debug","--merge-return","--inline-entry-points-exhaustive","--eliminate-dead-functions","--ssa-rewrite",
        "--ccp","--simplify-instructions","--eliminate-dead-branches","--merge-blocks","--graphics-robust-access","--compact-ids"};
    opt=spvOptimizerCreate(SPV_ENV_VULKAN_1_0);oo=spvOptimizerOptionsCreate();
    if(!opt||!oo||!spvOptimizerRegisterPassesFromFlags(opt,passes,sizeof(passes)/sizeof(*passes)))goto done;
    spvOptimizerOptionsSetValidatorOptions(oo,vo);spvOptimizerOptionsSetMaxIdBound(oo,B_IDS);
    if(spvOptimizerRun(opt,words,count,&result,oo)!=SPV_SUCCESS||!result)goto done;
    if(!validated(ctx,vo,result->code,result->wordCount,true,features,out))goto done;
    *canonical=result;result=NULL;ok=1;
done:
    if(!ok)memset(out,0,sizeof(*out));if(result)spvBinaryDestroy(result);if(oo)spvOptimizerOptionsDestroy(oo);
    if(opt)spvOptimizerDestroy(opt);if(vo)spvValidatorOptionsDestroy(vo);if(ctx)spvContextDestroy(ctx);return ok;
}

int luos_bounded_prepare(const uint32_t *words,uint32_t count,struct luos_shader_info *out,spv_binary *canonical){
    return luos_bounded_prepare_features(words,count,out,canonical,0);
}
#include "../rmi/libc/include/vulkan/vulkan_core.h"
/* The resolver and VkDevice come from the trusted Mesa host, not from shader
 * data or an RMI request. The kernel retains the resulting driver handle. */
int32_t luos_bounded_create(PFN_vkGetDeviceProcAddr get_device_proc,uint64_t device_bits,const uint32_t *words,
    uint32_t count,struct luos_shader_result *out,uint32_t features){
    if(!out)return VK_ERROR_INITIALIZATION_FAILED;memset(out,0,sizeof(*out));
    if(!get_device_proc||!device_bits)return VK_ERROR_DEVICE_LOST;
    spv_binary canonical=NULL;
    if(!luos_bounded_prepare_features(words,count,&out->info,&canonical,features))return VK_ERROR_FEATURE_NOT_PRESENT;
    VkDevice device=(VkDevice)(uintptr_t)device_bits;VkShaderModule module=VK_NULL_HANDLE;
    PFN_vkCreateShaderModule create=(PFN_vkCreateShaderModule)get_device_proc(device,"vkCreateShaderModule");
    VkShaderModuleCreateInfo ci={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=4*canonical->wordCount,.pCode=canonical->code};
    VkResult result=create?create(device,&ci,NULL,&module):VK_ERROR_DEVICE_LOST;spvBinaryDestroy(canonical);
    if(result==VK_SUCCESS&&module)out->module=(uint64_t)(uintptr_t)module;
    else{memset(out,0,sizeof(*out));if(result==VK_SUCCESS)result=VK_ERROR_DEVICE_LOST;}
    return (int32_t)result;
}
