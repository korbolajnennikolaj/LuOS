# Managed Vulkan compatibility presentation

`<rmi/vk_wsi.h>` supplies an intentionally constrained Khronos-signature
adapter for the existing fullscreen managed Vulkan surface. It is not a
complete WSI implementation, Vulkan loader/ICD, or advertisement of all
`VK_KHR_swapchain` semantics. A surface must first be opened through the
owner-checked native `vk_surface_open` method. Its session token is used
as the local surface handle; dispatchable device/physical/queue wrappers
continue to use the native resource and transfer bindings.

The `gpu_vk_wsi` space exposes fixed real extent, actual BGRA8 UNORM format,
three images, admitted image usage and the selected queue family. The CPU
framebuffer path uses immediate presentation; the hardware KMS page-flip
path uses FIFO. The CPU path does not pretend to provide display-vblank
synchronization. One swapchain and one outstanding acquisition are supported
per exclusive session. Logical swapchain, image and identity-view tokens
are unique and validated under the session guard. The view tokens refer
to the real immutable identity-color views already owned by the session.
They do not expose native Vulkan addresses or enable arbitrary image views.

An acquired image's persistent WSI token may be used by the guarded native
rendering operations for that image. Kernel-only trusted resolvers let other
managed providers resolve the current swapchain image/view under the same
guard without giving native handles to ring 3. Present invokes the actual
managed queue-completion and software readback or KMS flip path and returns
only after the frame is complete. Public semaphore/fence acquisition and
present waits require the corresponding managed transfer synchronization
providers; unsupported synchronization is rejected rather than fabricated.

Use the native render-route query before opening. If the route changes or
becomes stale, release resources and open a replacement session on the render
thread. No arbitrary-size desktop windows, live image migration, concurrent
swapchains, HDR formats, or oldSwapchain retirement/recreation are supplied.
The full Vulkan graphics pipeline, general resource descriptors and arbitrary
shader admission remain separate capabilities; success of the WSI adapter
alone does not establish support for a full Vulkan application.
