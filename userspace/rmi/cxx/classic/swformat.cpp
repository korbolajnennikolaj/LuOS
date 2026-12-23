// SPDX-License-Identifier: MIT
// Bounded C-locale wide output. Format support is checked before consuming
// the conversion argument; unsupported extensions fail rather than print junk.
#include <charconv>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <climits>
#include <cwchar>
#include <cstdlib>
#include <limits>
#include <memory>
#include <type_traits>
#include <cmath>

namespace {
struct output {
    wchar_t *base; size_t len, cap;
    bool push(wchar_t c) { if(len+1>=cap) return false; base[len++]=c;return true; }
    bool fill(size_t n,wchar_t c) { if(n>=cap-len)return false; while(n--)base[len++]=c;return true; }
};
int failure(int err) { errno=err;return -1; }
bool digit(wchar_t c){return c>=L'0'&&c<=L'9';}
int number(const wchar_t *&p){int n=0;while(digit(*p)){int d=*p++-L'0';if(n>(INT_MAX-d)/10)return -1;n=n*10+d;}return n;}
enum length { normal, h, hh, l, ll, z, j, t, big };
}
extern "C" int vswprintf(wchar_t *dest,size_t cap,const wchar_t *fmt,va_list args) noexcept {
    if(!dest||!fmt||!cap)return failure(EOVERFLOW);
    output out{dest,0,cap};*dest=0;
    for(const wchar_t *p=fmt;*p;){
        if(*p++!=L'%'){if(!out.push(p[-1]))return failure(EOVERFLOW);continue;}
        if(*p==L'%'){if(!out.push(*p++))return failure(EOVERFLOW);continue;}
        bool left=false,zero=false,plus=false,space=false,alternate=false;
        for(bool more=true;more;)switch(*p){
            case L'-':left=true;++p;break;case L'0':zero=true;++p;break;
            case L'+':plus=true;++p;break;case L' ':space=true;++p;break;
            case L'#':alternate=true;++p;break;default:more=false;
        }
        int width=0,precision=-1;
        if(*p==L'*'){++p;width=va_arg(args,int);if(width==INT_MIN)return failure(EOVERFLOW);
            if(width<0){left=true;width=-width;}}
        else if((width=number(p))<0)return failure(EOVERFLOW);
        if(*p==L'.'){++p;if(*p==L'*'){++p;precision=va_arg(args,int);}
            else if((precision=number(p))<0)return failure(EOVERFLOW);}
        length mod=normal;
        switch(*p){case L'h':++p;mod=*p==L'h'?(++p,hh):h;break;
            case L'l':++p;mod=*p==L'l'?(++p,ll):l;break;case L'j':++p;mod=j;break;
            case L'z':++p;mod=z;break; case L't':++p;mod=t;break;case L'L':++p;mod=big;break;}
        const wchar_t spec=*p;if(!spec)return failure(EINVAL);++p;
        if((size_t)width>=cap-out.len)return failure(EOVERFLOW);
        if(spec==L's'||spec==L'c'){
            if((mod!=normal&&mod!=l)||plus||space||alternate||zero)return failure(EINVAL);
            const wchar_t *wide=nullptr;const char *bytes=nullptr;wchar_t ch;
            size_t n=0;
            if(spec==L'c'){
                if(precision>=0)return failure(EINVAL);
                if(mod==l)ch=static_cast<wchar_t>(va_arg(args,wint_t));
                else{unsigned a=(unsigned char)va_arg(args,int);if(a>127)return failure(EILSEQ);ch=a;}
                wide=&ch;n=1;
            }else{
                if(mod==l)wide=va_arg(args,const wchar_t*);else bytes=va_arg(args,const char*);
                if(!wide&&!bytes)return failure(EINVAL);
                size_t limit=precision>=0?(size_t)precision:SIZE_MAX;
                while(n<limit&&(wide?wide[n]:(unsigned char)bytes[n])){
                    if(bytes&&(unsigned char)bytes[n]>127)return failure(EILSEQ);
                    if(n>=cap-out.len-1)return failure(EOVERFLOW);
                    ++n;
                }
            }
            size_t pad=(size_t)width>n?width-n:0;
            if(!left&&!out.fill(pad,L' '))return failure(EOVERFLOW);
            for(size_t i=0;i<n;++i)if(!out.push(wide?wide[i]:(unsigned char)bytes[i]))return failure(EOVERFLOW);
            if(left&&!out.fill(pad,L' '))return failure(EOVERFLOW);
            continue;
        }
        char buf[128];char *data=buf;size_t n=0,extra_zero=0;char prefix[3];size_t prefix_n=0;
        std::unique_ptr<char, decltype(&std::free)> heap(nullptr,&std::free);
        bool fp=spec==L'f'||spec==L'F'||spec==L'e'||spec==L'E'||spec==L'g'||spec==L'G';
        if(fp){
            if((mod!=normal&&mod!=l)||alternate)return failure(EINVAL);
            double v=va_arg(args,double);
            if(std::signbit(v)){prefix[prefix_n++]='-';v=-v;}else if(plus||space)prefix[prefix_n++]=plus?'+':' ';
            int precision_use=precision<0?6:precision;
            bool general=spec==L'g'||spec==L'G';
            if(general&&precision_use==0)precision_use=1;
            if(precision_use>INT_MAX-5000)return failure(EOVERFLOW);
            size_t avail=cap-out.len; size_t want=(size_t)precision_use+5000;
            size_t capacity=want<avail?want:avail;
            if(capacity>sizeof(buf)){heap.reset(static_cast<char*>(std::malloc(capacity)));if(!heap)return failure(ENOMEM);data=heap.get();}
            else capacity=sizeof(buf);
            auto form=general?std::chars_format::general:(spec==L'f'||spec==L'F')?std::chars_format::fixed:std::chars_format::scientific;
            auto r=std::to_chars(data,data+capacity,v,form,precision_use);
            if(r.ec!=std::errc{})return failure(EOVERFLOW);
            n=(size_t)(r.ptr-data);
            if(spec==L'F'||spec==L'E'||spec==L'G')for(size_t i=0;i<n;i++)if(data[i]>='a'&&data[i]<='z')data[i]-=32;
            if(!std::isfinite(v))zero=false;
        }else{
            bool sign=spec==L'd'||spec==L'i',ptr=spec==L'p';
            if(!sign&&!ptr&&spec!=L'o'&&spec!=L'u'&&spec!=L'x'&&spec!=L'X')return failure(EINVAL);
            if(mod==big||(ptr&&mod!=normal))return failure(EINVAL);
            uintmax_t value;
            if(ptr)value=(uintptr_t)va_arg(args,void*);
            else if(sign){intmax_t v;
                switch(mod){case h:v=(short)va_arg(args,int);break;case hh:v=(signed char)va_arg(args,int);break;
                    case l:v=va_arg(args,long);break;case ll:v=va_arg(args,long long);break;
                    case z:case t:v=va_arg(args,ptrdiff_t);break;case j:v=va_arg(args,intmax_t);break;
                    default:v=va_arg(args,int);}
                value=(uintmax_t)v;if(v<0){value=0-value;prefix[prefix_n++]='-';}else if(plus||space)prefix[prefix_n++]=plus?'+':' ';
            }else {switch(mod){case hh:value=(unsigned char)va_arg(args,int);break;case h:value=(unsigned short)va_arg(args,int);break;
                case l:value=va_arg(args,unsigned long);break;case ll:value=va_arg(args,unsigned long long);break;
                case z:case t:value=va_arg(args,size_t);break;case j:value=va_arg(args,uintmax_t);break;default:value=va_arg(args,unsigned);}}
            int radix=spec==L'o'?8:(ptr||spec==L'x'||spec==L'X')?16:10;
            auto r=std::to_chars(buf,buf+sizeof(buf),value,radix);n=r.ptr-buf;
            if(!value&&!precision&&!ptr)n=0;
            if(precision>0&&(size_t)precision>n)extra_zero=precision-n;
            if(spec==L'X')for(size_t i=0;i<n;++i)if(buf[i]>='a')buf[i]-=32;
            if(ptr||(alternate&&radix==16&&value)){prefix[prefix_n++]='0';prefix[prefix_n++]=spec==L'X'?'X':'x';}
            if(alternate&&radix==8&&!extra_zero&&(!n||buf[0]!='0'))extra_zero++;
            if(precision>=0)zero=false;
        }
        size_t body=n+prefix_n+extra_zero,pad=(size_t)width>body?width-body:0;
        if(!left&&!zero&&!out.fill(pad,L' '))return failure(EOVERFLOW);
        for(size_t i=0;i<prefix_n;i++)if(!out.push(prefix[i]))return failure(EOVERFLOW);
        if(!out.fill(extra_zero+(zero&&!left?pad:0),L'0'))return failure(EOVERFLOW);
        for(size_t i=0;i<n;++i)if(!out.push(data[i]))return failure(EOVERFLOW);
        if(left&&!out.fill(pad,L' '))return failure(EOVERFLOW);
    }
    dest[out.len]=0;return out.len>(size_t)INT_MAX?failure(EOVERFLOW):(int)out.len;
}
extern "C" int swprintf(wchar_t *dest,size_t cap,const wchar_t *fmt,...) noexcept {
    va_list ap;va_start(ap,fmt);int n=vswprintf(dest,cap,fmt,ap);va_end(ap);return n;
}
