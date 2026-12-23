/* SPDX-License-Identifier: MIT */
#ifndef LUOS_RMI_VK_WINDOW_H
#define LUOS_RMI_VK_WINDOW_H
#include <vulkan/vulkan_core.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Managed, single-output RMI frontend, not a Linux Vulkan loader or ICD.
 * One application thread owns surface lifecycle. No display lease is taken
 * before an explicit window surface request. A physical-device query reports
 * Mesa's real backing device; admitted *device extensions* are filtered. */
/* Non-registry profile identifiers: the fixed fullscreen surface lacks several
 * Khronos WSI guarantees (FIFO on the CPU target, swapchain recreation). */
#include <rmi/vk_window_profile.h>
PFN_vkVoidFunction VKAPI_CALL rmi_vk_window_get_proc(VkInstance,const char *);
VkResult rmi_vk_window_create_surface(VkInstance,VkSurfaceKHR *);
void VKAPI_CALL rmi_vk_window_destroy_surface(VkInstance,VkSurfaceKHR,const VkAllocationCallbacks *);
#ifdef __cplusplus
}
#endif
#endif
