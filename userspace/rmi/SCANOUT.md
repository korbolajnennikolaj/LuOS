# Native RMI scanout v1 (LuOS 0.11.20 candidate)

This API lets one native process explicitly present its own colored triangles fullscreen on an existing, enabled KMS monitor. It is not a new desktop compositor, window service, generic GL context, or automatic optimization for existing games. Applications using CPU framebuffers do not change unless ported. The CPU still marshals control messages and vertex data. It does not read back, map, or copy the completed color buffer to display it.

## Lifecycle and ABI

Import the named `gpu` space and make synchronous calls:

- `scanout_open(1, device_index, monitor_index, 1) -> (handle, path, width, height)`. All arguments/returns are RMI integers. Last argument means **explicit fullscreen consent**; no implicit monitor/device or automatic startup. Supply room for four results. Path 1: render into a GBM BO attached to the FBO and scan out that same BO. Path 2 (nouveau): render into a private color renderbuffer and GPU-blit to the scanout BO. Both avoid frame transfers by LuOS on the CPU; only path 1 is direct rendering. These tags describe the application/KMS path, not unobservable driver internals.
- `scanout_frame(handle, rgb, vertices) -> 0`. One frame. RGB is a 24-bit 0xRRGGBB background. The bytes contain zero to 512 independent triangles; three 8-byte vertices per triangle. Each vertex is little-endian signed normalized int16 x/y followed by four unsigned normalized bytes R/G/B/A. Positions span GL clip space [-1,1], no depth or blending, XRGB8888 output. An empty bytes value clears the display. Data is copied as bounded vertex input to a VBO, not as pixels. No caller-supplied pointers, GL names, GEM handles, file descriptors, shader text, or foreign framebuffer IDs.
- `scanout_close(handle) -> 0` restores the previous framebuffer on the unchanged route and closes the lease. Call even when ending early. Caller PID and positive signed 64-bit generation are checked on every call; generations do not repeat or wrap in a boot. Do not retry a frame after an IO error: the lease has been invalidated. Obtain a fresh handle after the output is ready.
- Malformed/out-of-range arguments: INVAL. Too few result slots: TOOBIG. Other owner or stale handle: NOENT. Contended context/master: BUSY. No matching usable monitor/renderer: NOIMPL (other driver failures may report IO). On an unsupported configuration no CPU fallback is selected; an application may explicitly choose its old CPU path separately.
- A successful open allocates private resources but does not flip or promise the hardware will accept a flip. Successful frame return requires GPU completion (`glFinish`), no reported GL error, KMS acceptance, and a matching flip-complete event (private nonblocking file, exact type, CRTC and cookie); only then is the ring advanced. No reuse based on a timer, successful submission alone or GETCRTC readback. A timeout invalidates the session; release tries to restore the prior framebuffer, using SETCRTC only for recovery on the unchanged route. CLOSEFB drops file ownership without disabling a foreign plane or recycling a still-scanned BO. A disappeared/wedged output can prevent visible restoration. Do not interpret teardown as proof a detached display changed.
- One active lease system-wide, with a new unshared EGL context in the managed hardware Mesa host. Ordinary GPU clients cannot open during the lease; existing clients prevent acquisition. The ABI is for the local process, not remote presentation. Owner exit, GPU reprobe/restart, render/flip failure, changed route, and Mesa epoch loss revoke it. An idle lease is also checked every 500 ms against DRM's connector state; unplug detection depends on the driver reporting the change. Explicit release normally restores the prior EGL context, too.

## Build and exercise

From the repository root, after applying both patches:

    sh tests/host/scanout.sh
    make -C userspace/rmi/libc
    make -C userspace/rmi/examples scanout_triangle
    make -j4 all INITFS_PROFILE=rmi

The last command builds a small RMI-only kernel image with the new sample. It is useful for booting and testing rejection, not hardware rendering. For the hardware run, use the normal Mesa/tests initfs and firmware for the target (for example `make -j4 all INITFS_PROFILE=tests INITFS_FIRMWARE=intel`), then boot using the project's usual Limine/ISO workflow. Use NASM, GCC, GNU ld, Python 3 and zstd; Mesa-profile builds additionally need the configured Ubuntu package sources accessible. The new Make target embeds `/scanout_triangle` in generated initfs images; for a custom initfs, copy the built ELF there explicitly.

On a spare output or a machine on which you intend to change the full display:

1. Run `gpu-devs`, `gpu-mons`, and `gpu-prime`; identify the real card and a connected monitor. Start the driver stack via the project's `gpu-init` procedure if needed. If necessary, select the matching hardware renderer with `gpu-prime N` (its list is separate from zero-based device indices). Use `gpu-mon-on MONITOR` only if you intend to enable that output. The API itself does not force a mode, steal DRM master, disable console flushing, or choose another output. Stop other rendering clients first. A cloned head or an output not already showing its LuOS-managed FB is refused.
2. Run `rmi exec /scanout_triangle --fullscreen DEVICE MONITOR` (replace both numbers). Record emitted path, actual width/height, and completed flip count. Expected: animated RGB triangle on blue, 180/180 completed flips, then previous FB. Missing capability means an error, not a software frame. No-argument invocation prints usage and makes no GPU request.
3. For real-device regression: test direct and nouveau separately, rapid repeat open/close, owner exit without close, disconnect, driver restart, another owner's handle, and an occupied DRM master. Check restoration, lack of leaked resources, and that stale handles cannot present again. To substantiate a performance claim, collect GPU/CPU traces and frame timings; no throughput claim is made here.

Host regression tests run production RMI validation, the actual frame encoder and synchronization ordering, and the KMS lease state machine against scripted dependencies. They do not prove a physical display flipped. A headless no-modeset guest likewise tests only the unsupported path. Positive output remains to be verified on a supported physical GPU.
