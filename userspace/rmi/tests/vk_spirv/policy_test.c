/* SPDX-License-Identifier: MIT */
#include "../../../../src/drivers/GPU/gpu_vk_spirv_policy.h"
#include "material.h"
#include "uniform.h"
#include "uniform_two.h"
#include "uniform_mixed.h"
#include <assert.h>
#include <stdio.h>
#define N(x) (sizeof(x)/sizeof((x)[0]))
int main(void) {
    assert(vks_spirv_policy(material_vert,N(material_vert),0,false));
    assert(vks_spirv_policy(material_frag,N(material_frag),4,true));
    assert(!vks_spirv_policy(material_frag,N(material_frag),4,false));
    assert(!vks_spirv_policy(material_vert,N(material_vert),4,false));
    uint32_t x[N(material_frag)];memcpy(x,material_frag,sizeof(x));
    x[0]=0;assert(!vks_spirv_policy(x,N(x),4,true));
    x[0]=material_frag[0];x[3]=257;assert(!vks_spirv_policy(x,N(x),4,true));
    x[3]=material_frag[3];
    for(size_t p=5;p<N(x);p+=x[p]>>16) {
        uint32_t op=x[p]&65535;
        if(op==71 && x[p+2]==33) {
            x[p+3]=1;assert(!vks_spirv_policy(x,N(x),4,true));x[p+3]=0;
        }
        if(op==87) {
            x[p]=(x[p]&0xffff0000u)|99;assert(!vks_spirv_policy(x,N(x),4,true));
            x[p]=(x[p]&0xffff0000u)|246;assert(!vks_spirv_policy(x,N(x),4,true));
            x[p]=material_frag[p];
        }
    }
    uint32_t mask=0;
    assert(vks_spirv_policy_reflect(uniform_frag,N(uniform_frag),4,false,&mask)&&mask==2);
    assert(!vks_spirv_policy(uniform_frag,N(uniform_frag),4,false));
    assert(!vks_spirv_policy_reflect(uniform_frag,N(uniform_frag),4,true,&mask)&&mask==0);
    uint32_t u[N(uniform_frag)];memcpy(u,uniform_frag,sizeof(u));
    for(size_t p=5;p<N(u);p+=u[p]>>16) {
        uint32_t op=u[p]&65535,words=u[p]>>16;
        if(op==71&&words==4&&u[p+2]==33) {
            u[p+3]=4;assert(!vks_spirv_policy_reflect(u,N(u),4,false,&mask)&&!mask);u[p+3]=1;
            u[p+3]=3;assert(vks_spirv_policy_reflect(u,N(u),4,false,&mask)&&mask==8);u[p+3]=1;
        }
        if(op==71&&words==4&&u[p+2]==34) {
            u[p+3]=1;assert(!vks_spirv_policy_reflect(u,N(u),4,false,&mask)&&!mask);u[p+3]=0;
        }
        if(op==72&&words==5&&u[p+3]==35) {
            u[p+4]=16;assert(!vks_spirv_policy_reflect(u,N(u),4,false,&mask)&&!mask);u[p+4]=0;
        }
        if(op==43&&words==4&&u[p+3]==0) {
            u[p+3]=1;assert(!vks_spirv_policy_reflect(u,N(u),4,false,&mask)&&!mask);u[p+3]=0;
        }
        if(op==62&&words==3) {
            /* The sole output store must not be redirected to the UBO
             * value pointer returned by access chain. */
            for(size_t q=5;q<N(u);q+=u[q]>>16)if((u[q]&65535)==65){
                uint32_t orig=u[p+1];u[p+1]=u[q+2];
                assert(!vks_spirv_policy_reflect(u,N(u),4,false,&mask)&&!mask);u[p+1]=orig;break;
            }
        }
    }
    assert(vks_spirv_policy_reflect(uniform_two_frag,N(uniform_two_frag),4,false,&mask)&&mask==10);
    uint32_t two[N(uniform_two_frag)];memcpy(two,uniform_two_frag,sizeof(two));
    for(size_t p=5;p<N(two);p+=two[p]>>16)
        if((two[p]&65535u)==71&&two[p]>>16==4&&two[p+2]==33&&two[p+3]==3)two[p+3]=1;
    assert(!vks_spirv_policy_reflect(two,N(two),4,false,&mask)&&!mask);
    assert(!vks_spirv_policy_reflect(uniform_mixed_frag,N(uniform_mixed_frag),4,false,&mask)&&!mask);
    assert(!vks_spirv_policy_reflect(uniform_mixed_frag,N(uniform_mixed_frag),4,true,&mask)&&!mask);
    puts("PASS shader UBO reflection, legacy rejection, binding/offset/write/out-of-range/duplicate/mixed guards");
    puts("PASS shader resource policy");
}
