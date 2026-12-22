/* SPDX-License-Identifier: MIT */
#ifndef LUOS_VK_QUERY_WIRE_H
#define LUOS_VK_QUERY_WIRE_H
/* LP64 Vulkan 1.0 pointer-free physical device query structures. The
 * request is entirely scalar; outputs contain no native handle or pointer.
 * All Vulkan results are delivered separately from the transport status. */
#define RMI_VK_QUERY_PROPERTIES 1
#define RMI_VK_QUERY_FEATURES 2
#define RMI_VK_QUERY_MEMORY 3
#define RMI_VK_QUERY_FORMAT 4
#define RMI_VK_QUERY_QUEUE_FAMILIES 5
#define RMI_VK_QUERY_IMAGE_FORMAT 6
#define RMI_VK_QUERY_MAX_FAMILIES 32
#endif
