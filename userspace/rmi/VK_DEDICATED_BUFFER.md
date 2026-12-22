# RMI-only dedicated Vulkan DMA-BUF buffers

A RMI app with an owner private Vulkan surface can request `gpu_vk_buffer.acquire(session,size,usage)` (or C header `<rmi/vk_buffer.h>`). No caller-supplied device/memory handles, Mesa-host fd or renderer address is accepted. Size is nonzero, page-aligned, up to 64 MiB per allocation (128 MiB total per session, up to eight allocations); usage uses core Vulkan buffer-usage bits. The allocator checks exportable DMA-BUF compatibility and host-visible memory types, creates a new dedicated buffer/memory allocation in that exact owner device, rejects any driver allocation-size padding, clears the full buffer with `vkCmdFillBuffer`, transfers queue ownership to FOREIGN and waits for a successful fence. Only then it exports a managed host-issued DMA-BUF and admits an owner-scoped kernel DMA view. Unsupported combinations fail explicitly; no hidden memory copy or fallback.

The caller receives the owner-only resource token, owner DMA-view token and exact length. Use the C SDK in this order:

```c
rmi_vk_buffer_t b = {0};
void *ptr = NULL;
int r = rmi_vk_buffer_acquire(session, 65536, 0x80 /* vertex usage */, &b);
if (!r) r = rmi_vk_buffer_begin(&b, RMI_GPU_CPU_WRITE);
if (!r) r = rmi_vk_buffer_map(&b, &ptr);
if (!r) { /* write bytes via ptr */ }
if (!r) r = rmi_vk_buffer_unmap(&b);
if (!r) r = rmi_vk_buffer_end(&b);
/* Handle every error: if mapping fails after begin, end the bracket; if
 * unmap/end fails, retain state and resolve it before GPU use/release. */
if (!r) r = rmi_vk_buffer_release(&b);
```

CPU sync is whole allocation BEGIN (invalidate/read visibility) and END (flush/write visibility) through DMA-BUF CPU access; map returns a virtual address in the calling RMI process, not in Mesa. READ maps are read-only; WRITE/RW maps writable. Every alias must be unmapped before END and any device use. This is genuine GPU-backed external memory where the driver allows CPU mmap, but **not Vulkan persistent/coherent `vkMapMemory`**. If the driver cannot export/map the exact dedicated host-visible allocation, report unsupported. No external fd is exposed publicly.

The managed resource can now upload a full BGRA8888 frame to the owner's currently acquired Vulkan swapchain image: allocate with `VK_BUFFER_USAGE_TRANSFER_SRC_BIT` (0x1), fill under the CPU bracket, unmap all aliases, END, then `rmi_vk_buffer_upload_image(&b,image_token,offset,width,height,row_bytes)`. The extent must match the acquired surface exactly; row bytes may include padding and offset/row bytes must be 4-byte aligned. The entire source extent must fit. This synchronous command pins the DMA view against CPU access, acquires the buffer from FOREIGN, acquires/transitions the target image, copies with `vkCmdCopyBufferToImage`, releases both exported objects to FOREIGN, waits the fence and releases the pin. Only successful completion makes the target ready for normal `vk_surface_present(session,image_token)`. No CPU copy occurs between the GPU buffer and the scanout image, although the GPU does a copy and this is not direct rendering into the displayed image. Any uncertain GPU completion revokes the DMA token and poisons the session rather than exposing the buffer early. Ordinary generic application render dispatch still does not bind arbitrary buffer tokens as descriptors/vertex resources yet. Never pass these tokens as native VkBuffer values to legacy raw calls. Session teardown revokes views and frees GPU resources if safe; uncertain cleanup retires the pinned renderer. Existing VMA/file references retain backing until unmapped and cannot be reused for another owner.

Host tests verify server-generated call sequence, size/usage/ownership and error-handling logic with a simulated Mesa direct transport and DMA-view service. They do not prove a physical GPU exports or maps this buffer, or an arbitrary app can render with it. Run `sh tests/host/vk_owned_buffer.sh` after integrating the private Vulkan session and DMA-view patches.
