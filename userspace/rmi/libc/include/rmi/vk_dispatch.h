/* SPDX-License-Identifier: MIT */
#ifndef LUOS_RMI_VK_DISPATCH_H
#define LUOS_RMI_VK_DISPATCH_H
#include <rmi/vk_standard.h>
#include <rmi/vk_device_resources.h>
#include <rmi/vk_shader_standard.h>
#include <rmi/vk_transfer_standard.h>
#include <rmi/vk_sync_standard.h>
#include <rmi/vk_pipeline_standard.h>
#include <rmi/vk_graphics_standard.h>
#include <rmi/vk_descriptors.h>
#include <rmi/vk_draw_descriptors.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Vulkan procedure-compatible entry points for the LuOS managed SDK. They
 * are intentionally not vkGetInstanceProcAddr or vkGetDeviceProcAddr: there
 * is no public native VkInstance/ICD, no arbitrary device creation, and the
 * local handles of different command profiles are not interchangeable.
 * A non-NULL function means this bounded adapter is implemented, not that
 * every Khronos argument, feature, pNext chain or extension is supported. */
static inline PFN_vkVoidFunction rmi_vk_dispatch_get_physical_proc(const char *name) {
    if(!name)return NULL;
    PFN_vkVoidFunction f=rmi_vk_sync_get_physical_proc(name);if(f)return f;
    if(strncmp(name,"vkGetPhysicalDevice",19)!=0)return NULL;
    return rmi_vk_standard_get_proc(name);
}
/* Instance-scope physical-device queries on an existing managed session.
 * Instance creation, enumeration and native instance handles are not exposed. */
static inline PFN_vkVoidFunction rmi_vk_dispatch_get_instance_proc(const char *name) {
    return rmi_vk_dispatch_get_physical_proc(name);
}
static inline PFN_vkVoidFunction rmi_vk_dispatch_get_device_proc(const char *name) {
    if(!name||strncmp(name,"vkGetPhysicalDevice",19)==0||rmi_vk_sync_get_physical_proc(name))return NULL;
    PFN_vkVoidFunction f=rmi_vk_standard_get_proc(name);if(f)return f;
    f=rmi_vk_device_resources_get_proc(name);if(f)return f;
    f=rmi_vk_shader_get_proc(name);if(f)return f;
    f=rmi_vk_sync_get_device_proc(name);if(f)return f;
    f=rmi_vk_transfer_get_proc(name);if(f)return f;
    f=rmi_vk_pipeline_get_proc(name);if(f)return f;
    f=rmi_vk_graphics_get_proc(name);if(f)return f;
    f=rmi_vk_descriptors_get_proc(name);if(f)return f;
    return rmi_vk_draw_descriptors_get_proc(name);
}
#ifdef __cplusplus
}
#endif
#endif
