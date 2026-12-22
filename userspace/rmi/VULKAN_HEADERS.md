# Vulkan declarations in the native RMI SDK

The `libc/include/vulkan` and `libc/include/vk_video` directories contain an
unmodified subset of the official [Khronos Vulkan-Headers repository](https://github.com/KhronosGroup/Vulkan-Headers/tree/v1.3.290),
release tag `v1.3.290`, commit `b379292b2ab6df5771ba9870d53cf8b2c9295daf`
(`VK_HEADER_VERSION` = 290). The selected files are `vulkan.h`,
`vulkan_core.h`, `vk_platform.h`, and all nine `vk_video` headers from that
release, including the transitive video codecs common header. Upstream
`LICENSE.md`, `LICENSES/Apache-2.0.txt`, and `LICENSES/MIT.txt` are copied
under `libc/include/vulkan/`. Copyright and SPDX lines are unchanged.

This is the native C declarations subset: it contains types, constants,
structure layouts and exact `PFN_vk*` signatures. It does not vendor the
Vulkan loader, loader/ICD interfaces, C++ Vulkan-Hpp, platform surface
headers, beta headers, or platform OS dependencies. Do not define
`VK_USE_PLATFORM_*`, `VK_ENABLE_BETA_EXTENSIONS` or platform-specific
Vulkan preprocessor options in native LuOS applications. Those optional
paths are unsupported. Without such macros, `#include <vulkan/vulkan.h>`
works in the native freestanding SDK; `VK_NO_PROTOTYPES` is recommended
when calling the explicitly supported RMI procedure adapters rather than
linking unresolved direct Vulkan symbols. No host-installed Vulkan SDK,
libc or libvulkan is needed to compile the native examples.

Header declarations do not establish which Vulkan commands, extensions,
platforms, resources or features the managed transports can implement.
See `VK_STANDARD.md`, `VK_DEVICE_RESOURCES.md` and the specific API profiles
for available operations and limitations. The kernel's existing trusted
wire structure declarations are kept separate from these headers.

SHA-256 of exact upstream bytes, relative to `userspace/rmi/libc/include`:

```text
f3ab53dbfdeb36a349f674656d50bd507f2e4b3c883343da74aace0df4f02a02  vk_video/vulkan_video_codec_av1std.h
96f923dc01cd3e266c081d88fa020525a20d63ffe4ce09a4c807a04ef3aaf97e  vk_video/vulkan_video_codec_av1std_decode.h
072ee6eac80e73d93bb4bfe0059f99e581fc8b55b1437236185bb4ff377914b1  vk_video/vulkan_video_codec_h264std.h
e1708b3996a740eeedb79f51d0f0e379f9bcae13566538375acaf73301023b58  vk_video/vulkan_video_codec_h264std_decode.h
052a6e357be8d88bf4be0db1b3da5a9cc1a6011cf4b3533759ff588e1e26f9f1  vk_video/vulkan_video_codec_h264std_encode.h
0cbdfd6c45ee8ca902e9c961cd7e49a4d601d443ea0ef2a60a8496b127ed397c  vk_video/vulkan_video_codec_h265std.h
800946aa19d83d305d504e2e4141bc938f989e0cf8872cef97480238eefef1ea  vk_video/vulkan_video_codec_h265std_decode.h
7239f9f4e811546639111e562a8be1ec73ad5bef1c23d5fad80889f35e125e9c  vk_video/vulkan_video_codec_h265std_encode.h
78cf3c99d3d57afa7ab1782ec6018b4bcdbe273f2843d76e3375282db875b71e  vk_video/vulkan_video_codecs_common.h
ac24e5ea920e4318e4d02c4086ae51f53cfb03feed06c18df1019e7ada1ec7bc  vulkan/LICENSE.md
cfc7749b96f63bd31c3c42b5c471bf756814053e847c10f3eb003417bc523d30  vulkan/LICENSES/Apache-2.0.txt
1ca3502222d967f3be5751c55f6b7ee735b5383909c3b501495f54b216dbf227  vulkan/LICENSES/MIT.txt
c4cabbcf699c90cde344095ae54da9435d117951aad114ba3a540c5997d7906f  vulkan/vk_platform.h
52297513cc6b6cc8db2921aa849f72e3f55d678b3a58a2c3eb297c02ded7a837  vulkan/vulkan.h
24b258dbfc5f177206fbffcf35f3a87cf756ee6f883167b92ecaeab16a5aa005  vulkan/vulkan_core.h
```
