# RMI-only OpenGL direct DMA source

`gpu_gl_dma.acquire(surface)` creates GPU-backed CPU-accessible ARGB8888 source storage within an existing acquired, owner private GL surface. It allocates a fresh GBM BO with SCANOUT/RENDERING/LINEAR flags on the same pinned physical renderer, requires a single plane, offset zero, actual linear modifier, exact dimensions, exact pitch=width*4, and exact page-aligned backing size (no row or tail padding; <=64 MiB per object / 128 MiB per session). It imports that BO into an EGLImage and GL renderbuffer/FBO, checks framebuffer completeness, clears every color component with scissor/sRGB disabled, and waits GPU completion before exporting a managed host-issued DMA-BUF. The kernel admits the owner DMA view and the host fd is closed. No client-supplied fd, GL name, host address or Mesa process pointer is accepted or returned.

This path depends on the real bound card and driver supporting linear renderable ARGB8888 GBM + EGLImage renderbuffer import, DMA-BUF export, and CPU mmap/synchronization. Unsupported or mismatched layouts fail explicitly, including non-page-aligned/padded source sizes. Do not silently fall back to a copied buffer or advertise coherent memory. The existing separate `<rmi/gl_stage.h>` is an explicit CPU-staging alternative for private GL buffer data.

Use `<rmi/gl_dma.h>`:

```c
rmi_gl_dma_buffer_t b = {0};
void *pixels = NULL;
int r = rmi_gl_dma_acquire(surface, &b); /* surface frame already acquired */
if (!r) r = rmi_gl_dma_begin(&b, RMI_GPU_CPU_WRITE);
if (!r) r = rmi_gl_dma_map(&b, &pixels);
if (!r) { /* write BGRA bytes; b.pitch is bytes per row */ }
if (!r) r = rmi_gl_dma_unmap(&b);
if (!r) r = rmi_gl_dma_end(&b);
if (!r) r = rmi_gl_dma_copy(&b, 0); /* 1 requests Y flip */
/* Then normal gpu.gl_surface_present(surface). Handle every error: retain
 * active bracket state until unmap/END succeeds, or close/revoke surface. */
```

CPU ownership is whole-allocation BEGIN→MAP→CPU access→UNMAP all aliases→END, guarded by kernel; read-only view is read-only. Source format ARGB8888 means B,G,R,A bytes on x86-64. Exact orientation on physical drivers remains an acceptance check; optional explicit Y flip selects source row order. The copy validates owner/session/epoch/acquired target and source dimensions. It pins the DMA view so no CPU bracket or VMA exists, does actual `glBlitFramebuffer` between GPU-backed FBOs, waits `glFinish`, restores saved GL bindings/scissor/color mask/sRGB, then releases the GPU pin. The normal surface present performs KMS output. This is GPU copy from CPU-mapped GPU memory, not CPU pixel transfer between buffers and not same-allocation direct scanout. No generic GL name is exported: arbitrary draw/sampling/legacy raw use cannot bypass the pin. Copy errors with uncertain completion revoke the view and retire the private renderer. Release refuses active SDK mapping/bracket; surface close revokes resources and retained VMAs hold backing references until unmap.

`sh tests/host/gl_dma.sh` tests the real backend's generated calls against scripted GBM/EGL/GL and DMA service, verifies strict eligibility, export, owner, GPU pin, blit/finish, restored state and failure cleanup. It does not prove a specific physical card can export/import/mmap this buffer. The public route stays RMI-only; no Linux ABI app is started.
