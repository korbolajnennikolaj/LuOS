// SPDX-License-Identifier: MIT
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <unistd.h>

static void cpuid(unsigned leaf,unsigned sub,unsigned *a,unsigned *b,unsigned *c,unsigned *d){
    __asm__ volatile("cpuid":"=a"(*a),"=b"(*b),"=c"(*c),"=d"(*d):"a"(leaf),"c"(sub));
}
/* The CPU random source is usable directly in ring 3. Do not silently use
 * the pre-existing noncryptographic TSC/xorshift VFS generator for entropy.
 * On processors without RDRAND/RDSEED the API fails explicitly. */
static int entropy_word(int have_rdrand,int have_rdseed,uint64_t *value){
    for(unsigned i=0;i<32;i++){
        uint64_t v=0;unsigned char ok=0;
        if(have_rdrand)__asm__ volatile("rdrand %0; setc %1":"=r"(v),"=qm"(ok)::"cc");
        if(!ok&&have_rdseed)__asm__ volatile("rdseed %0; setc %1":"=r"(v),"=qm"(ok)::"cc");
        if(ok){*value=v;return 0;}
        __asm__ volatile("pause");
    }
    return -1;
}
int getentropy(void *buf,size_t len){
    if(len>256){errno=EIO;return -1;}
    if(!len)return 0;
    if(!buf){errno=EFAULT;return -1;}
    unsigned a,b,c,d;cpuid(0,0,&a,&b,&c,&d);unsigned max=a;
    int rdrand=0,rdseed=0;
    if(max>=1){cpuid(1,0,&a,&b,&c,&d);rdrand=!!(c&(1u<<30));}
    if(max>=7){cpuid(7,0,&a,&b,&c,&d);rdseed=!!(b&(1u<<18));}
    if(!rdrand&&!rdseed){errno=ENOSYS;return -1;}
    /* Do not expose a partially generated buffer after a source failure. */
    unsigned char tmp[256];size_t done=0;
    while(done<len){uint64_t word;if(entropy_word(rdrand,rdseed,&word)){errno=EIO;return -1;}
        for(unsigned j=0;j<8&&done<len;j++)tmp[done++]=(unsigned char)(word>>(8*j));}
    for(size_t i=0;i<len;i++)((unsigned char*)buf)[i]=tmp[i];
    return 0;
}
void arc4random_buf(void *buf,size_t len){
    unsigned char *p=buf;
    while(len){size_t n=len>256?256:len;if(getentropy(p,n))abort();p+=n;len-=n;}
}
uint32_t arc4random(void){uint32_t v;arc4random_buf(&v,sizeof(v));return v;}
