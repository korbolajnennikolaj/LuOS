# Typed Vulkan procedure adapters for managed RMI surfaces

The combined resolver lives in `<rmi/vk_dispatch.h>`. Call
`rmi_vk_dispatch_get_instance_proc` for the managed physical queries and
`rmi_vk_dispatch_get_device_proc` for device/queue/command procedures.
Dispatchable device, physical and command handles are local SDK wrappers;
non-dispatchable tokens are resolved and owner-checked by the kernel on
every use. There is no ELF shared Vulkan loader or drop-in Linux ICD.
Use only these local procedures with these handles. Transfer command buffers
and the managed graphics recording wrapper are distinct profiles; a supported
procedure does not imply it is legal with any wrapper or arbitrary pNext.
Consult [the native graphics interface guide](GPU_PORTING.md) for all profiles.

`<rmi/vk_standard.h>` can be used alongside the official Khronos Vulkan SDK
headers. It provides genuine `PFN_vk*` signatures for these commands:

| Procedure | Managed surface operation |
| --- | --- |
| `vkGetPhysicalDeviceProperties` | Owner-bound pointer-free physical device properties |
| `vkGetPhysicalDeviceFeatures` | Owner-bound backend feature bits |
| `vkGetPhysicalDeviceMemoryProperties` | Owner-bound physical memory types/heaps |
| `vkGetPhysicalDeviceFormatProperties` | Core-format backend capability flags |
| `vkGetPhysicalDeviceQueueFamilyProperties` | Two-call count and bounded INOUT family-array query |
| `vkGetPhysicalDeviceImageFormatProperties` | Core-format image capability, native VkResult separately from RMI status |
| `vkGetPhysicalDeviceFeatures2` | Owner-bound physical-device OUT graph, initialized `sType` and supported `pNext` |
| `vkGetPhysicalDeviceProperties2` | Owner-bound physical-device OUT graph, initialized `sType` and supported `pNext` |
| `vkCmdDraw` | Bound managed graphics pipeline, vertex/instance ranges, matrix push constants |
| `vkCmdDrawIndexed` | Bound managed graphics pipeline, uploaded indices, signed base vertex, instance range and matrix push constants |

`rmi_vk_standard_get_proc(name)` returns a procedure for those names, otherwise
NULL. This is not a Vulkan loader, `vkGetInstanceProcAddr`, an ICD, or an
advertisement of all Vulkan 1.0/1.1 functions. The pointer-free query wire accepts Vulkan core formats 1–184, core image types and tiling, core image usage flags and only mutable-format/cube-compatible creation flags. Pointer/length relationships are checked by the transport. Queue-family queries with NULL arrays return the count; non-NULL arrays return up to the caller capacity and update the count. The current surface service supports up to 32 backend queue families. No backend device extension names are exposed as supported managed extensions. Unsupported input returns a separate RMI error; successful image-format queries return the actual native VkResult. Backend physical-device facts
do not indicate the functionality available to a managed RMI application.
The surface is opened and recording is prepared by the existing RMI API.

Example for an already opened owner session:

```c
#include <rmi/vk_standard.h>
rmi_vk_standard_physical_t physical_storage;
VkPhysicalDevice physical;
int rc = rmi_vk_standard_physical_bind(&physical_storage, session, &physical);
if (rc != RMI_OK) return rc;
PFN_vkGetPhysicalDeviceProperties2 properties =
    (PFN_vkGetPhysicalDeviceProperties2)rmi_vk_standard_get_proc("vkGetPhysicalDeviceProperties2");
VkPhysicalDeviceProperties2 props = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
properties(physical, &props);
rc = rmi_vk_standard_physical_status(&physical_storage);
rmi_vk_standard_physical_unbind(&physical_storage);
if (rc != RMI_OK) return rc;
```

For drawing, allocate `rmi_vk_standard_command_t` storage, initialize it with
`rmi_vk_standard_command_bind` (GPU RMI space, session, current command token,
managed pipeline token, 16-float matrix, output `VkCommandBuffer`), then call
`PFN_vkCmdDraw` or `PFN_vkCmdDrawIndexed` exactly as declared by Vulkan. The
recording must already be in its managed renderpass. Check
`rmi_vk_standard_command_status` immediately after each void call; it is the
last RMI status, not a VkResult. External synchronization is required when
sharing a command wrapper, and physical-wrapper status queries must be
performed before another call overwrites the status. Unbind before reusing
the storage, after recording or before closing the session. Binding local
storage does not create Vulkan objects or validate remote tokens; the actual
RMI use checks owner, token and phase. Do not copy/move live wrapper storage
or use its pointer with ordinary Vulkan implementations.

The native host contract test uses the official Vulkan headers to check the
PFN signatures and marshalled parameter ordering, NULL for unsupported
procedures, local owner/type invalidation and separate transport error paths.
Its RMI transport is stubbed, unlike the real GPU integration tests.

```sh
cc -std=c11 -O2 -Wall -Wextra -Werror -I/path/to/Vulkan-Headers/include \
   -Iuserspace/rmi/libc/include -Isrc/components/RMI \
   tests/host/vk_standard_bindings.c -o /tmp/vk_standard_bindings
/tmp/vk_standard_bindings
```
