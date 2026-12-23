// SPDX-License-Identifier: MIT
#include "rmi_libc.h"
#include <rmi/loopdatagram.h>
static rmi_space_t loop;
static rmi_value_t number(int x) { rmi_value_t v={0};v.type=RMI_INT;v.u.i=x;return v; }
static int call(const char *op,rmi_value_t *a,int na,rmi_value_t *o,int no) {
    int n=0,r=rmi_call(rmi_libc_space(&loop,"loopdatagram"),op,a,na,o,no,&n);
    if(r==RMI_ERR_ACCESS){errno=EBADF;return -1;}
    if(r==RMI_ERR_EXIST){errno=98;return -1;} /* EADDRINUSE */
    if(r==RMI_ERR_TOOBIG){errno=90;return -1;} /* EMSGSIZE */
    if(r)return rmi_libc_fail(r);
    if(n!=no){errno=EIO;return -1;}return 0;
}
static int one(const char *op,rmi_value_t *a,int na) {
    rmi_value_t out={0};if(call(op,a,na,&out,1))return -1;
    if(out.type!=RMI_INT || out.u.i<0 || out.u.i>INT32_MAX){errno=EIO;return -1;}
    return (int)out.u.i;
}
int rmi_loop_open(int family){rmi_value_t a=number(family);return one("open",&a,1);}
int rmi_loop_bind(int fd,int port,int specific){rmi_value_t a[]={number(fd),number(port),number(specific)};return one("bind",a,3);}
int rmi_loop_v6only(int fd,int flag){rmi_value_t a[]={number(fd),number(flag)};return one("v6only",a,2);}
int rmi_loop_info(int fd,struct rmi_loop_info *v) {
    if(!v){errno=EINVAL;return -1;}
    rmi_value_t a=number(fd),o[4]={{0}};if(call("info",&a,1,o,4))return -1;
    for(int i=0;i<4;i++)if(o[i].type!=RMI_INT){errno=EIO;return -1;}
    if((o[0].u.i!=4 && o[0].u.i!=6) || o[1].u.i<0 || o[1].u.i>65535 ||
       o[2].u.i<0 || o[2].u.i>1 || o[3].u.i<0 || o[3].u.i>INT32_MAX){errno=EIO;return -1;}
    *v=(struct rmi_loop_info){o[0].u.i,o[1].u.i,o[2].u.i,o[3].u.i};return 0;
}
int rmi_loop_send(int fd,int family,int port,const void *buf,unsigned bytes) {
    if((!buf && bytes) || bytes>RMI_LOOP_MAX_DATAGRAM){errno=bytes>RMI_LOOP_MAX_DATAGRAM?90:EINVAL;return -1;}
    rmi_value_t a[]={number(fd),number(family),number(port),{0}};
    a[3].type=RMI_BYTES;a[3].u.b.data=buf;a[3].u.b.len=bytes;int r=one("send",a,4);
    if(r>=0 && (unsigned)r!=bytes){errno=EIO;return -1;}return r;
}
int rmi_loop_recv(int fd,int *family,int *port,void *buf,unsigned cap) {
    if(!family || !port || (!buf && cap)){errno=EINVAL;return -1;}
    if(cap>RMI_LOOP_MAX_DATAGRAM)cap=RMI_LOOP_MAX_DATAGRAM;
    rmi_value_t a[]={number(fd),number((int)cap)},o[3]={{0}};
    if(call("receive",a,2,o,3))return -1;
    if(o[0].type!=RMI_INT || (o[0].u.i!=4 && o[0].u.i!=6) || o[1].type!=RMI_INT ||
        o[1].u.i<1 || o[1].u.i>65535 || o[2].type!=RMI_BYTES || o[2].u.b.len>cap ||
        (o[2].u.b.len && !o[2].u.b.data)){errno=EIO;return -1;}
    *family=o[0].u.i;*port=o[1].u.i;if(o[2].u.b.len)memcpy(buf,o[2].u.b.data,o[2].u.b.len);
    return (int)o[2].u.b.len;
}
