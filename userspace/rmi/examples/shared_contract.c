// SPDX-License-Identifier: MIT
/* Run in LuOS from its installed path. Publishes only synthetic test data.
 * The child has a separate address space. It exits holding read-only views. */
#include <rmi/process.h>
#include <rmi/shared.h>
#include <stdio.h>
#include <string.h>

#define BYTES (2u * RMI_SHARED_PAGE)
static int peer(const char *space_name, const char *phase) {
    rmi_space_t sp = rmi_import(RMI_GLOBAL, space_name);
    void *view = NULL;
    if (!sp) return 20;
    if (!strcmp(phase,"deny"))
        return rmi_shared_map(sp,"test",BYTES,RMI_SHARED_RO,&view)==RMI_ERR_ACCESS && !view ? 0 : 21;
    if (rmi_shared_map(sp,"test",BYTES,RMI_SHARED_RW,&view)!=RMI_ERR_ACCESS || view) return 22;
    if (rmi_shared_map(sp,"test",BYTES,RMI_SHARED_RO,&view)) return 23;
    const unsigned char *p = view;
    if (p[0]!=37 || p[RMI_SHARED_PAGE]!=63 || p[BYTES-1]!=100) return 24;
    return 0; /* process teardown releases the VMA */
}

static int child(const char *exe, char *space_name, char *phase) {
    char *args[] = { "peer",space_name,phase,NULL };
    int pid=rmi_process_spawn(exe,args),status=0;
    return pid>0 && rmi_process_wait(pid,&status)==pid && RMI_PROCESS_EXITED(status) && status==0;
}

int main(int argc,char **argv) {
    if (argc==4 && !strcmp(argv[1],"peer")) return peer(argv[2],argv[3]);
    char name[RMI_NAME_MAX];
    snprintf(name,sizeof(name),"test.shared.%d",rmi_process_self());
    rmi_space_t sp = rmi_import(RMI_GLOBAL,name);
    void *view = NULL;
    int r = 1;
    if (!sp || !argc || !argv[0] || !argv[0][0]) return r;
    if (rmi_shared_create(sp,"test",BYTES) || rmi_shared_map(sp,"test",BYTES,RMI_SHARED_RW,&view)) goto done;
    unsigned char *p = view;
    for (unsigned i=0;i<BYTES;i++) if (p[i]) goto done;
    p[0]=37; p[RMI_SHARED_PAGE]=63; p[BYTES-1]=100;
    if (!child(argv[0],name,"deny")) goto done;
    if (rmi_access_set(sp,"test",RMI_ACCESS_PUBLIC_READ) || !child(argv[0],name,"read")) goto done;
    if (rmi_access_set(sp,"test",RMI_ACCESS_PRIVATE) || !child(argv[0],name,"deny")) goto done;
    if (rmi_unload(sp)) goto done;
    sp=0;
    if (p[0]==37 && p[BYTES-1]==100) r=0;
done:
    if (view && rmi_shared_unmap(view,BYTES)) r=2;
    if (sp) rmi_unload(sp);
    printf("RMI shared-view contract: %d\n",r);
    return r;
}
