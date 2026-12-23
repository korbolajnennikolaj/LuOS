// SPDX-License-Identifier: MIT
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
/* wchar_t is UCS-4 on x86-64. The POSIX C locale has a stateless ASCII
 * multibyte encoding; explicit UTF conversions are handled by iconv. */
wchar_t *wmemcpy(wchar_t *restrict d,const wchar_t *restrict s,size_t n){return memcpy(d,s,n*sizeof(*s));}
wchar_t *wmemmove(wchar_t *d,const wchar_t *s,size_t n){return memmove(d,s,n*sizeof(*s));}
wchar_t *wmemset(wchar_t *d,wchar_t c,size_t n){for(size_t i=0;i<n;i++)d[i]=c;return d;}
wchar_t *wmemchr(const wchar_t *s,wchar_t c,size_t n){for(size_t i=0;i<n;i++)if(s[i]==c)return (wchar_t*)&s[i];return NULL;}
size_t wcslen(const wchar_t *s){const wchar_t *p=s;while(*p)++p;return p-s;}
int wcscmp(const wchar_t *a,const wchar_t *b){while(*a&&*a==*b){a++;b++;}return (*a>*b)-(*a<*b);}
wint_t btowc(int c){return (unsigned)c<128?(wint_t)c:WEOF;}
int wctob(wint_t c){return c<128?(int)c:EOF;}
size_t mbrtowc(wchar_t *restrict wc,const char *restrict s,size_t n,mbstate_t *restrict state){
    (void)state;if(!s)return 0;if(!n)return (size_t)-2;unsigned c=(unsigned char)*s;
    if(c>127){errno=EILSEQ;return (size_t)-1;}if(wc)*wc=(wchar_t)c;return !!c;
}
size_t wcrtomb(char *restrict s,wchar_t wc,mbstate_t *restrict state){(void)state;
    if(!s)return 1;if((unsigned)wc>127){errno=EILSEQ;return (size_t)-1;}*s=(char)wc;return 1;}
size_t mbsnrtowcs(wchar_t *restrict out,const char **restrict src,size_t n,size_t cap,mbstate_t *restrict state){
    (void)state;const char *s=*src;size_t i=0;while(i<n&&(!out||i<cap)){
        unsigned c=(unsigned char)s[i];if(c>127){if(out)*src=s+i;errno=EILSEQ;return (size_t)-1;}
        if(out)out[i]=c;if(!c){if(out)*src=NULL;return i;}++i;
    }if(out)*src=s+i;return i;
}
size_t mbsrtowcs(wchar_t *restrict o,const char **restrict s,size_t cap,mbstate_t *restrict st){return mbsnrtowcs(o,s,SIZE_MAX,cap,st);}
size_t wcsnrtombs(char *restrict out,const wchar_t **restrict src,size_t n,size_t cap,mbstate_t *restrict state){
    (void)state;const wchar_t *s=*src;size_t i=0;while(i<n&&(!out||i<cap)){
        unsigned c=(unsigned)s[i];if(c>127){if(out)*src=s+i;errno=EILSEQ;return (size_t)-1;}
        if(out)out[i]=(char)c;if(!c){if(out)*src=NULL;return i;}++i;
    }if(out)*src=s+i;return i;
}
size_t wcsrtombs(char *restrict o,const wchar_t **restrict s,size_t cap,mbstate_t *restrict st){return wcsnrtombs(o,s,SIZE_MAX,cap,st);}
wint_t getwc(FILE *f){int c=fgetc(f);if(c!=EOF&&(unsigned)c>=128){errno=EILSEQ;return WEOF;}return c==EOF?WEOF:(wint_t)c;}
wint_t putwc(wchar_t c,FILE *f){if((unsigned)c>127){errno=EILSEQ;return WEOF;}return fputc((int)c,f)==EOF?WEOF:(wint_t)c;}
wint_t ungetwc(wint_t c,FILE *f){if(c>127)return WEOF;return ungetc((int)c,f)==EOF?WEOF:c;}
