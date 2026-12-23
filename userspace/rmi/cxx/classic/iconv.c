// SPDX-License-Identifier: MIT
/* Stateless scalar conversions used by GNU codecvt. A descriptor encodes
 * only two enumerated encodings, never a caller-controlled pointer. */
#include <iconv.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
enum enc{ASCII=1,LATIN1,UTF8,U16LE,U16BE,U32LE,U32BE};
static int eq(const char *a,const char *b){for(;;){unsigned x=*a++,y=*b++;if(x>='a'&&x<='z')x-=32;if(x!=y)return 0;if(!x)return 1;}}
static int encoding(const char *s){if(!s)return 0;
    if(eq(s,"ASCII")||eq(s,"US-ASCII")||eq(s,"ANSI_X3.4-1968"))return ASCII;
    if(eq(s,"UTF-8")||eq(s,"UTF8"))return UTF8;
    if(eq(s,"ISO-8859-1")||eq(s,"LATIN1"))return LATIN1;
    if(eq(s,"UTF-16LE"))return U16LE;if(eq(s,"UTF-16BE"))return U16BE;
    if(eq(s,"UTF-32LE")||eq(s,"WCHAR_T"))return U32LE;if(eq(s,"UTF-32BE"))return U32BE;
    return 0;
}
static int valid(uintptr_t v){return (v>>8)>=ASCII&&(v>>8)<=U32BE&&(v&255)>=ASCII&&(v&255)<=U32BE;}
iconv_t iconv_open(const char *to,const char *from){unsigned a=encoding(from),b=encoding(to);if(!a||!b){errno=EINVAL;return (iconv_t)-1;}return (iconv_t)(uintptr_t)(a<<8|b);}
int iconv_close(iconv_t h){if(!valid((uintptr_t)h)){errno=EBADF;return -1;}return 0;}
static uint32_t word(const unsigned char *p,int n,int be){uint32_t x=0;for(int i=0;i<n;i++)x=x<<8|p[be?i:n-1-i];return x;}
static void put(unsigned char *p,int n,int be,uint32_t x){for(int i=0;i<n;i++){p[be?n-1-i:i]=x&255;x>>=8;}}
static int get(int e,const unsigned char *p,size_t n,uint32_t *c){
    uint32_t x;if(!n)return -EINVAL;if(e==ASCII||e==LATIN1){if(e==ASCII&&p[0]>=128)return -EILSEQ;*c=p[0];return 1;}
    if(e==U32LE||e==U32BE){if(n<4)return -EINVAL;x=word(p,4,e==U32BE);if(x>0x10ffff||(x>=0xd800&&x<=0xdfff))return -EILSEQ;*c=x;return 4;}
    if(e==U16LE||e==U16BE){if(n<2)return -EINVAL;x=word(p,2,e==U16BE);if(x>=0xdc00&&x<=0xdfff)return -EILSEQ;
        if(x>=0xd800&&x<=0xdbff){if(n<4)return -EINVAL;uint32_t y=word(p+2,2,e==U16BE);if(y<0xdc00||y>0xdfff)return -EILSEQ;*c=0x10000+((x-0xd800)<<10)+(y-0xdc00);return 4;}*c=x;return 2;}
    x=p[0];if(x<128){*c=x;return 1;}int k=x>=0xc2&&x<=0xdf?2:x>=0xe0&&x<=0xef?3:x>=0xf0&&x<=0xf4?4:0;if(!k)return -EILSEQ;
    uint32_t v=x&((1u<<(7-k))-1);for(int i=1;i<k;i++){if((size_t)i==n)return -EINVAL;uint32_t y=p[i];
        if((y&0xc0)!=0x80 ||(i==1&&((x==0xe0&&y<0xa0)||(x==0xed&&y>=0xa0)||(x==0xf0&&y<0x90)||(x==0xf4&&y>=0x90))))return -EILSEQ;
        v=v<<6|(y&63);}*c=v;return k;
}
static int emit(int e,uint32_t v,unsigned char *p){
    if(e==ASCII||e==LATIN1){if(v>(e==ASCII?127u:255u))return -EILSEQ;p[0]=v;return 1;}
    if(e==U32LE||e==U32BE){put(p,4,e==U32BE,v);return 4;}
    if(e==U16LE||e==U16BE){if(v<0x10000){put(p,2,e==U16BE,v);return 2;}v-=0x10000;put(p,2,e==U16BE,0xd800+(v>>10));put(p+2,2,e==U16BE,0xdc00+(v&1023));return 4;}
    if(v<128){p[0]=v;return 1;}int k=v<0x800?2:v<0x10000?3:4;for(int i=k-1;i>0;i--){p[i]=0x80|(v&63);v>>=6;}p[0]=(unsigned char)((0xffu<<(8-k))|v);return k;
}
size_t iconv(iconv_t cd,char **restrict in,size_t *restrict input,char **restrict out,size_t *restrict output){
    uintptr_t h=(uintptr_t)cd;if(!valid(h)){errno=EBADF;return (size_t)-1;}
    if(!in||!*in)return 0;if(!input||!out||!*out||!output){errno=EINVAL;return (size_t)-1;}
    while(*input){uint32_t c;unsigned char bytes[4];int k=get(h>>8,(unsigned char*)*in,*input,&c);
        if(k<0){errno=-k;return (size_t)-1;}int m=emit(h&255,c,bytes);if(m<0){errno=-m;return (size_t)-1;}
        if((size_t)m>*output){errno=E2BIG;return (size_t)-1;}for(int i=0;i<m;i++)(*out)[i]=(char)bytes[i];
        *out+=m;*output-=m;*in+=k;*input-=k;
    }return 0;
}
