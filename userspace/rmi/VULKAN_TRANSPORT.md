# Typed Vulkan transport: bounded flat calls

`gpu.call_vk` and `gpu.batch_vk` still use the existing argument records. For known output pointers use `Out(bytes)` (zero-filled) or `Bytes(seed)` (INOUT). The result consists of successive output regions in argument order, followed by the 8-byte scalar return, if the signature has one. Treat all output values and VkResult according to the called Vulkan function; no driver was used by these transport tests. The result is not a native Vulkan struct graph. Legacy typed/native Vulkan
handle bits are remote host objects and are not an application-isolation
boundary, even when the argument shapes and lengths are validated. Private
surface applications use owner tokens instead; see [VK_SURFACE.md](VK_SURFACE.md).

For count/array enumeration: first pass `Out(4), Null`; next pass seed the count with `Bytes(count.to_le_bytes())` and declare the exact array capacity with `Out(count * sizeof(element))`. The allocated result is capacity-sized; interpret only the number of elements indicated by returned count. An empty array can use the first pass again. The encoder rejects sizes exceeding the existing batch limit rather than silently truncating. A flat OUT structure requiring an sType should use seeded `Bytes` with the correct sType and a NULL pNext. Raw/native packed calls keep the existing offset and scratch sentinel ABI and do not acquire a public mapped-memory contract from this patch.

Known opcodes without signatures, typed `vkMapMemory`, typed function-address queries and typed debug messenger creation return `RMI_ERR_NOIMPL`. Typed structures with pointers/callbacks or unsupported output kinds also return `NOIMPL`: complex structures still require explicit raw relocation packing. `gpu.vk_sig` appends `typed=flat` or `typed=noimpl` to its former result. This is a wire-format indication, not runtime Vulkan version/device compatibility. This legacy flat route does not provide complete Registry-generated
marshaling, loader trampolines, shared mapped memory or remote-handle
ownership checks. The separate [graph bridge](VULKAN_GRAPH.md) handles
selected pNext shapes but is kernel-principal-only; its magic is not
accepted by the old raw aliases. The checked public session has two
owner-bound physical-device graph queries and dedicated-buffer DMA views,
not a generic raw Vulkan object ABI.

`vkWaitForFences` is appended to the opcode list. It accepts a scalar device, scalar fence count, `Bytes` of 8-byte fence handles, scalar VK_TRUE/VK_FALSE, and scalar timeout in nanoseconds. It is intentionally synchronous-only, for finite timeouts <= 1 second so a single host wait cannot indefinitely block other command processing. For larger timeouts, an SDK must use a monotonic clock and loop on `VK_TIMEOUT`, recomputing the remaining deadline (or repeating 1-second waits for `UINT64_MAX`), stopping immediately on any other VkResult. For timeout zero, issue one poll. This boundary is not the full Vulkan infinite-wait ABI; the C SDK wrapper <rmi/vk_wait.h> implements this loop. `vkResetFences` uses an input array, not an output. Other existing synchronous Vulkan calls may still block on the Mesa worker and need separate auditing.

Host regression: `sh tests/host/vk_transport.sh`. Tests use the actual encoder and frame compiler without a driver. They do not execute Vulkan GPU commands.
