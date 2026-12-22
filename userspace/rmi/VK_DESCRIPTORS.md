# Owner-bound uniform-buffer descriptors

`<rmi/vk_descriptors.h>` exposes the official Vulkan-header signatures of
`vkCreateDescriptorSetLayout`, `vkDestroyDescriptorSetLayout`,
`vkCreateDescriptorPool`, `vkDestroyDescriptorPool`,
`vkAllocateDescriptorSets`, `vkFreeDescriptorSets` and
`vkUpdateDescriptorSets`. Use `rmi_vk_descriptors_get_proc` or the managed
device procedure resolver; this is not a loader ICD. Initialize the
application-local `VkDevice` with `rmi_vk_device_resources_bind` against
the owner surface session. A result returned by this interface is mapped
from the RMI status; the exact last RMI status is separately available
with `rmi_vk_device_resources_status`.

The descriptor subset is set index 0, up to 4 distinct uniform buffer
bindings numbered 0–3, descriptor count exactly 1 per binding, vertex or
fragment stage (or both). Layouts and pools are real Vulkan objects on the
managed device. Pools may use `VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT`
or no flags. Each allocation and free admits up to eight sets. Each update
admits up to sixteen nonoverlapping writes. Each write refers to an owner
managed uniform buffer with bound memory and a 16-byte range; the
offset must meet the real device's `minUniformBufferOffsetAlignment`.
No allocator callbacks, extension chains, mutable descriptors, dynamic
offsets, copies, descriptor arrays or other descriptor types are admitted.

All layouts, pools, sets and referenced buffers are independently resolved
by owner/session/device token under the session guard. The application
cannot supply native VkDescriptorSet/VkBuffer values or host addresses.
Each successful update retains its managed buffer reference until
replacement, individual set free, or pool destruction. Buffer destruction
or writes while referenced fail explicitly. A set referenced by command
recording cannot be modified/freed, and a referenced layout cannot be
destroyed. Pool destruction frees all admitted sets unless they are
referenced by recording. Command and pipeline integration uses the
kernel-only reference and mask interfaces; applications cannot use those
native handles directly.

`userspace/rmi/examples/vk_descriptor_test.c` exercises the Vulkan-header
signatures, pool/set allocation limits, actual buffer allocation/binding,
descriptor update, replacement and ownership refusal on a software
surface. Rendering uses the managed graphics pipeline and admitted
shader policy, not arbitrary descriptor layouts or shader access to
resources.


The typed graphics path accepts a real VkPipelineLayout with one 64-byte
vertex push-constant range, offset 0, and zero or one managed descriptor
layout. Obtain the session's managed VkRenderPass and extent with
`rmi_vk_managed_render_pass`. `PFN_vkCreateGraphicsPipelines` accepts
one pair of shader stages, single fixed vertex binding (two RGB32F attributes),
one fixed full-surface viewport/scissor, single-sample color/depth, subpass
0 and the documented raster/blend state; it rejects unsupported create-info
fields. Created pipelines do not retain their input shader modules.
`PFN_vkCmdBindDescriptorSets` accepts either a compatible live public
pipeline-layout token or the managed pipeline's layout accessor. The command
retains a referenced set through the driver's completion fence. Unrelated or
stale layouts are not forwarded to Mesa.
