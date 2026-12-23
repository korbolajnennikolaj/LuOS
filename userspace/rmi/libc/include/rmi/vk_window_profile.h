/* SPDX-License-Identifier: MIT */
#ifndef RMI_VK_WINDOW_PROFILE_H
#define RMI_VK_WINDOW_PROFILE_H
#include <vulkan/vulkan_core.h>
#define RMI_VK_MANAGED_SURFACE_NAME "VK_LUOS_managed_surface"
#define RMI_VK_MANAGED_SWAPCHAIN_NAME "VK_LUOS_managed_swapchain"
/* Private and versioned: these bounded transport operations are NOT
 * declarations of full Khronos extensions or general driver conformance. */
#define RMI_VK_PROFILE_RENDER 1u
#define RMI_VK_PROFILE_INDIRECT_FIRST 2u
#define RMI_VK_PROFILE_ROBUST_BUFFER 4u
#define RMI_VK_PROFILE_ROBUST_IMAGE 8u
typedef struct rmi_vk_managed_profile { uint32_t abi_version,native_api_version,flags; } rmi_vk_managed_profile_t;
typedef VkResult (VKAPI_PTR *PFN_rmi_vk_managed_profile)(VkPhysicalDevice,rmi_vk_managed_profile_t *);
#endif
