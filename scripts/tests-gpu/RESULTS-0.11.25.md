# Graphics 0.11.25 verification

Baseline: published `dev` at `f72415eb79701b77689e467b8d3855f743e0c53a`
(0.11.24). Both images were built with `make -j2 NPROC=2 iso-limine`, the
default tests initfs and the full external firmware zip (1,380 files). The
stock initfs has 437 entries; the patched one adds only the ring-3
`gpu_route_test` binary. All 437 common entries were identical. The firmware
zip SHA-256 was `fa4b8bb0b1ea4f91bbfbfedffb41e262323268a61543091d7b907773915af7a8`.
Image SHA-256 values identify the builds tested, not reproducible-build
guarantees (the kernel includes a build timestamp):

| | Stock 0.11.24 | Patched 0.11.25 |
|---|---|---|
| Kernel | `2854e7e541736e87c29981068126b9196ab10706731df5575a5be78583c7bfa9` | `b7433a408b47fe03a731c9f5bc1423cba692c45ed9966fb52468c09fb9ff3a72` |
| Limine ISO | `ae1d100ab1f4d8b28d4a80e7c5b330fbc68134bc5f020b50896d06ee37dcf08e` | `e9782013236603a79f99fa96f698771ed7300e59947e662311ad3c3382f2d37b` |

## Unmodified guest comparison

The same default boot reached the shell and announced the same llvmpipe
renderer. `kmscube 10` and `vkkmv 10` both immediately reported
`failed: busy (-3)`; neither displayed a cube. After `gpu-devs` populated
the registry (unbound PCI VGA in slot 0, simpledrm in slot 1) and the three
native RMI checks ran, the same demos completed 74 GL / 60 Vulkan frames.
The old log identified the ring client as the unbound PCI device rather than
the software renderer. Running a registry-listing command first can therefore
mask the cold failure.

On stock, `rmi call gpu render_target -1` returned `-1, -1, 0` before
`gpu-init`. After the same emulated Bochs device bound, its console attached
at 1280×800 and PRIME selected the card. Both `render_target -1` and
`scanout_rgba_target -1` then returned the shell message
`call failed: no such space or symbol` (RMI_ERR_NOENT). This is **not**
a missing method: the same render_target call had just succeeded; no eligible
monitor was recorded. No manual modeset was performed.

## Fixed guest

QEMU 10.0.13, PC/TCG, `-cpu max -smp 4 -m 3072 -vga std`, SeaBIOS,
Limine 10.8.5, default menu entry. No `gpu-init`, `gpu-devs` or custom
kernel command line before the first two demos. Mesa 25.2.8 reported
`llvmpipe (LLVM 20.1.2, 256 bits)`. To reproduce:

```sh
make -j2 NPROC=2 iso-limine
python3 scripts/test_gpu_iso.py --iso LuOS_limine.iso --rmi --kms-route --version 0.11.25 --timeout 240
```

- `kmscube 10`: 46 frames on the first run, 54 on the second.
- `vkkmv 10`: 28 frames on the first run, 51 on the second.
- QMP screendumps had visible cube face colors and the expected background on
  **all four runs**, with a visible shell restored afterwards. The first runs
  had 16.3% GL and 15.0% Vulkan face-color samples on the 1280×800 scanout.
- Between runs, real `exec /gl_standard_test` returned `GL_STANDARD PASS`
  (readback RGBA 32,160,224,255); `exec /vk_surface_draw_indexed --software`
  completed two indexed flips, error 0, close 0; `exec /gpu_surface_ownership_test`
  returned `GPU_OWNERSHIP PASS`. All three exited with status 0.
- Real `exec /gpu_route_test software`: `dev=-1 mon=-1 gen=0`. After
  `gpu-init` bound `bochs-drm`, the previous software translator detached
  from device 16 with exit status 0. `exec /gpu_route_test hardware` then
  returned `dev=0 mon=0 gen=1`. The latter binary checks both automatic and
  explicit `gpu.render_target`, then the older `gpu.scanout_rgba_target`.
  It requests neither a modeset nor GPU acceleration. No explicit monitor
  enable or demo ran between `gpu-init` and the query.

## Focused host tests

```sh
scripts/tests-gpu/run.sh
python3 scripts/test_rmi_route_host.py
python3 scripts/test_mesa_prime_host.py
```

All passed. These exercise exclusive ownership and epoch pinning, error unwind,
scanout claim/restore/retarget and padded layout, monitor selection under
contention/ambiguity, console-only eligibility, and PRIME state transitions.

## Scope

Standard VGA's Bochs DRM device is a KMS route test, **not** a physical GPU
acceleration test. Vendor GPU modesetting and game performance on Intel, AMD
and NVIDIA hardware were not measured here. No public game SDK, ring-3
method signature or ELF ABI was changed. Do not mask an ambiguous, busy,
disconnected or renderer-mismatched hardware route by guessing a monitor.
