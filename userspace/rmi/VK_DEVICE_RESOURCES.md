# Managed Vulkan buffer and memory procedures

`<rmi/vk_device_resources.h>` (alongside the official Vulkan headers) binds
an application-local `VkDevice` adapter to an existing LuOS owner surface
session. The existing GPU service/host creates the real objects and retains
all native handles. The RMI space `gpu_vk_resources` returns only owner/session
checked opaque tokens. No raw device, buffer, memory or host address is
accepted from the application.

The typed resolver supports the original Khronos `PFN_vkCreateBuffer`,
`PFN_vkDestroyBuffer`, `PFN_vkGetBufferMemoryRequirements`,
`PFN_vkGetBufferMemoryRequirements2` (no caller pNext), `PFN_vkAllocateMemory`,
`PFN_vkFreeMemory` and `PFN_vkBindBufferMemory` signatures. It does not expose a
full Vulkan loader. Unsupported names return NULL. `VkResult` returns reflect
mapped RMI outcomes; `rmi_vk_device_resources_status` gives the exact most
recent transport/profile error (including for void procedures).

Buffer `pNext`, flags and custom allocators are not supported. Exclusive
sharing, ordinary buffer transfer/uniform/storage/index/vertex/indirect usage
bits, and size ≤64 MiB are admitted. The limit is 16 buffer and 16 memory
objects per session, each allocation ≤64 MiB, total allocated memory ≤128 MiB.
Actual Vulkan memory requirements are queried with dedicated-requirements
`pNext`; mandatory dedicated allocation is unsupported. Reported memory type
bits are intersected with currently admitted HOST_VISIBLE and HOST_COHERENT
non-protected/non-lazy memory types, not raw hardware capabilities. Binding
validates type, offset, alignment, actual requirements size, single binding
and nonoverlapping memory ranges. Freeing memory still bound to a buffer is
refused; destroy the buffer first. No native handle aliases are allowed.
Allocated coherent memory is explicitly zeroed in the trusted host before
being admitted to the owner.

The native staged memory APIs are:

```c
int rmi_vk_device_resources_write(VkDevice device, VkDeviceMemory memory,
                                 uint64_t offset, const void *data, uint64_t len);
int rmi_vk_device_resources_read(VkDevice device, VkDeviceMemory memory,
                                uint64_t offset, void *data, uint64_t len);
```

They internally split into ≤4 KiB owner-validated RMI chunks. Each chunk
maps a coherent allocation privately inside the host, copies bytes and
unmaps it. The user never receives the address. These are **not**
`vkMapMemory`/persistent coherent mappings, and failed multi-chunk operations
can leave earlier chunks completed. There is no fake `vkMapMemory` procedure.
CPU access and buffer destruction are refused while a trusted recording or
descriptor retains the buffer. Complete GPU work and reset/free the relevant
command buffer, or release the relevant descriptor reference before reading
or writing that storage. Fence completion alone does not release recorded
references. Device-local-only, noncoherent, imported/exported and protected
allocations are not admitted by this API. Separate dedicated DMA-BUF support
is described in `VK_DEDICATED_BUFFER.md`.

On session teardown the trusted command and descriptor providers first
release their references, then the service destroys owned buffers before
freeing owned memory. If transport or GPU state is uncertain, the exclusive
host is retired rather than attempting to reuse partial objects. A failed
foreign/stale token check does not revoke a valid owner session.

`userspace/rmi/examples/vk_device_resources_test.c` uses the real RMI bindings
to allocate two buffers, checks zero initialization and actual requirements,
binds both to nonoverlapping ranges of one allocation, exercises 32771-byte
staged upload/readback across chunk boundaries, and checks overlap, bound
free, range, cross-type and stale-token refusal. It runs on a software surface
without selecting a physical output. This test is distinct from the GPU
transfer-command test, which verifies actual Vulkan copy operations.
