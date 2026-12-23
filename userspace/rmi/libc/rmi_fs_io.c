// SPDX-License-Identifier: MIT
#include "rmi_libc.h"
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define CWD (-100)
#define RM_DIR 0x200
#define CHUNK 16384
#define PATH_CAP 4096
static rmi_space_t fs;
static rmi_value_t num(int64_t x){rmi_value_t v={0};v.type=RMI_INT;v.u.i=x;return v;}
static rmi_value_t str(const char *s){rmi_value_t v={0};v.type=RMI_STR;v.u.s=s;return v;}
static int invoke(const char *name,rmi_value_t *args,int n,rmi_value_t *out){
    int nr=0;int r=rmi_call(rmi_libc_space(&fs,"fs"),name,args,n,out,1,&nr);
    if(r==RMI_ERR_EXIST){errno=EEXIST;return -1;}
    if(r)return rmi_libc_fail(r);
    if(nr!=1){errno=EIO;return -1;}return 0;
}
static long scalar(const char *name,rmi_value_t *args,int n){
    rmi_value_t v={0};if(invoke(name,args,n,&v))return -1;
    if(v.type!=RMI_INT||v.u.i<0){errno=EIO;return -1;}return v.u.i;
}
int fcntl(int fd,int cmd,...){
    if(fd<0){errno=EBADF;return -1;}
    int arg=0;
    switch(cmd){
        case 1:case 3:break; /* F_GETFD, F_GETFL */
        case 0:case 2:case 4:case 1030:{ /* duplicate or integer flags */
            va_list ap;va_start(ap,cmd);arg=va_arg(ap,int);va_end(ap);break;
        }
        default:errno=EOPNOTSUPP;return -1;
    }
    rmi_value_t a[]={num(fd),num(cmd),num(arg)};
    long result=scalar("fd_control",a,3);
    if(result<0 && errno==ENOENT)errno=EBADF;
    return (int)result;
}
extern __typeof(fcntl) fcntl64 __attribute__((alias("fcntl")));
int openat(int dir,const char *path,int flags,...){
    if(!path){errno=EFAULT;return -1;}
    unsigned mode=0;
    if(flags&O_CREAT){va_list ap;va_start(ap,flags);mode=va_arg(ap,unsigned);va_end(ap);}
    rmi_value_t a[]={num(dir),str(path),num(flags),num(mode&07777)};
    long fd=scalar("open_at",a,4);return (int)fd;
}
int open64(const char *p,int flags,...){
    unsigned mode=0;if(flags&O_CREAT){va_list ap;va_start(ap,flags);mode=va_arg(ap,unsigned);va_end(ap);}
    return openat(CWD,p,flags,mode);
}
extern __typeof(openat) openat64 __attribute__((alias("openat")));
int unlinkat(int dir,const char *p,int flags){
    if(!p){errno=EFAULT;return -1;}if(flags && flags!=RM_DIR){errno=EINVAL;return -1;}
    rmi_value_t a[]={num(dir),str(p),num(!!flags)};return (int)scalar("unlink_at",a,3);
}
long readlinkat(int dir,const char *p,char *dst,size_t cap){
    if(!p||!dst){errno=EFAULT;return -1;}if(!cap){errno=EINVAL;return -1;}
    rmi_value_t a[]={num(dir),str(p)},v={0};if(invoke("readlink_at",a,2,&v))return -1;
    if(v.type!=RMI_BYTES || (v.u.b.len && !v.u.b.data)){errno=EIO;return -1;}
    size_t n=v.u.b.len<cap?v.u.b.len:cap;if(n)memcpy(dst,v.u.b.data,n);return (long)n;
}
long readlink(const char *p,char *dst,size_t cap){return readlinkat(CWD,p,dst,cap);}
int fdatasync(int fd){rmi_value_t a=num(fd);return (int)scalar("sync_file",&a,1);}
extern __typeof(fdatasync) fsync __attribute__((alias("fdatasync")));
static long atio(int fd,void *buf,size_t count,long offset,int write_mode){
    if(offset<0 || count>(uint64_t)INT64_MAX-(uint64_t)offset){errno=EINVAL;return -1;}
    if(!buf && count){errno=EFAULT;return -1;}
    size_t done=0;
    do{
        unsigned take=count-done>CHUNK?CHUNK:(unsigned)(count-done);
        rmi_value_t a[]={num(fd),num(offset+(int64_t)done),{0}},out={0};
        unsigned n;
        if(write_mode){
            a[2].type=RMI_BYTES;a[2].u.b.data=take?(unsigned char *)buf+done:NULL;a[2].u.b.len=take;
            long wrote=scalar("write_at",a,3);
            if(wrote<0)return done?(long)done:-1;
            if(wrote>take){errno=EIO;return done?(long)done:-1;}n=(unsigned)wrote;
        }else{
            a[2]=num(take);if(invoke("read_at",a,3,&out))return done?(long)done:-1;
            if(out.type!=RMI_BYTES||out.u.b.len>take||(out.u.b.len && !out.u.b.data)){
                errno=EIO;return done?(long)done:-1;
            }
            n=out.u.b.len;if(n)memcpy((unsigned char*)buf+done,out.u.b.data,n);
        }
        done+=n;if(n<take)break;
    }while(done<count);
    return (long)done;
}
long pread(int fd,void *p,size_t n,long off){return atio(fd,p,n,off,0);}
long pwrite(int fd,const void *p,size_t n,long off){return atio(fd,(void*)p,n,off,1);}
extern __typeof(pread) pread64 __attribute__((alias("pread")));
extern __typeof(pwrite) pwrite64 __attribute__((alias("pwrite")));
int ftruncate64(int fd,long n){return ftruncate(fd,n);}

char *realpath(const char *path,char *out){
    if(!path || !*path){errno=path?ENOENT:EINVAL;return NULL;}
    char pending[PATH_CAP], cur[PATH_CAP], target[PATH_CAP];size_t plen=strnlen(path,PATH_CAP);
    if(plen>=PATH_CAP){errno=ENAMETOOLONG;return NULL;}
    memcpy(pending,path,plen+1);
    if(path[0]=='/')strcpy(cur,"/");else if(!getcwd(cur,sizeof(cur)))return NULL;
    unsigned followed=0;char *p=pending;
    for(;;){
        while(*p=='/')p++;
        if(!*p)break;
        size_t n=strcspn(p,"/");const char *rest=p+n;
        int needs_dir=!!*rest;
        if(n==1 && p[0]=='.'){p+=n;continue;}
        if(n==2 && !memcmp(p,"..",2)){
            char *last=strrchr(cur,'/');if(last && last!=cur)*last=0;else strcpy(cur,"/");
            p+=n;continue;
        }
        size_t used=strlen(cur),parent=used;
        if(used+n+2>sizeof(cur)){errno=ENAMETOOLONG;return NULL;}
        if(used!=1)cur[used++]='/';
        memcpy(cur+used,p,n);cur[used+n]=0;
        struct stat st;if(lstat(cur,&st))return NULL;
        if(S_ISLNK(st.st_mode)){
            if(++followed>40){errno=40;return NULL;} /* ELOOP */
            long got=readlink(cur,target,sizeof(target));if(got<0)return NULL;
            size_t remain=strlen(rest);
            if((size_t)got+remain>=sizeof(pending)){errno=ENAMETOOLONG;return NULL;}
            memmove(pending+got,rest,remain+1);memcpy(pending,target,got);p=pending;
            if(got && target[0]=='/')strcpy(cur,"/");else cur[parent]=0;
            continue;
        }
        if(needs_dir && !S_ISDIR(st.st_mode)){errno=ENOTDIR;return NULL;}
        p+=n;
    }
    if(!out)out=malloc(strlen(cur)+1);
    if(!out){errno=ENOMEM;return NULL;}return strcpy(out,cur);
}

#include <stdio.h>
/* Base-32 characters use five unbiased random bits each. O_EXCL/mkdir is
 * the arbiter, so parallel callers cannot both obtain the same filename. */
static int temporary_name(char *path,int action){
    static const char digits[]="0123456789abcdefghjkmnpqrstvwxyz";
    size_t n=path?strlen(path):0;
    if(n<6 || strcmp(path+n-6,"XXXXXX")){errno=EINVAL;return -1;}
    char *suffix=path+n-6;
    for(unsigned attempt=0;attempt<128;attempt++){
        unsigned char random[6];if(getentropy(random,sizeof(random)))break;
        for(int i=0;i<6;i++)suffix[i]=digits[random[i]&31u];
        if(action==2){
            struct stat st;if(lstat(path,&st)<0 && errno==ENOENT)return 0;
            continue;
        }
        int r=action ? mkdir(path,0700) : openat(CWD,path,O_RDWR|O_CREAT|O_EXCL,0600);
        if(r>=0)return r;
        if(errno!=EEXIST)break;
    }
    memcpy(suffix,"XXXXXX",6);return -1;
}
int mkstemp(char *path){return temporary_name(path,0);}
char *mkdtemp(char *path){return temporary_name(path,1)<0?NULL:path;}
char *tmpnam(char *dst){
    static _Thread_local char buffer[20];
    if(!dst)dst=buffer;
    strcpy(dst,"/tmp/rmiXXXXXX");
    return temporary_name(dst,2)<0?NULL:dst;
}
FILE *tmpfile(void){
    int fd=(int)scalar("temporary",NULL,0);if(fd<0)return NULL;
    FILE *f=fdopen(fd,"w+b");
    if(!f){int e=errno;close(fd);errno=e;}
    return f;
}
