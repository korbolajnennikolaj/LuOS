# Optional real Vulkan software-driver test of VFR1

This host test is separate from the LuOS RMI wire/state tests and physical
scanout. It requires Khronos Vulkan C headers, the Vulkan loader and a
CPU Vulkan ICD, e.g. Mesa lavapipe. It generates custom fragment SPIR-V
using the production VFR1 generator, pairs it with the repository vertex
shader, creates a real graphics pipeline, renders an 8x8 offscreen image,
and reads back its pixels solely for test verification. The program
rejects non-CPU Vulkan devices.

    VK_DRIVER_FILES=/path/to/lvp_icd.json sh tests/host/vk_fragment_ir_lavapipe.sh

For nonstandard header or loader locations, set VULKAN_CFLAGS and VULKAN_LIBS
(e.g. -I/path/to/Vulkan-Headers/include and -l:libvulkan.so.1).

Verified in an isolated Linux test environment with Khronos Vulkan
Headers v1.4.309, extracted Debian Mesa Vulkan drivers 25.0.7-2+deb13u1,
lavapipe/llvmpipe LLVM 19.1.7. The input color is (0.25, 0.5, 0.75); the
generated program maps it to (1-B, R, G, 1). All 64/64 pixels match
expected RGBA8 (64, 64, 128, 255), allowing one integer of rounding.
This proves execution of that generated fragment expression in an actual
software Vulkan implementation. It does not prove execution through the
LuOS host transport, physical DMA-BUF scanout, hardware performance,
full Vulkan/GLSL support or conformance. The mandatory RMI tests still
need no external graphics libraries or network.
