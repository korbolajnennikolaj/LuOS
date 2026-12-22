// SPDX-License-Identifier: MIT
#define main mesa_executor_main
#include "../mesa_host.c"
#undef main
#include "../../../src/drivers/GPU/gpu_demo_vk_shaders.h"
#include <assert.h>

#define COUNT(a) (sizeof(a)/sizeof((a)[0]))
int main(void) {
#ifndef LUOS_SPIRV_TOOLS
    assert(!luosValidateShaderSpirv(vk_vert_spv,COUNT(vk_vert_spv)));
    assert(!luosValidateShaderSpirv(vk_frag_spv,COUNT(vk_frag_spv)));
    puts("SPIR-V validator unavailable: valid shader rejected");
#else
    assert(luosValidateShaderSpirv(vk_vert_spv,COUNT(vk_vert_spv)));
    assert(luosValidateShaderSpirv(vk_frag_spv,COUNT(vk_frag_spv)));
    uint32_t bad[COUNT(vk_frag_spv)];
    memcpy(bad,vk_frag_spv,sizeof bad);
    bad[0]^=1; assert(!luosValidateShaderSpirv(bad,COUNT(bad))); bad[0]^=1;
    bad[3]=257; assert(!luosValidateShaderSpirv(bad,COUNT(bad))); bad[3]=vk_frag_spv[3];
    assert(!luosValidateShaderSpirv(vk_frag_spv,COUNT(vk_frag_spv)-1));
    bad[5]=17; assert(!luosValidateShaderSpirv(bad,COUNT(bad)));
    assert(!luosValidateShaderSpirv(NULL,0));
    assert(!luosValidateShaderSpirv(vk_frag_spv,1025));
    puts("SPIR-V validator: Vulkan 1.0 modules accepted, malformed/oversize modules rejected");
#endif
    return 0;
}
