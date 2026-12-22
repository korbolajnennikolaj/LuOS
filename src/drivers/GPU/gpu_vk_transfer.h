/* SPDX-License-Identifier: MIT */
#ifndef LUOS_GPU_VK_TRANSFER_H
#define LUOS_GPU_VK_TRANSFER_H
#include <stdint.h>
#include <stdbool.h>
/* Called under the entered session guard, before buffer/memory cleanup. */
bool gpu_vk_transfer_drop(int owner,int64_t session,bool host_alive);
#endif
