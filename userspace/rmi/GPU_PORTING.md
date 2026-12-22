# Graphics entry points for native applications

The platform boundary is unchanged: compile a freestanding native ELF and
link librmi.a. Mesa, its Linux dependencies and the graphics device stay
inside the trusted service and kernel. Native applications do not dlopen
the Linux driver, run Linux binaries or dereference remote object addresses.
Existing legacy raw command interfaces are not substitutes for these bindings.
gpu.call_vk_graph remains private to the kernel principal.

| Application interface | Header and capability boundary |
|---|---|
| OpenGL | rmi/gl_standard.h: 189 local standard-signature entry points. Context-specific resolution, core/compatibility, no extension claims. Buffer/texture formats, shader size and query pnames are bounded; see GL_STANDARD.md. |
| EGL | rmi/egl_standard.h: 26 standard-signature functions for display/config/context/window, per-thread state, errors and swap. See EGL_STANDARD.md. |
| Vulkan | Include `<rmi/vk_dispatch.h>` with the vendored official Vulkan-Headers. Resolve the managed physical/device profiles separately. Real physical queries, shader modules, graphics pipeline variants, buffer/memory, primary transfer command recording, descriptor bindings and draw have bounded PFN adapters. Additional surface/WSI operations are native RMI methods, not Khronos entrypoints. |

The supported parameter shapes are as important as the function names. See
[physical/draw](VK_STANDARD.md), [buffers and memory](VK_DEVICE_RESOURCES.md),
[transfer commands](VK_TRANSFER_STANDARD.md), [descriptors](VK_DESCRIPTORS.md),
[managed render targets](VK_SURFACE.md) and [headers](VULKAN_HEADERS.md).
All app-callable names are listed by the inventory below; named hosts and
private stubs in the driver do not count as public adapters.

A managed surface is exclusive. Opening a second independent surface is
rejected, not emulated, while the first is live. EGL can transfer an unbound
context between application threads; different processes can open new sessions
sequentially. There is no concurrent independent display/context/queue
namespace, no standard Vulkan instance/device loader, general descriptor
type system, persistent Vulkan map, arbitrary renderpass/dynamic rendering,
or complete swapchain. Physical-device Vulkan properties and GL_VERSION report
the actual driver; these are not declarations that every corresponding
Khronos command exists in LuOS. EGL does not report conformant EGL 1.x.
There is no CTS certification or physical-hardware validation in this patch.

## Reproduce the inventory

Two measures answer different questions. Against the registry files used for
this release, the managed SDK resolves 189 of 2,985 desktop GL names, 26 of
158 EGL names, and 47 of 851 Vulkan names (including extension aliases).
These are signature adapters with documented argument limits, not the
percentage of real applications that will run. To list the separate checked
RMI service methods and their transport contracts, run:

    python3 scripts/native_graphics_methods.py > managed-methods.tsv

This counts each multiplexed endpoint once and omits the legacy raw GPU API,
administrative commands and the private graph dispatcher. Native and Khronos
counts must not be added together.


Use the official OpenGL-Registry xml/gl.xml, EGL-Registry api/egl.xml and
Vulkan-Headers registry/vk.xml. Save their basenames together:

    python3 scripts/native_graphics_coverage.py REGISTRY_DIRECTORY > coverage.tsv

Each row identifies a desktop GL, EGL, or Vulkan core/extension command,
including aliases; the official C declaration, pointer length/optional
metadata, group, and public wrapper status are shown. A missing standard
wrapper need not mean that Mesa cannot execute that operation internally.
Likewise, an available bounded wrapper may support only the arguments and
semantics described in its SDK. Counts include extensions, not just core
commands. The generator and host PFN/guest tests are separate from this
inventory. The original scripts/gpu_registry_audit.py audits the *legacy
opcode* ABI separately; in particular glMapBuffer/glMapBufferRange do not
provide raw native pointers.

## Build and run

    make -C userspace/rmi/libc
    make -C userspace/rmi/examples gpu-tests

Use the Mesa-backed tests initfs, not the package-free rmi profile, or
include the native test binaries in a Mesa profile via mkinitfs --extra.
The tests initfs profile builds and includes the above native executables.
Boot with a Limine framebuffer, e.g. QEMU standard VGA, four vCPUs and
3 GiB; software tests do not require gpu-init or a DRM monitor. At the shell:

    exec /gl_standard_test
    exec /gl_standard_test compat
    exec /egl_standard_test
    exec /vk_surface_draw_indexed --software
    exec /vk_surface_draw_indexed --software-spirv
    exec /gpu_surface_ownership_test
    exec /vk_physical_query_test
    exec /vk_device_resources_test
    exec /vk_transfer_contract
    exec /vk_descriptor_test
    exec /vk_surface_draw_indexed_variants
    exec /vk_uniform_draw_test
    exec /vk_surface_draw_indexed_standard
    exec /vk_sync_test

For repeatable four-vCPU guest tests, including exit status and framebuffer
color assertions, run `python3 scripts/test_gpu_guest.py --help`. A serial
PASS marker alone is not proof of correct presentation.

The Vulkan material test submits a genuinely client-compiled shader pair,
rejects two invalid inputs, checks index bounds and presents two frames.
A native wait or transport timeout revokes the session: do not count that
frame as presented or reuse its tokens. These smoke tests do not cover all
commands. For host-side checks use userspace/rmi/tests/vk_spirv/policy_test.c,
userspace/mesa/tests/spirv_validator.c, tests/host/vk_standard_bindings.c
and tests/host/vk_sampled_indexed_lavapipe.sh. The latter requires an
installed Vulkan loader, Khronos headers and CPU Vulkan driver.

For hardware presentation, close the software surface before the trusted
shell runs gpu-init. Enumerate the actual device/monitor and open a new
explicit hardware session. Do not expect a hot migration, zero-copy software
presentation, or an available hardware path on every machine.
