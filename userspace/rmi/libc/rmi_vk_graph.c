/* SPDX-License-Identifier: MIT */
#include "rmi.h"
#include <stdlib.h>
#include "include/rmi/vk_graph.h"
int rmi_vk_graph_call(int client,const char *name,const uint64_t *args,unsigned argc,int32_t *vkresult) {
    if(client<0 || !name || !args || !vkresult)return RMI_ERR_INVAL;
    if(!vg_command_find(name))return RMI_ERR_NOIMPL;
    struct vg_packet *p=(struct vg_packet*)malloc(sizeof(*p));if(!p)return RMI_ERR_NOMEM;
    if(!vg_pack(p,name,args,argc)){free(p);return RMI_ERR_INVAL;}
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");
    if(!gpu){free(p);return RMI_ERR_NOENT;}
    rmi_value_t a[4]={{0}},r={0};a[0].type=RMI_INT;a[0].u.i=client;
    a[1].type=RMI_STR;a[1].u.s=name;
    a[2].type=RMI_BYTES;a[2].u.b.data=(const uint8_t*)p->args;a[2].u.b.len=argc*8;
    a[3].type=RMI_BYTES;a[3].u.b.data=p->bytes;a[3].u.b.len=p->len+8;
    int n=0,status=rmi_call(gpu,"call_vk_graph",a,4,&r,1,&n);
    if(status==RMI_OK && (n!=1 || r.type!=RMI_BYTES || !vg_unpack(p,r.u.b.data,r.u.b.len,vkresult)))status=RMI_ERR_PROTO;
    rmi_value_free(&r);free(p);return status;
}

int rmi_vk_surface_query_graph(int64_t session,const char *name,void *native_root) {
    if(session<=0 || !name || !native_root)return RMI_ERR_INVAL;
    if(strcmp(name,"vkGetPhysicalDeviceFeatures2") && strcmp(name,"vkGetPhysicalDeviceProperties2"))
        return RMI_ERR_NOIMPL;
    uint64_t args[]={0,(uint64_t)(uintptr_t)native_root};
    struct vg_packet *p=(struct vg_packet*)malloc(sizeof(*p));if(!p)return RMI_ERR_NOMEM;
    if(!vg_pack(p,name,args,2)){free(p);return RMI_ERR_INVAL;}
    rmi_space_t gpu=rmi_import(RMI_NAMED,"gpu");
    if(!gpu){free(p);return RMI_ERR_NOENT;}
    rmi_value_t a[4]={{0}},r={0};a[0].type=RMI_INT;a[0].u.i=session;
    a[1].type=RMI_STR;a[1].u.s=name;
    a[2].type=RMI_BYTES;a[2].u.b.data=(const uint8_t*)p->args;a[2].u.b.len=16;
    a[3].type=RMI_BYTES;a[3].u.b.data=p->bytes;a[3].u.b.len=p->len+8;
    int n=0,status=rmi_call(gpu,"vk_surface_query_graph",a,4,&r,1,&n);
    if(status==RMI_OK && (n!=1 || r.type!=RMI_BYTES || !vg_unpack(p,r.u.b.data,r.u.b.len,NULL)))
        status=RMI_ERR_PROTO;
    rmi_value_free(&r);free(p);return status;
}
