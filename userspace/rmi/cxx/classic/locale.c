// SPDX-License-Identifier: MIT
/* C and POSIX only, for the matching x86-64 GNU C++ profile. No locale files,
 * DSOs, glibc thread descriptor or Linux service calls are used. */
#define _GNU_SOURCE
#include <langinfo.h>
#include <locale.h>
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <stddef.h>
#include <stdlib.h>
#include <limits.h>
#include <time.h>
#include <wchar.h>
#include <wctype.h>
#include <pthread.h>
static struct __locale_struct classic;
static unsigned short classbits[384];
static int lower[384],upper[384];
static pthread_once_t init=PTHREAD_ONCE_INIT;
static _Thread_local locale_t active;
static void init_c(void){
    for(int i=-128;i<=255;i++){
        int c=i==-1?-1:(unsigned char)i;
        int up=c>='A'&&c<='Z',lo=c>='a'&&c<='z',dig=c>='0'&&c<='9',sp=c==' '||(c>=9&&c<=13);
        int cn=(c>=0&&c<=31)||c==127,gr=c>32&&c<127,pr=c>=32&&c<127;
        int xd=dig||(c>='a'&&c<='f')||(c>='A'&&c<='F');
        classbits[128+i]=(up?_ISupper:0)|(lo?_ISlower:0)|((up||lo)?_ISalpha:0)|(dig?_ISdigit:0)|(xd?_ISxdigit:0)|
            (sp?_ISspace:0)|(pr?_ISprint:0)|(gr?_ISgraph:0)|((c==32||c==9)?_ISblank:0)|(cn?_IScntrl:0)|
            ((gr&&!up&&!lo&&!dig)?_ISpunct:0)|((up||lo||dig)?_ISalnum:0);
        lower[128+i]=up?c+32:c;upper[128+i]=lo?c-32:c;
    }
    classic.__ctype_b=classbits+128;classic.__ctype_tolower=lower+128;classic.__ctype_toupper=upper+128;
    for(size_t i=0;i<sizeof(classic.__names)/sizeof(classic.__names[0]);i++)classic.__names[i]="C";
}
static locale_t c_locale(void){pthread_once(&init,init_c);return &classic;}
static int name_ok(const char *n){return n&&(!*n||!strcmp(n,"C")||!strcmp(n,"POSIX"));}
locale_t __newlocale(int mask,const char *name,locale_t base){
    if(mask==(1<<LC_ALL))mask=LC_ALL_MASK; /* GNU libstdc++ uses the category selector. */
    if(mask&~LC_ALL_MASK||!name||(base&&base!=c_locale())){errno=EINVAL;return NULL;}
    if(!name_ok(name)){errno=ENOENT;return NULL;}return c_locale();
}
locale_t __duplocale(locale_t l){if(l!=LC_GLOBAL_LOCALE&&l!=c_locale()){errno=EINVAL;return NULL;}return c_locale();}
void __freelocale(locale_t l){(void)l;} /* immutable singleton */
locale_t __uselocale(locale_t l){locale_t old=active?active:LC_GLOBAL_LOCALE;
    if(l){if(l!=LC_GLOBAL_LOCALE&&l!=c_locale()){errno=EINVAL;return NULL;}active=l;}return old;}
char *setlocale(int cat,const char *name){
    if(cat<0||cat>LC_IDENTIFICATION){errno=EINVAL;return NULL;}if(name&&!name_ok(name)){errno=ENOENT;return NULL;}return (char*)"C";
}
char *__nl_langinfo_l(nl_item code,locale_t l){if(l!=c_locale()&&l!=LC_GLOBAL_LOCALE){errno=EINVAL;return "";}
    switch(code){
#include "langinfo.inc"
    default:return "";
    }
}
const unsigned short int **__ctype_b_loc(void){c_locale();return &classic.__ctype_b;}
const int **__ctype_tolower_loc(void){c_locale();return &classic.__ctype_tolower;}
const int **__ctype_toupper_loc(void){c_locale();return &classic.__ctype_toupper;}
size_t __ctype_get_mb_cur_max(void){return 1;}
wctype_t __wctype_l(const char *p,locale_t l){(void)l;static const struct {const char *name;unsigned short mask;}
  list[]={{"upper",_ISupper},{"lower",_ISlower},{"alpha",_ISalpha},{"digit",_ISdigit},{"xdigit",_ISxdigit},{"space",_ISspace},{"print",_ISprint},{"graph",_ISgraph},{"blank",_ISblank},{"cntrl",_IScntrl},{"punct",_ISpunct},{"alnum",_ISalnum}};
    for(size_t i=0;i<sizeof(list)/sizeof(*list);i++)if(!strcmp(list[i].name,p))return list[i].mask;return 0;}
int __iswctype_l(wint_t w,wctype_t mask,locale_t l){(void)l;return w<128 && (c_locale()->__ctype_b[w] & mask)!=0;}
wint_t __towupper_l(wint_t w,locale_t l){(void)l;return w>='a'&&w<='z'?w-32:w;}
wint_t __towlower_l(wint_t w,locale_t l){(void)l;return w>='A'&&w<='Z'?w+32:w;}
int __strcoll_l(const char *a,const char *b,locale_t l){(void)l;return strcmp(a,b);}
size_t __strxfrm_l(char *p,const char *s,size_t n,locale_t l){(void)l;size_t len=strlen(s);if(n)memcpy(p,s,len+1<n?len+1:n);return len;}
int __wcscoll_l(const wchar_t *a,const wchar_t *b,locale_t l){(void)l;return wcscmp(a,b);}
size_t __wcsxfrm_l(wchar_t *p,const wchar_t *s,size_t n,locale_t l){(void)l;size_t len=wcslen(s);if(n)wmemcpy(p,s,len+1<n?len+1:n);return len;}
float __strtof_l(const char *s,char **end,locale_t l){(void)l;return strtof(s,end);}
double __strtod_l(const char *s,char **end,locale_t l){(void)l;return strtod(s,end);}
long double strtold_l(const char *s,char **end,locale_t l){(void)l;return strtold(s,end);}
size_t __strftime_l(char *out,size_t n,const char *fmt,const struct tm *tm,locale_t l){(void)l;return strftime(out,n,fmt,tm);}
size_t __wcsftime_l(wchar_t *out,size_t n,const wchar_t *fmt,const struct tm *tm,locale_t l){
    if(!n)return 0;size_t m=wcslen(fmt);char *f=malloc(m+1),*s=malloc(n);if(!f||!s){free(f);free(s);return 0;}
    size_t i;for(i=0;i<m;i++)if((unsigned)fmt[i]>127){free(f);free(s);errno=EILSEQ;return 0;}else f[i]=(char)fmt[i];
    f[m]=0;size_t len=__strftime_l(s,n,f,tm,l);if(len)for(i=0;i<=len;i++)out[i]=(unsigned char)s[i];free(s);free(f);return len;
}
/* POSIX C locale has no translated message catalogs. */
char *dgettext(const char *domain,const char *msg){(void)domain;return (char*)msg;}
char *bind_textdomain_codeset(const char *domain,const char *codeset){(void)domain;
    if(!codeset)return NULL;if(!strcmp(codeset,"ASCII")||!strcmp(codeset,"US-ASCII")||!strcmp(codeset,"ANSI_X3.4-1968"))return (char*)"ASCII";errno=EINVAL;return NULL;}
