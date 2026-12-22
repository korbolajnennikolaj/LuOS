/* SPDX-License-Identifier: MIT */
#ifndef LUOS_VK_GRAPH_CALL_H
#define LUOS_VK_GRAPH_CALL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Trusted graph wire utility: native scalar/handle bits and local pointers
 * cast through uintptr_t. Returns RMI status separately from VkResult.
 * The generic graph symbol is kernel-principal-only; ordinary RMI processes
 * get ACCESS and should use the owner-bound query helper below. */
int rmi_vk_graph_call(int client,const char *name,const uint64_t *args,unsigned argc,int32_t *vkresult);
/* Only vkGetPhysicalDeviceFeatures2 / vkGetPhysicalDeviceProperties2 on a
 * private native surface. The root is a native VkPhysicalDevice*2 struct
 * with initialized sType/pNext; the bound physical GPU is chosen by the
 * session, not by the caller. Original local pNext pointers are retained. */
int rmi_vk_surface_query_graph(int64_t session,const char *name,void *native_root);
#ifdef __cplusplus
}
#endif
#endif
