# Native RMI Vulkan surfaces (managed graphics profile)

The application is a normal LuOS freestanding RMI process. The trusted Mesa
service owns Vulkan objects; applications get checked owner/session/acquisition
tokens, not a Linux ABI, device file, driver function pointer or host address.
There is one exclusive rendering session at a time. This interface is not a
Vulkan ICD, a full Vulkan loader, or an implementation of VK_KHR_swapchain.

## Choosing the target

- `vk_surface_open(1,-1,-1,1)`: explicitly present CPU Vulkan rendering on
  the Limine boot framebuffer, with no bound DRM card or active KMS monitor
  required. This needs the Mesa image, a functioning CPU physical device, and a
  usable boot framebuffer. It cannot present on a truly framebuffer-less guest.
  Three private optimal BGRA8 images feed one host-visible coherent staging
  buffer. The command buffer records an image-to-buffer copy and a host-read
  barrier; after the native queue fence signals, the service transfers the
  checked pixel extent to the framebuffer. This is **not zero-copy**.
  The software target does not accept external DMA-BUF operations.
- `vk_surface_open(1, device, monitor,1)` with nonnegative hardware IDs:
  explicit fullscreen KMS lease. The physical-device DRM identity and external
  image capabilities must match; a triple-buffered DMA-BUF pipeline releases
  to FOREIGN ownership and presents by KMS page flip. An unsupported hardware
  request fails, rather than silently switching modes. Close active clients
  before administrative GPU setup and reopen on the desired output. No live
  migration of pipelines, images or synchronization state is attempted.

## Custom shaders with a managed pipeline

`rmi_vk_surface_create_shader_pipeline` in `<rmi/vk_surface_shader.h>`
takes two caller-supplied SPIR-V 1.0 binaries (vertex and fragment),
their byte counts, and optionally the extent of an RGBA8 sampled image.
These are real modules compiled by the Vulkan driver, not expressions
substituted into a built-in shader. Both stages must pass **two** gates:
the kernel shader/resource policy, then SPIRV-Tools validation for Vulkan 1.0
in the trusted Mesa host. Failure of either gate does not expose a raw fallback.
Validation and pipeline creation use the same snapshot. The standalone
`policy_test.c` checks the resource gate only; it is not a validator.

A stage is limited to 1024 words and an ID bound of 256. The only entry
point is `main`, with one function and basic block and scalar/vector/matrix
arithmetic. Numeric local variables must be initialized before reading.
Inputs are two RGB32 vertex attributes (position/color), an optional 64-byte
vertex push matrix, and optional sampler2D at set 0 binding 0. Vertex output
is position plus vec3 at location 0; fragment output is vec4 at location 0.
The exact accepted opcodes, decorations and pointer paths are in
`src/drivers/GPU/gpu_vk_spirv_policy.h`. No loops, branches, general indexing,
arbitrary capabilities, storage buffers/images, callbacks, user addresses,
compute, or arbitrary descriptors/pipeline layouts. Unsupported valid shaders
are rejected. CPU and hardware use the same policy. An alternative pipeline profile accepts
read-only vec4 uniform blocks at bindings 0..3 in set 0 instead of the sampled
image. Member 0 must be a vec4 at byte offset 0; stage visibility must cover
every statically used binding. It allows material parameters without exposing
unbounded buffer addressing. See [descriptors](VK_DESCRIPTORS.md).
`userspace/rmi/tests/vk_spirv/material.vert` and `material.frag` are GLSL
fixtures; `build_fixture.py` invokes glslang to build the actual client modules.
The original built-in and VFR1 fragment pipeline choices remain available.

## Modules, pipeline state and descriptors

The session permits up to 16 checked shader objects and eight independently
switchable graphics pipelines. Shader lifetime is independent of pipeline
lifetime after successful compilation. Each pipeline has its own native
layout and fixed-function state; the managed pass, extent, attachments
and vertex format are shared. State validates topology, primitive assembly,
culling, front face, depth tests/writes and color blending/write masks.
Use `vk_surface_cmd_bind_pipeline` during rendering to switch the current
pipeline. Bind its descriptor set, if required, before drawing. The
service retains all sets used in a command buffer through the native fence
and rejects writes, pool free and buffer destruction that would invalidate
the binding. Switching to a different pipeline requires rebinding the set.
Raw shader address, client function pointer and unrestricted pNext graphs
are not accepted. The legacy built-in and sampled-material helpers remain
additional paths, not the general Vulkan API.

## API in gpu RMI space

Arguments/returns are owner tokens and bounded RMI scalars or bytes,
not user pointers or foreign Vulkan handles.
The process must explicitly consent to fullscreen takeover and name an eligible target. Only one exclusive managed GPU session can own
the renderer and head. Invalid owner, stale acquisition or stale session
tokens are rejected.

- vk_surface_open(1, device, monitor, 1) -> (session, width, height, format, count).
  Format 44 is VK_FORMAT_B8G8R8A8_UNORM, count 3. There is no mode change or silent output selection.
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
  to have been written. On hardware, releases ownership to FOREIGN; on software, records readback instead.
- vk_surface_queue_submit(session, cmd) -> 0. Real VkQueue submission and
  private VkFence completion (1-second native wait on hardware; CPU polls actual vkGetFenceStatus against a 10-second LuOS monotonic budget); no
  successful transport-only submission is treated as completed rendering.
- vk_surface_present(session, image) -> serial. Requires successful GPU
  completion and the same acquired image. Hardware waits for the matching KMS page flip; software copies the completed frame. Serial is a completed-frame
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

    cc -std=c11 -O2 userspace/rmi/tests/vk_spirv/policy_test.c -o policy_test && ./policy_test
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

See [native graphics regression commands](GPU_PORTING.md) for the RMI ownership/recording checks, hosted lavapipe regression and guest smoke tests.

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
requires a FREE session before acquiring frames and an available pipeline slot.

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

## Indexed, instanced and sampled-image graphics

The managed surface supports the actual Vulkan `vkCmdBindIndexBuffer`,
`vkCmdDrawIndexed` and `vkCmdDraw` instance arguments. The RMI SDK offers
`<rmi/vk_surface_draw.h>`, with column-major matrix push constants and the
standard Vulkan order for draw counts, first indices/vertices and instance
arguments. Existing nonindexed callers remain supported.

* `vk_surface_cmd_upload_indices(session, cmd, index_type, indices)` copies
  UINT16 (0) or UINT32 (1) indices into a private GPU buffer. Input must contain
  1–3072 complete indices, little-endian. Upload must be before the renderpass,
  once per recording. A transfer-to-index-read buffer barrier and real index
  buffer binding follow the update. Odd-length UINT16 lists have zero padding
  for the Vulkan four-byte update rule, outside the drawable range.
* `vk_surface_cmd_draw_instanced(session, cmd, pipeline, first, count,
  instances, first_instance, matrix)` and
  `vk_surface_cmd_draw_indexed(session, cmd, pipeline, first, count,
  vertex_offset, instances, first_instance, matrix)` record actual instanced
  commands; both retain the triangle-list constraints. Instances are 1–1024,
  with no unsigned overflow. Every selected index plus signed vertex offset
  must identify an uploaded vertex; checking uses a wider signed integer
  before Vulkan sees the draw, not robust-buffer-access assumptions.
* `vk_surface_pipeline_create_texture(session, width, height)` creates a
  sampled RGBA8 UNORM image (each dimension 1–64), nearest-filter clamp-edge
  sampler, descriptor set layout (set 0, binding 0, combined image sampler),
  pool and set. Mesa's real descriptor and pipeline operations own these
  objects. The admitted shader interprets interpolated vertex R and G as UV.
* `vk_surface_cmd_upload_texture(session, cmd, rgba8)` updates the complete
  image from tightly packed bytes before renderpass use, using GPU buffer
  update/copy and explicit transfer/shader-access layout barriers. A render
  pass is refused until the texture has been initialized. Further uploads
  are allowed between renderpasses. The image persists until surface close.

`userspace/rmi/examples/vk_surface_draw_indexed.c` exercises both index types,
negative base vertex, invalid index range, invalid command token, real
instances and a 2×2 sampled texture. It accepts `--software` or `--fullscreen
DEVICE MONITOR`. It is still a managed subset, not `libvulkan.so`: arbitrary
SPIR-V, dynamic descriptor layouts, arbitrary vertex formats, compute and
user-created pipeline states are not admitted by these operations.
The checked texture fragment shader source is
`src/drivers/GPU/gpu_vk_sampled.frag.spvasm`; assemble and validate with
`spirv-as --target-env vulkan1.1` and `spirv-val --target-env vulkan1.1`.
