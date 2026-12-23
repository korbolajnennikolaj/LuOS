// SPDX-License-Identifier: MIT
#include "rmi_sys.h"
#include <rmi/thread.h>
#include <sys/uio.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define IO_CHUNK 60000u
#define MAX_IOV 1024
static int vector_len(const struct iovec *iov,int count,size_t *len){
    if(count<0||count>MAX_IOV||(count&&!iov)){errno=EINVAL;return -1;}
    size_t total=0;
    for(int i=0;i<count;i++){
        if(iov[i].iov_len&&!iov[i].iov_base){errno=EFAULT;return -1;}
        if(iov[i].iov_len>(size_t)LONG_MAX-total){errno=EINVAL;return -1;}total+=iov[i].iov_len;
    }
    *len=total>IO_CHUNK?IO_CHUNK:total;return 0;
}
/* Gather/scatter one bounded RMI read/write rather than issuing a separate
 * call per vector. Large requests may return a valid short count. */
long writev(int fd,const struct iovec *iov,int count){
    size_t len;if(vector_len(iov,count,&len))return -1;if(!len)return 0;
    unsigned char *buf=malloc(len);if(!buf){errno=ENOMEM;return -1;}
    size_t off=0;for(int i=0;i<count&&off<len;i++){size_t n=iov[i].iov_len<len-off?iov[i].iov_len:len-off;if(n)memcpy(buf+off,iov[i].iov_base,n);off+=n;}
    long r=write(fd,buf,len);free(buf);return r;
}
long readv(int fd,const struct iovec *iov,int count){
    size_t len;if(vector_len(iov,count,&len))return -1;if(!len)return 0;
    unsigned char *buf=malloc(len);if(!buf){errno=ENOMEM;return -1;}
    long r=read(fd,buf,len);
    if(r>0){size_t off=0;for(int i=0;i<count&&off<(size_t)r;i++){size_t n=iov[i].iov_len<(size_t)r-off?iov[i].iov_len:(size_t)r-off;if(n)memcpy(iov[i].iov_base,buf+off,n);off+=n;}}
    free(buf);return r;
}
static int typed_query(const char *method,int fd,int events,int *out){
    rmi_space_t fs=rmi_import(RMI_NAMED,"fs");if(!fs){errno=ENOSYS;return -1;}
    rmi_value_t a[2]={{0}},v={0};a[0].type=RMI_INT;a[0].u.i=fd;a[1].type=RMI_INT;a[1].u.i=events;int n=0;
    int r=rmi_call(fs,method,a,events<0?1:2,&v,1,&n);
    if(r){errno=r==RMI_ERR_NOENT?EBADF:r==RMI_ERR_NOIMPL?ENOTTY:r==RMI_ERR_INVAL?EINVAL:EIO;return -1;}
    if(n!=1||v.type!=RMI_INT||v.u.i<0){errno=EIO;return -1;}
    *out=v.u.i>INT_MAX?INT_MAX:(int)v.u.i;return 0;
}
int ioctl(int fd,unsigned long request,...){
    if(request!=FIONREAD){errno=ENOTTY;return -1;}
    va_list ap;va_start(ap,request);int *out=va_arg(ap,int*);va_end(ap);
    if(!out){errno=EFAULT;return -1;}return typed_query("available",fd,-1,out);
}
static uint64_t now_ms(void){return monotonic_ns()/1000000ull;}
int poll(struct pollfd *fds,nfds_t count,int timeout){
    if(count>MAX_IOV||(count&&!fds)){errno=EINVAL;return -1;}
    uint64_t begin=now_ms();
    for(;;){int ready=0;
        for(nfds_t i=0;i<count;i++){
            fds[i].revents=0;if(fds[i].fd<0)continue;int m=0;
            if(typed_query("poll_fd",fds[i].fd,(unsigned short)fds[i].events,&m))return -1;
            fds[i].revents=(short)m;if(m)ready++;
        }
        if(ready||timeout==0)return ready;
        if(timeout>0&&now_ms()-begin>=(uint64_t)timeout)return 0;
        rmi_thread_testcancel();rmi_sleep_ms(1);
    }
}
