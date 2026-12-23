# Owner-managed Vulkan transfer procedures

The native Vulkan resource device in `<rmi/vk_device_resources.h>` accepts
`rmi_vk_transfer_bind(device, &queue_family)` from
`<rmi/vk_transfer_standard.h>`. It returns the actual graphics queue family
of the already selected Mesa device. The unified resolver
`rmi_vk_dispatch_get_device_proc` from `<rmi/vk_dispatch.h>` exposes the
Khronos PFN types for the following functions (queue lookup is verified by
the synchronization adapter):

- vkGetDeviceQueue (selected family, queue index 0)
- vkCreateCommandPool, vkDestroyCommandPool, vkResetCommandPool
- vkAllocateCommandBuffers, vkFreeCommandBuffers, vkResetCommandBuffer
- vkBeginCommandBuffer, vkEndCommandBuffer
- vkCmdFillBuffer, vkCmdCopyBuffer
- vkCreateFence, vkDestroyFence, vkGetFenceStatus, vkResetFences, vkWaitForFences
- vkQueueSubmit

These are procedure-compatible adapters to the protected `gpu_vk_transfer`
RMI service, not native ICD handles or Vulkan loader entry points. The
kernel creates actual command pools, primary command buffers and queue
submissions on the selected Mesa device. Up to four pools per owner
session and four command buffers per pool are admitted. A recording may
retain 64 resource references. One primary command buffer per allocation
and submit, one region per copy, no custom allocator or pNext chains,
no semaphore, and only the selected graphics
queue are admitted. The transfer implementation restricts pool flags to
TRANSIENT and RESET_COMMAND_BUFFER; command begin accepts zero flags or
ONE_TIME_SUBMIT. Reset supports RELEASE_RESOURCES. Re-record through an
explicit reset.

QueueSubmit does not merely enqueue a transport message. It submits a real
VkCommandBuffer with a private VkFence, or an owner fence supplied by the
caller. It waits for that fence and returns
only after successful completion. A failed or ambiguous submission
revokes the owner session and retires its exclusive Mesa process.
Conservative Vulkan memory barriers order host writes, transfer reads and
writes, and host readback. The resource provider rejects access to buffer
memory while any recording references it, including after a successful
submission until the command buffer or pool is reset, freed or destroyed.
References are released before resource cleanup on session close or owner
exit. Range/usage checks and nonoverlapping same-buffer copy are enforced
by the kernel; resource binding disallows aliases of the same memory range.

Fence creation supports the ordinary signaled and unsignaled initial states.
One session can hold 16 fences. Wait and reset validate the full input set
before operating on it; duplicate or cross-session tokens are rejected.
Finite and infinite waits use bounded Mesa wait slices, releasing the
session lock between slices so another owner thread can submit work.
As required by Vulkan, callers synchronize fence destruction/reset against
concurrent use. Closing a session destroys its remaining native fences.

Use rmi_vk_transfer_command_status() to check the status of void recording
procedures; the adapter rejects submission after a failed recording command.
Use rmi_vk_device_resources_status() to check device-level void procedures.
The application must externally synchronize one adapter's local device
storage, keep it alive, and call rmi_vk_transfer_unbind(device) before
unbinding the device resource wrapper. Command handles are application-local
proxies; buffer/pool/memory handles are owner tokens; neither may be used
with a system Vulkan loader.

Native regression: `userspace/rmi/examples/vk_transfer_contract.c`.
The program opens an ordinary software Vulkan session, allocates two
ordinary host-coherent VkBuffers, uploads a varying 64 KiB pattern, fills
a subrange with vkCmdFillBuffer, copies the full buffer with vkCmdCopyBuffer,
submits with native fence completion, releases command references, and
compares every returned word. It also checks attempted range/overlap
violations, destruction/readback while referenced, and stale command
tokens. No external GPU is required for this software path.

Binary semaphore submission accepts one submit batch, zero or one primary
command, and up to four waits and four signals. Each semaphore is an owner,
session and device-scoped token. Waits must have a completed producer on this
synchronously retired queue, and duplicate waits or already-signaled outputs
are rejected. There are no native pointers in public packets. A synchronization
only submit still reaches the native Vulkan queue. WSI acquisition/presentation
can signal or consume these same objects under the entered session guard.
