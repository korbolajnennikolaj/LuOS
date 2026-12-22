/* SPDX-License-Identifier: MIT
 * Additional resource policy for SPIR-V 1.0; NOT a SPIR-V validator.
 * Both stages must independently pass the host's Khronos Vulkan validator.
 * Single-entry, single-basic-block, LP32 arithmetic; no arbitrary memory,
 * branches, calls, arrays, storage buffers, storage images, atomics or loops.
 * Uniform blocks may contain one read-only float vec4 at offset zero,
 * set zero, bindings zero through three, with statically bounded access.
 */
#ifndef LUOS_GPU_VK_SPIRV_POLICY_H
#define LUOS_GPU_VK_SPIRV_POLICY_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#define VKS_SPV_MAX_WORDS 1024u
#define VKS_SPV_MAX_IDS 256u
enum vs_role { VS_NONE, VS_INPUT, VS_OUTPUT, VS_POSITION, VS_POS_BLOCK, VS_PUSH_BLOCK, VS_MATRIX, VS_TEXTURE, VS_LOCAL, VS_UBO_BLOCK, VS_UBO_VALUE };
enum vs_flags { VS_LOC0=1,VS_LOC1=2,VS_BIND=4,VS_SET=8,VS_BLOCK=16,VS_MEMBER_POS=32,
                VS_DIRECT_POS=64,VS_COL=128,VS_STRIDE=256,VS_OFFSET=512 };
struct vs_id { uint16_t flags; uint8_t op,type,storage,width,role,init,binding; };
static inline bool vks_spirv_policy_reflect(const uint32_t *s,size_t count,uint32_t stage,bool textured,uint32_t *mask) {
    if(!mask)return false;
    *mask=0;uint32_t ubo_mask=0;
    if (!s || count<6 || count>VKS_SPV_MAX_WORDS || s[0]!=0x07230203u || s[1]!=0x10000u ||
        s[3]<2 || s[3]>VKS_SPV_MAX_IDS || s[4] || (stage!=0 && stage!=4)) return false;
    struct vs_id id[VKS_SPV_MAX_IDS]={0};
    uint32_t entry=0,labels=0,funcs=0,outputs=0,written=0,imports=0;
    bool fragment=stage==4,mode=false,returned=false,sampler=false;
#define VALID(i) ((i)>0 && (i)<s[3])
#define WIDTH(i,k) (id[i].op==23 && id[i].width==(k) && id[id[i].type].op==22)
    for (size_t pos=5;pos<count;) {
        const uint32_t *a=s+pos;uint32_t n=a[0]>>16,op=a[0]&65535u;
        if (!n || n>count-pos) return false;
        pos+=n;
        /* ids used by this pass are range checked before indexing. Full
         * result and operand typing, dominance, decorations, and section
         * order are independently checked by SPIRV-Tools. */
        switch(op) {
        case 0:case 3:case 5:case 6:break; /* Nop, Source, Name, MemberName */
        case 11:
            if (n!=6 || !VALID(a[1]) || memcmp(a+2,"GLSL.std.450",13) || imports) return false;
            imports=a[1];break;
        case 12:
            /* Only pure arithmetic GLSL.std.450 operations. Excludes the
             * instructions with output pointer operands (Modf, Frexp). */
            if (n<6 || !imports || a[3]!=imports || !((a[4]>=1 && a[4]<=34) ||
                (a[4]>=37 && a[4]<=50) || (a[4]>=66 && a[4]<=72))) return false;
            break;
        case 14: if(n!=3 || a[1] || a[2]!=1) return false; break;
        case 15:
            if(n<6 || entry || a[1]!=stage || !VALID(a[2]) || a[3]!=0x6e69616d || a[4]) return false;
            entry=a[2];break;
        case 16: if(n!=3 || !fragment || a[1]!=entry || a[2]!=7 || mode) return false; mode=true;break;
        case 17: if(n!=2 || a[1]!=1) return false; break;
        case 19:case 20:case 21:case 22:case 23:case 24:case 25:case 27:case 30:case 32:case 33: {
            if(n<2 || !VALID(a[1])) return false;
            struct vs_id *d=&id[a[1]];d->op=(uint8_t)op;
            if(op==21 && (n!=4 || a[2]!=32 || a[3]>1)) return false;
            if(op==22 && (n!=3 || a[2]!=32)) return false;
            if(op==23 || op==24) {
                if(n!=4 || !VALID(a[2]) || a[3]<2 || a[3]>4) return false;
                d->type=(uint8_t)a[2];d->width=(uint8_t)a[3];
            } else if(op==25) {
                if(n!=9 || !VALID(a[2]) || id[a[2]].op!=22 || !fragment || !textured ||
                    a[3]!=1 || a[4] || a[5] || a[6] || a[7]!=1 || a[8]) return false;
            } else if(op==27 || op==30 || op==33) {
                if(n!=3 || !VALID(a[2])) return false;
                d->type=(uint8_t)a[2];
            } else if(op==32) {
                if(n!=4 || !VALID(a[3]) || (a[2]!=0 && a[2]!=1 && a[2]!=2 && a[2]!=3 && a[2]!=7 && a[2]!=9)) return false;
                d->storage=(uint8_t)a[2];d->type=(uint8_t)a[3];
            }
            break;
        }
        case 41:case 42:case 44:break;
        case 43:
            if(n!=4 || !VALID(a[1]) || !VALID(a[2])) return false;
            if(id[a[1]].op==21 && a[3]<4){id[a[2]].op=43;id[a[2]].width=(uint8_t)a[3];}
            break;
        case 54: if(n!=5 || a[2]!=entry || a[3] || ++funcs!=1) return false;break;
        case 56: if(!returned || n!=1) return false;break;
        case 59: {
            if(n!=4 || !VALID(a[1]) || !VALID(a[2]) || id[a[1]].op!=32 || id[a[1]].storage!=a[3]) return false;
            struct vs_id *d=&id[a[2]];unsigned t=id[a[1]].type;
            d->type=(uint8_t)t;
            if(a[3]==1 && (d->flags==VS_LOC0 || (!fragment && d->flags==VS_LOC1)) && WIDTH(t,3)) d->role=VS_INPUT;
            else if(a[3]==3 && d->flags==VS_LOC0 && (fragment?WIDTH(t,4):WIDTH(t,3))) {
                if(outputs&1) return false;
                outputs|=1;d->role=VS_OUTPUT;
            } else if(!fragment && a[3]==3 && ((d->flags==VS_DIRECT_POS && WIDTH(t,4)) ||
                    (!d->flags && id[t].op==30 && id[t].flags==(VS_BLOCK|VS_MEMBER_POS) && WIDTH(id[t].type,4)))) {
                if(outputs&2) return false;
                outputs|=2;d->role=d->flags?VS_POSITION:VS_POS_BLOCK;
            } else if(!fragment && a[3]==9 && !d->flags && id[t].op==30 &&
                    id[t].flags==(VS_BLOCK|VS_COL|VS_STRIDE|VS_OFFSET) &&
                    id[id[t].type].op==24 && id[id[t].type].width==4 && WIDTH(id[id[t].type].type,4)) d->role=VS_PUSH_BLOCK;
            else if(fragment && textured && a[3]==0 && !sampler && d->flags==(VS_SET|VS_BIND) &&
                    d->binding==0 && id[t].op==27 && id[id[t].type].op==25) {d->role=VS_TEXTURE;sampler=true;}
            else if(!textured && a[3]==2 && d->flags==(VS_SET|VS_BIND) &&
                    id[t].op==30 && id[t].flags==(VS_BLOCK|VS_OFFSET) && WIDTH(id[t].type,4)) {
                if(ubo_mask&(1u<<d->binding))return false;
                ubo_mask|=1u<<d->binding;d->role=VS_UBO_BLOCK;
            }
            else if(a[3]==7 && !d->flags && id[t].op>=20 && id[t].op<=24) d->role=VS_LOCAL;
            else return false;
            break;
        }
        case 61: /* Uninitialized function storage and other outputs may not be read. */
            if(n!=4 || !VALID(a[3]) || !(id[a[3]].role==VS_INPUT || id[a[3]].role==VS_MATRIX ||
                id[a[3]].role==VS_TEXTURE || (id[a[3]].role==VS_UBO_VALUE && VALID(a[1]) && a[1]==id[a[3]].type) ||
                (id[a[3]].role==VS_LOCAL && id[a[3]].init))) return false;
            break;
        case 62:
            if(n!=3 || !VALID(a[1])) return false;
            if(id[a[1]].role==VS_OUTPUT) written|=1;
            else if(id[a[1]].role==VS_POSITION) written|=2;
            else if(id[a[1]].role==VS_LOCAL) id[a[1]].init=1;
            else return false;
            break;
        case 65:case 66: {
            if((n!=5 && n!=6) || !VALID(a[1]) || !VALID(a[2]) || !VALID(a[3]) || !VALID(a[4]) ||
                id[a[4]].op!=43 || id[a[1]].op!=32) return false;
            unsigned src=id[a[3]].role,idx=id[a[4]].width,t=id[a[3]].type;
            if(src==VS_UBO_BLOCK) {
                if(idx || id[a[1]].storage!=2)return false;
                unsigned member=id[t].type;
                if(n==6) {
                    if(!VALID(a[5]) || id[a[5]].op!=43 || id[a[5]].width>=4)return false;
                    member=id[member].type;
                }
                if(id[a[1]].type!=member)return false;
                id[a[2]].role=VS_UBO_VALUE;
            } else if(src==VS_UBO_VALUE) {
                if(n!=5 || id[t].op!=23 || idx>=id[t].width || id[a[1]].storage!=2 ||
                    id[a[1]].type!=id[t].type)return false;
                id[a[2]].role=VS_UBO_VALUE;
            } else if(n!=5)return false;
            else if(src==VS_POS_BLOCK && !idx) id[a[2]].role=VS_POSITION;
            else if(src==VS_PUSH_BLOCK && !idx) id[a[2]].role=VS_MATRIX;
            else if((src==VS_INPUT || (src==VS_LOCAL && id[a[3]].init)) && id[t].op==23 && idx<id[t].width) id[a[2]].role=VS_INPUT;
            else return false;
            id[a[2]].type=id[a[1]].type;break;
        }
        case 71:case 72: {
            bool member=op==72;unsigned i=member?3:2;
            if(n<=i || !VALID(a[1]) || (member && a[2])) return false;
            unsigned flag=0;
            if(!member && a[i]==30 && n==4 && a[3]<=1) flag=a[3]?VS_LOC1:VS_LOC0;
            else if(!member && a[i]==33 && n==4 && a[3]<=3) {
                flag=VS_BIND;id[a[1]].binding=(uint8_t)a[3];
            }
            else if(!member && a[i]==34 && n==4 && !a[3]) flag=VS_SET;
            else if(!member && a[i]==2 && n==3) flag=VS_BLOCK;
            else if(a[i]==11 && n==i+2 && !a[i+1]) flag=member?VS_MEMBER_POS:VS_DIRECT_POS;
            else if(member && a[i]==5 && n==4) flag=VS_COL;
            else if(member && a[i]==7 && n==5 && a[4]==16) flag=VS_STRIDE;
            else if(member && a[i]==35 && n==5 && !a[4]) flag=VS_OFFSET;
            else return false;
            if(id[a[1]].flags&flag) return false;
            id[a[1]].flags|=(uint16_t)flag;break;
        }
        case 79: /* shuffle cannot select an undefined component */
            for(uint32_t i=5;i<n;i++) if(a[i]==UINT32_MAX) return false;
            break;
        case 80:case 81:case 82:case 84:break;
        case 87: if(!fragment || !textured || n!=5) return false; break;
        case 109:case 110:case 111:case 112:case 124:
        case 126:case 127:case 128:case 129:case 130:case 131:case 132:case 133:
        case 136:case 140:case 141:case 142:case 143:case 144:case 145:case 146:case 147:case 148:
        case 154:case 155:case 156:case 157:case 164:case 165:case 166:case 167:case 168:case 169:
        case 170:case 171:case 172:case 173:case 174:case 175:case 176:case 177:case 178:case 179:
        case 180:case 181:case 182:case 183:case 184:case 185:case 186:case 187:case 188:case 189:
        case 190:case 191:case 194:case 195:case 196:case 197:case 198:case 199:case 200:break;
        case 207:case 208:case 209:if(!fragment) return false;break;
        case 248:if(n!=2 || ++labels!=1) return false;break;
        case 253:if(n!=1 || returned) return false;returned=true;break;
        default:return false;
        }
    }
#undef VALID
#undef WIDTH
    bool ok=entry && funcs==1 && labels==1 && returned && mode==fragment &&
        outputs==(fragment?1u:3u) && written==outputs && sampler==(fragment && textured) &&
        !(sampler && ubo_mask);
    if(ok)*mask=ubo_mask;
    return ok;
}
/* Old raw SPIR-V path does not own application descriptor bindings. */
static inline bool vks_spirv_policy(const uint32_t *s,size_t count,uint32_t stage,bool textured) {
    uint32_t mask=0;return vks_spirv_policy_reflect(s,count,stage,textured,&mask)&&!mask;
}
#endif
