# DMA-BUF CPU views (strict ownership bracket)

These views map a real DMA-BUF exported by a supported graphics driver,
not anonymous staging memory. The RMI token is owner-checked and never
exposes a managed-host descriptor, host address, or a physical page number.
The allocator creates a DRM dumb buffer on the selected bound card;
a standalone dumb buffer is not by itself a GL object or a Vulkan swapchain.
A trusted producer may also publish a dedicated DMA-BUF from the currently
pinned Mesa host using `gpu_dmaview_from_host`. It must not publish the same
backing through independent aliases or reuse revoked backing for GPU work.

## CPU/GPU handoff

Use `rmi/gpu_dmaview.h`. The supported sequence is:

1. Obtain a token and its full allocation size. `rmi_gpu_dma_begin(token,
   RMI_GPU_CPU_READ/WRITE/RW)` begins CPU access in that direction. READ is
   read-only; WRITE or RW maps are writable (and readable on x86). The driver
   DMA-BUF begin callback handles cache preparation and implicit fences.
2. `rmi_gpu_dma_map(token, size, &ptr)` maps the complete allocation locally.
   Do not access the buffer outside the chosen CPU direction. Up to eight
   whole aliases may coexist. READ mappings cannot be promoted by mprotect
   or written via kernel usercopy; all views have fixed protection and are
   non-executable. Splitting a view or partially unmapping it is rejected.
3. `rmi_gpu_dma_unmap(ptr, size)` for **every** alias. Any in-progress driver
   mapping/fault is pinned; unmap may return BUSY, which can be retried.
4. `rmi_gpu_dma_end(token, same_direction)` is admitted only after all VMA
   references have dropped. It runs the driver end callback. GPU submission
   must not start until END succeeds.
5. A trusted renderer obtains `gpu_dmaview_gpu_enter` before recording or
   submitting work that uses this resource, and `gpu_dmaview_gpu_leave` only
   after actual GPU completion and any required external queue ownership
   transfer. The CPU bracket and GPU pin are mutually exclusive. Explicit
   synchronization not covered by DMA-BUF implicit fences remains the
   renderer's responsibility. The driver begin/end call may block; revoking
   a token does not cancel a driver that has not returned.

This is deliberately not a permanent Vulkan `vkMapMemory`/VMA mapping across
GPU work. It has no CPU copy of the mapped backing; hardware functionality and
coherency on a real driver require a physical-GPU integration test.

## Revocation, quotas and errors

* RELEASE revokes the token, not existing local VAs. A retired view remains
  charged until the last complete VMA is released; the final wrapper close
  performs an abandoned CPU END (logging an exporter failure), drops its
  retained LX file reference, then returns its charge. A revoked token must
  never be used to re-admit the backing for rendering. Producer teardown can
  use `gpu_dmaview_revoke_deferred` to revoke immediately even while a CPU
  operation or a GPU pin is active; ownership and references retire after the
  operation/pin finishes. Process exit uses the same deferred path. The
  producer still must keep its own GPU objects alive through completion.
* Limits: 8 charged views and 64 MiB retained DMA backing per owner, 32 views
  and 256 MiB globally; each view may have up to eight whole CPU aliases.
  Dying/reserved slots count against all limits. The same live DMA-BUF file
  cannot be independently admitted twice. Only one public dumb creation may
  allocate in the driver at once. These are DMA-view quotas, not limits on all
  GPU resources held by an external producer or driver.
* Unknown, foreign or already retired token: `RMI_ERR_NOENT`. Invalid phase,
  size/direction, or incomplete unmap: `RMI_ERR_INVAL`. Busy CPU/GPU bracket,
  outstanding mapping at END, or pending/in-flight VMA operation at unmap:
  `RMI_ERR_BUSY`. Quota or same-file duplicate admission: `RMI_ERR_NOSPACE`.
  Other mapping errors include `RMI_ERR_NOMEM` and `RMI_ERR_NOIMPL` when driver
  mapping is unavailable. Synchronization error: `RMI_ERR_IO`; a failed BEGIN
  retires the uncertain token, while failed END retains CPU ownership (no GPU
  admission) pending retry or revocation.

The retained VFS wrapper is referenced by both the token and its whole
DEVICE VMAs. The kernel reserves a protected pending VMA before invoking
LKPI mmap and commits the exact reservation in place so eagerly installed
PFNs are never released as anonymous CPU frames. A VMA cannot be unmapped
while the driver creates it or services a pinned fault. Drivers and ordinary
non-retained mappings retain their existing contract.

## Host regression

Run `sh tests/host/gpu_dmaview.sh`. The test exercises the real manager, RMI
operation adapter, VFS wrapper and MM reservation/refcount paths under UBSan.
A mocked exporter provides a real sparse Linux memfd with two independent
host MAP_SHARED aliases and verifies bidirectional visibility, CPU/GPU
handoff, pending/eager mappings, read-only usercopy protection, pinned fault
and whole-unmap behavior, owner/global quotas, deferred revocation and exit.
There is no physical GPU or Linux DRM device in this test, so it does not
establish hardware cache coherency or zero-copy scanout on any actual card.
