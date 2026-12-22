/* SPDX-License-Identifier: MIT */
static int vr_shader_object(void *ctx,const rmi_value_t *a,int n,rmi_value_t *ret,int cap) {
    (void)ctx;
    if(!a || n!=2 || a[0].type!=RMI_INT || a[0].u.i<=0)return RMI_ERR_INVAL;
    int owner=vk_surface_owner();if(owner<=0)return RMI_ERR_ACCESS;
    if(a[1].type==RMI_BYTES){
        if(!ret || cap<2)return RMI_ERR_TOOBIG;
        int32_t result;int64_t module;
        int rc=gpu_vk_shader_create(owner,a[0].u.i,a[1].u.b.data,a[1].u.b.len,&result,&module);
        if(rc)return vk_surface_err(rc);
        ret_int(ret,cap,result);ret_int(ret+1,cap-1,module);return 2;
    }
    if(a[1].type!=RMI_INT || a[1].u.i<0)return RMI_ERR_INVAL;
    if(!ret || cap<1)return RMI_ERR_TOOBIG;
    int rc=gpu_vk_shader_destroy(owner,a[0].u.i,a[1].u.i);
    return rc?vk_surface_err(rc):ret_int(ret,cap,0);
}
