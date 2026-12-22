# Native Vulkan structure graphs (wire v1)

`gpu.call_vk_graph(client, name, args:bytes, graph:bytes) -> bytes` is a
**kernel-principal-only** graph bridge. Its arguments can contain native
remote Vulkan handle bits and its outputs can contain native Vulkan handles;
graph shape validation is not object ownership validation. This LuOS revision
has no per-process trusted-administrator capability, so the symbol is private
to the kernel principal. The historical raw aliases reject graph-magic
payloads before submission, even when called asynchronously; their previous
relocation-map format remains unchanged.

Ordinary LuOS RMI applications use the checked [owner surface
queries](../../docs/VK_SURFACE_GRAPH.md) for Features2/Properties2, where the
kernel supplies the actual physical device. The native `rmi_vk_graph_call`
helper in `rmi/vk_graph_call.h` remains a wire/test utility for trusted
callers; an ordinary ring-3 call obtains ACCESS under the current policy.
The following example describes the graph encoding for a trusted fixture,
not a public application route:

```c
VkPhysicalDeviceVulkan13Features f13 = {
    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
};
VkPhysicalDeviceVulkan12Features f12 = {
    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
    .pNext = &f13,
};
VkPhysicalDeviceFeatures2 f = {
    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
    .pNext = &f12,
};
uint64_t args[] = {(uint64_t)(uintptr_t)physical_device,
                   (uint64_t)(uintptr_t)&f};
int32_t native = 0;
int status = rmi_vk_graph_call(client, "vkGetPhysicalDeviceFeatures2",
                               args, 2, &native);
```

On RMI success the filled output structures retain their original local
`pNext` pointers. For non-void operations the native VkResult is returned
separately; negative VkResult does not copy back potentially undefined output.
The caller must keep all native argument storage alive and avoid concurrent
mutation throughout a call. Vulkan handle bits are the existing Mesa bridge
remote handle values, not yet per-process capability tokens.

The schema is reproducibly generated from official **Vulkan-Headers v1.3.290**
(`scripts/gen_vk_graph.py /path/to/Vulkan-Headers`): it compiles the official
C declarations to obtain native LP64 `sizeof`, `offsetof`, and `sType` values,
checks each eligible aggregate size against `mesa_vk_structs`, derives
`structextends`, pointer/count relationships from `vk.xml`, and emits only
representable entries. The committed table has 823 structure schemas. This
is not an assertion that all Vulkan commands or these extensions are supported
by an individual driver. The initial command allowlist includes creation of
instance, device, buffer, image, memory, sampler, command pool, fence and
semaphore, plus Features2, Properties2, ImageFormatProperties2 and
Buffer/ImageMemoryRequirements2 queries.

The graph data is capped at 4080 bytes, with separately bounded recursion,
non-overlapping allocated intervals, a 128-region/fixup budget, and up to 64
array elements. Input const arrays and counted struct arrays, null-terminated
strings/string arrays, inline structs, and multi-node `pNext` chains are
encoded as offsets. The server independently checks schema, `sType`,
`structextends`, cardinality, complete buffer ranges, duplicate `pNext` types,
recursion and pointer offsets before compiling a frame. Output graph pointers
are scrubbed by the trusted Mesa host even on failed host calls, and the SDK
checks that the pointer words are zero before restoring local pointer values.

Unknown commands return `RMI_ERR_NOIMPL`; an unsupported/malformed graph shape
or invalid native local argument returns `RMI_ERR_INVAL`. Unions, callbacks,
opaque/OS resource imports, complex registry length formulas, mutable nested
output arrays and arbitrary allocator callbacks are not supported here. The
old typed/raw and built-in Vulkan demo paths retain their existing formats,
apart from refusing the new graph magic through the old raw aliases.
They remain non-isolating legacy interfaces with native object values, not
an alternative to a protected application session. This is not a full
Vulkan loader, memory-mapping contract, or swapchain implementation. The
schema intentionally restricts supported top-level operations to the reviewed
command allowlist. Extend it only after confirming lifetime/return semantics.

Host test: `sh tests/host/vk_graph.sh /path/to/Vulkan-Headers` compiles native
Khronos client structures and runs the actual handler and Mesa frame
compiler in a trusted simulation with scripted Vulkan driver writes; checks a `VkDeviceCreateInfo`
containing two queue nodes/priority arrays and strings plus two feature
`pNext` nodes, and two independent multi-node output query chains
(Features2 and Properties2), including preservation of original pointers.
It also tests the actual RMI access-check function with registration access,
rejects graph packets through both public raw aliases and exercises their
original raw packet format. None of these tests proves a physical GPU run.
