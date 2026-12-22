# Native RMI Vulkan surfaces (admitted command subset, ABI 1)

The application is a **normal LuOS freestanding RMI process**. It does not
run a Linux ABI app, link a Vulkan loader, send foreign Vulkan handles, or
send raw addresses. A trusted exclusive Mesa-host session creates its own
real Vulkan instance/physical device/graphics device/queue, selects the
physical DRM device corresponding to the requested active output (via
VK_EXT_physical_device_drm), checks linear external image format capability
and creates three dedicated BGRA8 DMA-BUF images. KMS receives explicit
XRGB8888 LINEAR registration. Unsupported capability returns an error,
never an implicit CPU-copy fallback.

This is a constrained native Vulkan command and surface API, not
VK_KHR_surface/VK_KHR_swapchain or a complete Vulkan ABI. It exposes the
semantics of admitted Vulkan operations without exposing C Vulkan object
values across address spaces. The initial operation subset consists of
vkBeginCommandBuffer, vkCmdClearColorImage, vkCmdCopyImage, vkEndCommandBuffer,
vkQueueSubmit and native presentation, plus one admitted descriptor-free
graphics pipeline with bounded vertices and matrix push constants. The
renderer owns the command pools, images, allocations, shaders, pipeline,
fences, layout transitions and queue-family ownership. Arbitrary user
SPIR-V, descriptors, indexed drawing, client-defined creation pNext chains,
arbitrary raw graph submission, Vulkan WSI loader interposition and use
with arbitrary external Vulkan applications are not implemented. Two
read-only owner-bound physical-device graph queries are documented in
[VK_SURFACE_GRAPH.md](../../docs/VK_SURFACE_GRAPH.md).

## API in gpu RMI space

Arguments/returns are owner tokens and bounded RMI scalars or bytes,
not user pointers or foreign Vulkan handles.
The process must explicitly consent to fullscreen takeover and name an active,
connected compatible monitor. Only one exclusive managed GPU session can own
the renderer and head. Invalid owner, stale acquisition or stale session
tokens are rejected.

- vk_surface_open(1, device, monitor, 1) -> (session, width, height, format, count).
  Format 44 is VK_FORMAT_B8G8R8A8_UNORM, count 3. There is no mode change,
  silent output selection or CPU readback.
- vk_surface_image_create(session) -> image. Optionally create at most two
  ordinary offscreen images, same extent and format as the surface, before
  frame acquisition. They are owned until session close. Offscreen images
  have transfer-src/dst usage, swapchain images transfer-dst. No map of a
  scanout image.
- vk_surface_acquire(session) -> (image, index). A new image token is valid
  only for this acquisition. The returned slot is not being scanned or
  pending.
- vk_surface_cmd_begin(session) -> cmd. Start a single internal command
  buffer and record initial/FOREIGN-to-graphics ownership transition.
- vk_surface_cmd_clear_color_image(session, cmd, image, rgba) -> 0. A 32-bit
  RGBA color 0xRRGGBBAA, executed by the real vkCmdClearColorImage.
- vk_surface_cmd_copy_image(session, cmd, src, dst) -> 0. GPU copy of a
  previously initialized/filled offscreen image to a different admitted
  offscreen or acquired surface image, same complete extent.
- vk_surface_pipeline_create(session, 1) -> pipeline. Create one admitted
  pipeline (built-in color shader program) while the session is free.
- vk_surface_cmd_upload_vertices(session, cmd, vertices:bytes) -> 0.
  Upload up to 512 vertices once per recording; each is six little-endian
  binary32 values (position xyz, RGB). Nonfinite values and magnitudes
  beyond the bounded range are rejected.
- vk_surface_cmd_begin_render_pass(session, cmd, pipeline, clear_rgba) -> 0.
  Binds the admitted pipeline and current acquired color target; requires
  a vertex upload in this recording.
- vk_surface_cmd_draw(session, cmd, pipeline, first, count, matrix:bytes)
  -> 0. Non-indexed triangle list; count is a positive multiple of three,
  the range fits uploaded vertices and matrix contains sixteen bounded
  finite binary32 values (64 bytes).
- vk_surface_cmd_end_render_pass(session, cmd) -> 0. Return to recording;
  the target is filled. End rendering before ending the command buffer.
- vk_surface_cmd_end(session, cmd) -> 0. Requires the acquired surface image
  to have been written. Records queue-family ownership release to FOREIGN.
- vk_surface_queue_submit(session, cmd) -> 0. Real VkQueue submission and
  private VkFence completion wait (bounded native wait of 1 second); no
  successful transport-only submission is treated as completed rendering.
- vk_surface_present(session, image) -> serial. Requires successful GPU
  completion and the same acquired image. Existing private KMS lease
  waits for matching page-flip completion. Serial is a completed-frame
  sequence, not a pending ticket. The previous scanout image, not the
  newly displayed image, becomes available for later acquisition.
- vk_surface_wait(session, serial) -> 0 for an already completed serial,
  BUSY for a future serial. Presentation is synchronous.
- vk_surface_close(session) -> 0. Restore prior KMS framebuffer when the
  route remains owned and unchanged, drop owned GPU resources, unpin host.

A host, device or KMS fault revokes the session and prevents further use.
If GPU completion is uncertain, retire the exclusively pinned host rather
than destroying possibly active GPU objects. Owner exit/driver reprobe
must call gpu_vk_scanout_drop(owner/0). An internal watcher also checks
the lease and host epoch. No arbitrary DRM file, GEM, framebuffer ID,
GPU handle or address is accepted from the application.

The private gpu_vk_session_enter/leave/poison interface is solely for
trusted kernel extensions; callers must hold the guard for the entire
use of the host device and never give its values to userspace. Optional
managed-buffer provider cleanup is via gpu_vk_buffers_drop, invoked
under the same guard before host device destruction. This API does not
authorize generic legacy RMI raw Vulkan calls against these session objects.
The native-handle graph bridge is private to the kernel principal, and
its graph magic is rejected by public legacy raw aliases. Ordinary
applications must use the checked session operations, not attempt to turn
session tokens into native Vulkan handles. See also the
[dedicated DMA-BUF buffer](VK_DEDICATED_BUFFER.md) route for an admitted
GPU upload from an owner-mapped backing.

## Verification

    sh tests/host/vk_surface_session.sh
    make -C userspace/rmi/libc
    cc -m64 -ffreestanding -fno-builtin -fno-stack-protector -fno-pie -fno-pic -no-pie \
      -msse -msse2 -mno-red-zone -mcmodel=small -O2 -Wall -Wextra \
      -Iuserspace/rmi/libc/include -Isrc/components/RMI \
      userspace/rmi/examples/vk_surface.c userspace/rmi/libc/librmi.a \
      -static -nostdlib -Wl,-Ttext-segment=0x400000 -Wl,--build-id=none -o vk_surface

Copy the ELF into the LuOS initfs or an accessible filesystem, start a
supported GPU/driver and compatible display, and launch the RMI ELF with
--fullscreen DEVICE MONITOR. It performs 120 frames, alternating direct
Vulkan clears of the actual scanout image and GPU copy from a cleared
offscreen image. It prints completed flips. This is a hardware smoke test
to be executed on LuOS, not a claim that physical output was verified here.

Host regressions exercise actual production state and RMI adapters with
scripted Mesa/KMS dependencies, including owner/stale-token refusal, queue
ownership, clear/copy call construction, correct phase order, fence-before-
flip, timeout revocation, strict wire types and result capacities.

## Graphics command extension (admitted built-in program 1)

The optional graphics pipeline is a real Vulkan graphics pipeline, not a CPU
triangle rasterizer. It uses the repository's existing vertex/fragment
SPIR-V (position+RGB inputs, perspective matrix push constant, interpolated
RGB output) with a 24-byte vertex input, triangle-list assembly, output-sized
viewport/scissor, single sample and D16 depth testing. The color attachments
are the actual exportable scanout images. The application supplies arbitrary
bounded triangle geometry, clear colors and matrices, and can record multiple
draw ranges for that uploaded geometry. It does NOT supply SPIR-V bytecode:
admitting unknown shader binaries with arbitrary capabilities, descriptor
references or instructions would require a proper SPIR-V validator and
resource/feature policy that are not integrated in this kernel. Unsupported
shader/program identifiers are rejected; there is no unrestricted raw fallback.

Additional RMI methods, all under the same owner session:

- vk_surface_pipeline_create(session, 1) -> pipeline. Once per session, before
  acquisition; creates trusted shader modules, pipeline layout, compatible
  renderpass/framebuffers, vertex buffer and graphics pipeline. Native
  Vulkan create results and returned objects must be valid.
- vk_surface_cmd_upload_vertices(session, cmd, vertices:bytes) -> 0. Once
  per frame, outside the renderpass; nonzero length multiple of 24 bytes,
  at most 512 vertices, each vertex six little-endian binary32 values
  x,y,z,r,g,b. Finite bounded values only. Real vkCmdUpdateBuffer copies
  vertex data, then an explicit transfer-to-vertex-input barrier.
- vk_surface_cmd_begin_render_pass(session, cmd, pipeline, clear_rgba) -> 0.
  Recorded into the acquired target's framebuffer; clear depth 1.
- vk_surface_cmd_draw(session, cmd, pipeline, first, count, matrix:bytes) -> 0.
  Draws count vertices in the uploaded range, count multiple of three,
  max 512, one instance. Matrix is exactly sixteen finite little-endian
  binary32 values in column-major order (64 bytes). Real vkCmdPushConstants,
  vkCmdDraw. Invalid ranges, wrong pipeline/command tokens and invalid
  recording phase are rejected.
- vk_surface_cmd_end_render_pass(session, cmd) -> 0. Completes the renderpass;
  then use vk_surface_cmd_end, queue_submit, present and wait as before.

The dedicated example userspace/rmi/examples/vk_surface_draw.c builds with the
same freestanding compiler/link command shown above (replace source/output
name). It uploads two independently colored triangles, changes the matrix
every frame, and requests 120 fullscreen flips. Run it on actual LuOS after
compiling the kernel with the integrated patch. Verify depth-ordered,
interpolated triangle geometry moving across the screen, the expected
120 completed flips, no CPU frame readback, and restoration of the previous
display on close. Static ELF build and scripted host checks are verified;
physical output and native VkDriver execution are still unverified.

## Trusted mapped-buffer integration

gpu_vk_upload_target_locked is a kernel-only helper under an already entered
gpu_vk_session guard. It resolves only the current acquired scanout image
before command recording. It tells the trusted buffer producer the actual
VkImage, extent, initial layout and queue family. After a successful GPU
copy (including FOREIGN ownership acquire/release and a confirmed queue
fence), the producer calls gpu_vk_upload_target_complete_locked before
leaving the guard. This transitions the image to GPU_READY for ordinary
vk_surface_present. A wrong owner, stale acquisition or in-progress recording
is rejected. The helper does not itself map/export images or accept raw
user handles; the separate managed-buffer provider performs the transfer
and memory ownership protocol. On uncertainty that producer must poison
the session and leave, not publish readiness.

## User-defined fragment expressions (VFR1)

This extension permits a limited, formally bounded fragment program while
retaining the known vertex shader and admitted graphics resources.
vk_surface_pipeline_create_ir(session, expression:bytes) -> pipeline
accepts one validated VFR1 expression instead of program ID 1. Other draw
calls and image ownership rules are unchanged. Pipeline creation still
requires a FREE session, before acquiring frames, with no existing pipeline.

Wire format (all offsets in bytes, binary little-endian):

* 0..3: ASCII VFR1; 4: operation count 0..32; 5..8: four output register
  indices (RGBA); 9..11 must be zero.
* Each of exactly count records has 8 bytes: opcode (u8), operand A (u8),
  operand B (u8), reserved zero (u8), immediate (binary32 bits, u32 LE).
* Registers 0,1,2 are interpolated vertex R,G,B. Each record creates the
  next scalar register 3+i. Operands must reference earlier registers.
  Outputs may refer to any resulting register (including input registers).

Opcodes: 1 CONST (finite [-16,16] immediate, A=B=0), 2 ADD, 3 SUB,
4 MUL, 5 MIN, 6 MAX, 7 NEG (unary), 8 CLAMP01 (unary), 9 STEP
(A=edge, B=x; yields 0 for x<edge, otherwise 1).
For unary operations B=0; for all non-CONST operations immediate=0.
Unknown opcodes, nonfinite constants, out-of-range references, forward
references, nonzero reserved bytes, incomplete/trailing data and oversized
programs are rejected before creating a Vulkan shader module.

Inputs are sanitized (NaN maps to zero) and saturated to [-16,16].
ADD, SUB, MUL saturate to [-16,16] after each operation; the remaining
operations preserve that bound. RGBA output is clamped to [0,1]. The
generator emits only a fixed scalar arithmetic/compare/select instruction
set, one function and one block, a fixed input RGB and output RGBA, Shader
capability, no dynamic indexing, arbitrary memory operations, descriptors,
device addresses, recursion, loops or untrusted SPIR-V. Its maximum emitted
size is statically bounded. The user controls expression composition and
constant values, not the SPIR-V instruction encoding or resource lifetime.
This is not arbitrary GLSL, SPIR-V, a general shader validator or full Vulkan
graphics compatibility.

Run tests/host/vk_fragment_ir.sh for deterministic output and rejection
tests. Set SPIRV_VAL to the official spirv-val executable to independently
validate generated modules (Vulkan 1.1 target). The public RMI wire and
trusted Vulkan shader-create payload are also exercised by
tests/host/vk_surface_session.sh.

Build userspace/rmi/examples/vk_surface_ir.c as the freestanding RMI
example described above. It supplies user-defined geometry, a changing
matrix and the fragment expression (1 - input blue, input red,
input green, alpha 1), then presents 120 frames. It does not link a Vulkan
loader in the application and does not execute unknown shader bytes.
Physical GPU and scanout remain to be verified on LuOS.
