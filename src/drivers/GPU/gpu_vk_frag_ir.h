/* SPDX-License-Identifier: MIT
 * Bounded, scalar, straight-line fragment expression IR -> trusted SPIR-V.
 * No general SPIR-V parsing or execution of caller-provided bytecode.
 */
#ifndef LUOS_GPU_VK_FRAG_IR_H
#define LUOS_GPU_VK_FRAG_IR_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* Byte wire layout:
 * 0..3  "VFR1"; 4=count (0..32); 5..8 RGBA output register numbers;
 * 9..11 zero. Each following 8 bytes: opcode,a,b,reserved=0,imm:u32le.
 * Registers 0..2 are interpolated vertex RGB; each record appends one float.
 */
#define GPU_VK_FRAG_IR_HEADER 12u
#define GPU_VK_FRAG_IR_RECORD 8u
#define GPU_VK_FRAG_IR_MAX_OPS 32u
#define GPU_VK_FRAG_IR_MAX_BYTES (GPU_VK_FRAG_IR_HEADER+GPU_VK_FRAG_IR_MAX_OPS*GPU_VK_FRAG_IR_RECORD)
#define GPU_VK_FRAG_SPV_MAX_WORDS 2048u

enum gpu_vk_frag_op {
    GPU_VK_F_CONST=1, GPU_VK_F_ADD, GPU_VK_F_SUB, GPU_VK_F_MUL,
    GPU_VK_F_MIN, GPU_VK_F_MAX, GPU_VK_F_NEG, GPU_VK_F_CLAMP01,
    GPU_VK_F_STEP
};

/* Khronos SPIR-V 1.0 core opcodes used by this generator. */
enum gpu_vk_frag_spv_op {
    FSP_MEMORY_MODEL=14, FSP_ENTRY_POINT=15, FSP_EXECUTION_MODE=16,
    FSP_CAPABILITY=17, FSP_TYPE_VOID=19, FSP_TYPE_BOOL=20, FSP_TYPE_FLOAT=22,
    FSP_TYPE_VECTOR=23, FSP_TYPE_POINTER=32, FSP_TYPE_FUNCTION=33, FSP_CONSTANT=43,
    FSP_FUNCTION=54, FSP_FUNCTION_END=56, FSP_VARIABLE=59, FSP_LOAD=61,
    FSP_STORE=62, FSP_DECORATE=71, FSP_COMPOSITE_CONSTRUCT=80,
    FSP_COMPOSITE_EXTRACT=81, FSP_FNEGATE=127, FSP_FADD=129, FSP_FSUB=131,
    FSP_FMUL=133, FSP_SELECT=169, FSP_FORD_EQUAL=180,FSP_FORD_LESS_THAN=184,
    FSP_FORD_GREATER_THAN=186, FSP_LABEL=248, FSP_RETURN=253
};

struct gpu_vk_frag_builder { uint32_t *words;size_t cap,n;bool failed; };
static inline uint32_t gpu_vk_frag_le32(const uint8_t *p) {
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static inline void gpu_vk_frag_emit(struct gpu_vk_frag_builder *b,uint32_t op,size_t n,const uint32_t *args) {
    if(b->failed||n>=65535||b->n>=b->cap||n>b->cap-b->n-1){b->failed=true;return;}
    b->words[b->n++]=((uint32_t)(n+1)<<16)|op;
    for(size_t i=0;i<n;++i)b->words[b->n++]=args[i];
}
#define FSP_EMIT(builder,op,...) do { \
    const uint32_t operands[]={__VA_ARGS__}; \
    gpu_vk_frag_emit((builder),(op),sizeof(operands)/sizeof(operands[0]),operands); \
} while(0)

static inline bool gpu_vk_frag_validate(const void *program,size_t len) {
    const uint8_t *p=program;
    if(!p||len<GPU_VK_FRAG_IR_HEADER||len>GPU_VK_FRAG_IR_MAX_BYTES||
        p[0]!='V'||p[1]!='F'||p[2]!='R'||p[3]!='1'||p[4]>GPU_VK_FRAG_IR_MAX_OPS||
        p[9]||p[10]||p[11]||len!=GPU_VK_FRAG_IR_HEADER+(size_t)p[4]*GPU_VK_FRAG_IR_RECORD)return false;
    for(unsigned o=0;o<4;++o)if(p[5+o]>=3u+p[4])return false;
    for(unsigned i=0;i<p[4];++i) {
        const uint8_t *r=p+GPU_VK_FRAG_IR_HEADER+i*GPU_VK_FRAG_IR_RECORD;
        uint32_t imm=gpu_vk_frag_le32(r+4);
        if(r[3])return false;
        switch(r[0]) {
        case GPU_VK_F_CONST:
            /* finite binary32, bounded abs value <= 16.0 */
            if(r[1]||r[2]||(imm&0x7fffffffu)>0x41800000u)return false;
            break;
        case GPU_VK_F_NEG:case GPU_VK_F_CLAMP01:
            if(r[1]>=3u+i||r[2]||imm)return false;
            break;
        case GPU_VK_F_ADD:case GPU_VK_F_SUB:case GPU_VK_F_MUL:
        case GPU_VK_F_MIN:case GPU_VK_F_MAX:case GPU_VK_F_STEP:
            if(r[1]>=3u+i||r[2]>=3u+i||imm)return false;
            break;
        default:return false;
        }
    }
    return true;
}

/* Return false and no length on malformed input or insufficient output.
 * Every instruction, type, resource and operation is chosen by this compiler;
 * user bytes only provide validated register references and bounded constants.
 * No loads except the fixed RGB input, no stores except output color,
 * no dynamic indexing, functions or control flow supplied by the caller.
 */
static inline bool gpu_vk_frag_compile(const void *program,size_t len,uint32_t *out,size_t cap,size_t *words) {
    if(!words)return false;
    *words=0;
    if(!out||cap<5||!gpu_vk_frag_validate(program,len))return false;
    const uint8_t *p=program;
    enum {T_VOID=1,T_BOOL,T_FLOAT,T_VEC3,T_VEC4,T_FUNC,T_INPUT,T_OUTPUT,
        V_INPUT,V_OUTPUT,F_MAIN,L_ENTRY,C_ZERO,C_ONE,C_LOW,C_HIGH,V_RGB,
        RAW_RED,RAW_GREEN,RAW_BLUE,V_RED,V_GREEN,V_BLUE,FIRST_ID};
    uint32_t ids[3+GPU_VK_FRAG_IR_MAX_OPS]={V_RED,V_GREEN,V_BLUE},next=FIRST_ID;
    for(unsigned i=0;i<p[4];++i)ids[i+3]=next++;
    struct gpu_vk_frag_builder b={.words=out,.cap=cap,.n=5};
    out[0]=0x07230203u;out[1]=0x00010000u;out[2]=0;out[3]=0;out[4]=0;
    FSP_EMIT(&b,FSP_CAPABILITY,1);
    FSP_EMIT(&b,FSP_MEMORY_MODEL,0,1);
    FSP_EMIT(&b,FSP_ENTRY_POINT,4,F_MAIN,0x6e69616du,0,V_INPUT,V_OUTPUT);
    FSP_EMIT(&b,FSP_EXECUTION_MODE,F_MAIN,7);
    FSP_EMIT(&b,FSP_DECORATE,V_INPUT,30,0);
    FSP_EMIT(&b,FSP_DECORATE,V_OUTPUT,30,0);
    FSP_EMIT(&b,FSP_TYPE_VOID,T_VOID);
    FSP_EMIT(&b,FSP_TYPE_BOOL,T_BOOL);
    FSP_EMIT(&b,FSP_TYPE_FLOAT,T_FLOAT,32);
    FSP_EMIT(&b,FSP_TYPE_VECTOR,T_VEC3,T_FLOAT,3);
    FSP_EMIT(&b,FSP_TYPE_VECTOR,T_VEC4,T_FLOAT,4);
    FSP_EMIT(&b,FSP_TYPE_FUNCTION,T_FUNC,T_VOID);
    FSP_EMIT(&b,FSP_TYPE_POINTER,T_INPUT,1,T_VEC3);
    FSP_EMIT(&b,FSP_TYPE_POINTER,T_OUTPUT,3,T_VEC4);
    FSP_EMIT(&b,FSP_VARIABLE,T_INPUT,V_INPUT,1);
    FSP_EMIT(&b,FSP_VARIABLE,T_OUTPUT,V_OUTPUT,3);
    FSP_EMIT(&b,FSP_CONSTANT,T_FLOAT,C_ZERO,0);
    FSP_EMIT(&b,FSP_CONSTANT,T_FLOAT,C_ONE,0x3f800000u);
    FSP_EMIT(&b,FSP_CONSTANT,T_FLOAT,C_LOW,0xc1800000u);
    FSP_EMIT(&b,FSP_CONSTANT,T_FLOAT,C_HIGH,0x41800000u);
    for(unsigned i=0;i<p[4];++i){
        const uint8_t *r=p+GPU_VK_FRAG_IR_HEADER+i*GPU_VK_FRAG_IR_RECORD;
        if(r[0]==GPU_VK_F_CONST)FSP_EMIT(&b,FSP_CONSTANT,T_FLOAT,ids[3+i],gpu_vk_frag_le32(r+4));
    }
    FSP_EMIT(&b,FSP_FUNCTION,T_VOID,F_MAIN,0,T_FUNC);
    FSP_EMIT(&b,FSP_LABEL,L_ENTRY);
    FSP_EMIT(&b,FSP_LOAD,T_VEC3,V_RGB,V_INPUT);
    FSP_EMIT(&b,FSP_COMPOSITE_EXTRACT,T_FLOAT,RAW_RED,V_RGB,0);
    FSP_EMIT(&b,FSP_COMPOSITE_EXTRACT,T_FLOAT,RAW_GREEN,V_RGB,1);
    FSP_EMIT(&b,FSP_COMPOSITE_EXTRACT,T_FLOAT,RAW_BLUE,V_RGB,2);
    /* Sanitized input and saturating arithmetic keep every register finite
     * in [-16,16], including a nonfinite driver-interpolated input. */
#define FSP_CLAMP(dest,value,lo,hi) do { \
        uint32_t lower_cmp=next++,lower=next++,upper_cmp=next++; \
        FSP_EMIT(&b,FSP_FORD_LESS_THAN,T_BOOL,lower_cmp,value,lo); \
        FSP_EMIT(&b,FSP_SELECT,T_FLOAT,lower,lower_cmp,lo,value); \
        FSP_EMIT(&b,FSP_FORD_GREATER_THAN,T_BOOL,upper_cmp,lower,hi); \
        FSP_EMIT(&b,FSP_SELECT,T_FLOAT,dest,upper_cmp,hi,lower); \
    } while(0)
    for(uint32_t k=0;k<3;++k){
        uint32_t raw=RAW_RED+k,valid=next++,safe=next++;
        FSP_EMIT(&b,FSP_FORD_EQUAL,T_BOOL,valid,raw,raw);
        FSP_EMIT(&b,FSP_SELECT,T_FLOAT,safe,valid,raw,C_ZERO);
        FSP_CLAMP(ids[k],safe,C_LOW,C_HIGH);
    }
    for(unsigned i=0;i<p[4];++i){
        const uint8_t *r=p+GPU_VK_FRAG_IR_HEADER+i*GPU_VK_FRAG_IR_RECORD;
        uint32_t a=ids[r[1]],z=ids[r[2]],dest=ids[i+3],cmp;
        switch(r[0]){
        case GPU_VK_F_CONST:break;
        case GPU_VK_F_ADD:case GPU_VK_F_SUB:case GPU_VK_F_MUL: {
            uint32_t tmp=next++;
            FSP_EMIT(&b,r[0]==GPU_VK_F_ADD?FSP_FADD:r[0]==GPU_VK_F_SUB?FSP_FSUB:FSP_FMUL,T_FLOAT,tmp,a,z);
            FSP_CLAMP(dest,tmp,C_LOW,C_HIGH);break;
        }
        case GPU_VK_F_NEG:FSP_EMIT(&b,FSP_FNEGATE,T_FLOAT,dest,a);break;
        case GPU_VK_F_MIN:case GPU_VK_F_MAX:
            cmp=next++;
            FSP_EMIT(&b,r[0]==GPU_VK_F_MIN?FSP_FORD_LESS_THAN:FSP_FORD_GREATER_THAN,T_BOOL,cmp,a,z);
            FSP_EMIT(&b,FSP_SELECT,T_FLOAT,dest,cmp,a,z);break;
        case GPU_VK_F_STEP:
            cmp=next++;FSP_EMIT(&b,FSP_FORD_LESS_THAN,T_BOOL,cmp,z,a);
            FSP_EMIT(&b,FSP_SELECT,T_FLOAT,dest,cmp,C_ZERO,C_ONE);break;
        case GPU_VK_F_CLAMP01:FSP_CLAMP(dest,a,C_ZERO,C_ONE);break;
        default:return false;
        }
    }
    uint32_t channels[4];
    for(uint32_t k=0;k<4;++k){channels[k]=next++;FSP_CLAMP(channels[k],ids[p[5+k]],C_ZERO,C_ONE);}
#undef FSP_CLAMP
    uint32_t color=next++;
    FSP_EMIT(&b,FSP_COMPOSITE_CONSTRUCT,T_VEC4,color,channels[0],channels[1],channels[2],channels[3]);
    FSP_EMIT(&b,FSP_STORE,V_OUTPUT,color);
    gpu_vk_frag_emit(&b,FSP_RETURN,0,NULL);
    gpu_vk_frag_emit(&b,FSP_FUNCTION_END,0,NULL);
    if(b.failed)return false;
    out[3]=next;*words=b.n;return true;
}
#undef FSP_EMIT
#endif
