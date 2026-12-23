// SPDX-License-Identifier: MIT
/* Included by rmi_space_gpu.c after arg_next/gl_build. This is a strict,
 * positive subset of the existing GL protocol, not a raw Mesa call gateway. */
struct surf_arg {
    uint8_t type;
    uint64_t value;
    const uint8_t *data;
    uint32_t len;
};
static bool surf_string(const struct surf_arg *a,uint32_t max) {
    return a->type==RMI_GPU_ARG_BYTES && a->len && a->len<=max &&
        memchr(a->data,0,a->len)==a->data+a->len-1;
}
static bool surf_buffer_target(uint64_t t) {
    return t==GL_ARRAY_BUFFER || t==GL_ELEMENT_ARRAY_BUFFER || t==GL_COPY_WRITE_BUFFER || t==GL_COPY_READ_BUFFER || t==GL_UNIFORM_BUFFER;
}
static bool surf_count(uint64_t n, unsigned unit) { return n>0 && n<=4080/unit; }
static bool surf_out(const struct surf_arg *a,uint32_t n) {
    return a->type==RMI_GPU_ARG_OUT && a->len==n;
}
static bool surf_bytes(const struct surf_arg *a,uint64_t n) {
    return a->type==RMI_GPU_ARG_BYTES && a->len==n && n>0;
}
static bool surf_range(uint64_t offset,uint64_t count) {
    return offset<=INT64_MAX && count<=INT64_MAX-offset;
}
/* Sized formats accepted by immutable storage; the surface lease supplies
 * a process-private context. Bound total texels before calling the driver. */
static bool surf_rgba32(uint64_t format,uint64_t type) {
    return (format==GL_RGBA || format==GL_BGRA) &&
        (type==GL_UNSIGNED_BYTE || type==GL_UNSIGNED_INT_2_10_10_10_REV || type==GL_UNSIGNED_INT_10_10_10_2);
}
static bool surf_tex_format(uint64_t f) {
    switch(f) {
    case GL_R8: case GL_RG8: case GL_RGB8: case GL_RGBA8:
    case GL_R16: case GL_RG16: case GL_R16F: case GL_RG16F: case GL_RGBA16F:
    case GL_R32F: case GL_RG32F: case GL_RGBA32F: case GL_RGB10_A2:
    case GL_RGB5_A1: case GL_RGB565: case GL_DEPTH_COMPONENT16:
    case GL_DEPTH_COMPONENT24: case GL_DEPTH_COMPONENT32: case GL_DEPTH24_STENCIL8:return true;
    default:return false;
    }
}
static bool surf_tex_size(uint64_t w,uint64_t h,uint64_t d) {
    return w && w<=8192 && h && h<=8192 && d && d<=2048 && w*h*d<=16u*1024*1024;
}
static int surf_validate(uint16_t op,const struct mesa_gl_sig *sig,const uint8_t *p,uint32_t n) {
    struct surf_arg a[16]={0};
    struct rmi_argbuf b={p,n,0};
    if (sig->argc>16 || n>GPU_BATCH_PAYLOAD+144 || (!p&&n)) return RMI_ERR_INVAL;
    for (unsigned i=0;i<sig->argc;i++) {
        if (b.pos>=b.len || arg_next(&b,&a[i].type,&a[i].value,&a[i].data,&a[i].len))
            return RMI_ERR_INVAL;
        switch(sig->types[i]) {
        case M_T_I: if (a[i].type!=RMI_GPU_ARG_INT) return RMI_ERR_INVAL;break;
        case M_T_F: if (a[i].type!=RMI_GPU_ARG_FLOAT) return RMI_ERR_INVAL;break;
        case M_T_D: if (a[i].type!=RMI_GPU_ARG_DOUBLE) return RMI_ERR_INVAL;break;
        case M_T_P:
            if (a[i].type!=RMI_GPU_ARG_BYTES && a[i].type!=RMI_GPU_ARG_NULL &&
                a[i].type!=RMI_GPU_ARG_OUT) return RMI_ERR_INVAL;
            break;
        default:return RMI_ERR_NOIMPL;
        }
    }
    if (b.pos!=b.len) return RMI_ERR_INVAL;
#define V(i) a[i].value
#define REQUIRE(x) return (x)?RMI_OK:RMI_ERR_INVAL
    switch(op) {
    /* Pure scalar operations. None accepts a host pointer, imports an
     * external object, enumerates private GL names, or changes pixel packing. */
    case GPU_CMD_GL_BLEND_COLOR: case GPU_CMD_GL_BLEND_EQUATION_SEPARATE:
    case GPU_CMD_GL_BLEND_FUNC_SEPARATE: case GPU_CMD_GL_CLEAR_STENCIL:
    case GPU_CMD_GL_DEPTH_RANGE: case GPU_CMD_GL_LINE_WIDTH: case GPU_CMD_GL_POINT_SIZE:
    case GPU_CMD_GL_POLYGON_MODE: case GPU_CMD_GL_POLYGON_OFFSET: case GPU_CMD_GL_SAMPLE_COVERAGE:
    case GPU_CMD_GL_STENCIL_FUNC: case GPU_CMD_GL_STENCIL_FUNC_SEPARATE:
    case GPU_CMD_GL_STENCIL_MASK: case GPU_CMD_GL_STENCIL_MASK_SEPARATE:
    case GPU_CMD_GL_STENCIL_OP: case GPU_CMD_GL_STENCIL_OP_SEPARATE:
    case GPU_CMD_GL_FLUSH: case GPU_CMD_GL_IS_ENABLED:
    case GPU_CMD_GL_IS_BUFFER: case GPU_CMD_GL_IS_TEXTURE:
    case GPU_CMD_GL_IS_SHADER: case GPU_CMD_GL_IS_PROGRAM: case GPU_CMD_GL_IS_VERTEX_ARRAY:
    case GPU_CMD_GL_DETACH_SHADER: case GPU_CMD_GL_VALIDATE_PROGRAM:
    case GPU_CMD_GL_UNIFORM1UI: case GPU_CMD_GL_UNIFORM2UI:
    case GPU_CMD_GL_UNIFORM3UI: case GPU_CMD_GL_UNIFORM4UI:
    case GPU_CMD_GL_TEX_PARAMETERF: case GPU_CMD_GL_GENERATE_MIPMAP:
    case GPU_CMD_GL_BIND_SAMPLER: case GPU_CMD_GL_SAMPLER_PARAMETERI:
    case GPU_CMD_GL_SAMPLER_PARAMETERF: case GPU_CMD_GL_IS_SAMPLER:
    case GPU_CMD_GL_BEGIN_QUERY: case GPU_CMD_GL_END_QUERY: case GPU_CMD_GL_IS_QUERY:
    case GPU_CMD_GL_QUERY_COUNTER:
    case GPU_CMD_GL_MATRIX_MODE:
    case GPU_CMD_GL_LOAD_IDENTITY:
    case GPU_CMD_GL_PUSH_MATRIX:
    case GPU_CMD_GL_POP_MATRIX:
    case GPU_CMD_GL_ROTATEF:
    case GPU_CMD_GL_ROTATED:
    case GPU_CMD_GL_TRANSLATEF:
    case GPU_CMD_GL_TRANSLATED:
    case GPU_CMD_GL_SCALEF:
    case GPU_CMD_GL_SCALED:
    case GPU_CMD_GL_FRUSTUM:
    case GPU_CMD_GL_ORTHO:
    case GPU_CMD_GL_COLOR3F:
    case GPU_CMD_GL_COLOR4F:
    case GPU_CMD_GL_COLOR3UB:
    case GPU_CMD_GL_COLOR4UB:
    case GPU_CMD_GL_NORMAL3F:
    case GPU_CMD_GL_TEX_COORD1F:
    case GPU_CMD_GL_TEX_COORD2F:
    case GPU_CMD_GL_TEX_COORD3F:
    case GPU_CMD_GL_TEX_COORD4F:
    case GPU_CMD_GL_VERTEX2F:
    case GPU_CMD_GL_VERTEX3F:
    case GPU_CMD_GL_VERTEX4F:
    case GPU_CMD_GL_VERTEX2D:
    case GPU_CMD_GL_VERTEX3D:
    case GPU_CMD_GL_VERTEX4D:
    case GPU_CMD_GL_BEGIN:
    case GPU_CMD_GL_END:
    case GPU_CMD_GL_ALPHA_FUNC:
    case GPU_CMD_GL_COLOR_MATERIAL:
    case GPU_CMD_GL_SHADE_MODEL:
    case GPU_CMD_GL_CLEAR_COLOR: case GPU_CMD_GL_CLEAR: case GPU_CMD_GL_CLEAR_DEPTH: case GPU_CMD_GL_CLEAR_DEPTHF:
    case GPU_CMD_GL_VIEWPORT: case GPU_CMD_GL_SCISSOR:
    case GPU_CMD_GL_BLEND_FUNC: case GPU_CMD_GL_BLEND_EQUATION:
    case GPU_CMD_GL_DEPTH_FUNC: case GPU_CMD_GL_DEPTH_MASK: case GPU_CMD_GL_COLOR_MASK:
    case GPU_CMD_GL_CULL_FACE: case GPU_CMD_GL_FRONT_FACE:
    case GPU_CMD_GL_CREATE_PROGRAM: case GPU_CMD_GL_CREATE_SHADER:
    case GPU_CMD_GL_COMPILE_SHADER: case GPU_CMD_GL_ATTACH_SHADER:
    case GPU_CMD_GL_LINK_PROGRAM: case GPU_CMD_GL_USE_PROGRAM:
    case GPU_CMD_GL_DELETE_SHADER: case GPU_CMD_GL_DELETE_PROGRAM:
    case GPU_CMD_GL_UNIFORM1F: case GPU_CMD_GL_UNIFORM2F: case GPU_CMD_GL_UNIFORM3F: case GPU_CMD_GL_UNIFORM4F:
    case GPU_CMD_GL_UNIFORM1I: case GPU_CMD_GL_UNIFORM2I: case GPU_CMD_GL_UNIFORM3I: case GPU_CMD_GL_UNIFORM4I:
    case GPU_CMD_GL_BIND_VERTEX_ARRAY: case GPU_CMD_GL_ENABLE_VERTEX_ATTRIB_ARRAY:
    case GPU_CMD_GL_DISABLE_VERTEX_ATTRIB_ARRAY: case GPU_CMD_GL_ACTIVE_TEXTURE:
    case GPU_CMD_GL_BIND_TEXTURE: case GPU_CMD_GL_TEX_PARAMETERI:
    case GPU_CMD_GL_BIND_FRAMEBUFFER: case GPU_CMD_GL_BIND_RENDERBUFFER:
    case GPU_CMD_GL_FRAMEBUFFER_RENDERBUFFER: case GPU_CMD_GL_FRAMEBUFFER_TEXTURE2D:
    case GPU_CMD_GL_CHECK_FRAMEBUFFER_STATUS: case GPU_CMD_GL_READ_BUFFER: case GPU_CMD_GL_DRAW_BUFFER:
    case GPU_CMD_GL_BLIT_FRAMEBUFFER: case GPU_CMD_GL_GET_ERROR: case GPU_CMD_GL_FINISH:
        return RMI_OK;
    case GPU_CMD_GL_ENABLE: case GPU_CMD_GL_DISABLE:
        REQUIRE(V(0)==GL_DEPTH_TEST || V(0)==GL_BLEND || V(0)==GL_CULL_FACE ||
            V(0)==GL_SCISSOR_TEST || V(0)==GL_FRAMEBUFFER_SRGB || V(0)==GL_DITHER ||
            V(0)==GL_STENCIL_TEST || V(0)==GL_MULTISAMPLE || V(0)==GL_SAMPLE_ALPHA_TO_COVERAGE ||
            V(0)==GL_POLYGON_OFFSET_FILL || V(0)==GL_POLYGON_OFFSET_LINE ||
            V(0)==GL_POLYGON_OFFSET_POINT || V(0)==GL_PRIMITIVE_RESTART || V(0)==GL_PROGRAM_POINT_SIZE ||
            V(0)==GL_TEXTURE_2D || V(0)==GL_LIGHTING || V(0)==GL_COLOR_MATERIAL ||
            V(0)==GL_NORMALIZE || V(0)==GL_ALPHA_TEST || V(0)==GL_FOG ||
            (V(0)>=GL_LIGHT0 && V(0)<=GL_LIGHT7));
    case GPU_CMD_GL_GEN_BUFFERS: case GPU_CMD_GL_GEN_TEXTURES: case GPU_CMD_GL_GEN_VERTEX_ARRAYS:
    case GPU_CMD_GL_GEN_SAMPLERS: case GPU_CMD_GL_GEN_QUERIES:
        REQUIRE(surf_count(V(0),4) && surf_out(&a[1],(uint32_t)V(0)*4));
    case GPU_CMD_GL_GEN_FRAMEBUFFERS: case GPU_CMD_GL_GEN_RENDERBUFFERS:
        REQUIRE(V(0)==1 && surf_out(&a[1],4));
    case GPU_CMD_GL_DELETE_BUFFERS: case GPU_CMD_GL_DELETE_TEXTURES: case GPU_CMD_GL_DELETE_VERTEX_ARRAYS:
    case GPU_CMD_GL_DELETE_SAMPLERS: case GPU_CMD_GL_DELETE_QUERIES:
        REQUIRE(surf_count(V(0),4) && surf_bytes(&a[1],V(0)*4));
    case GPU_CMD_GL_DELETE_FRAMEBUFFERS: case GPU_CMD_GL_DELETE_RENDERBUFFERS:
        REQUIRE(V(0)==1 && surf_bytes(&a[1],4));
    case GPU_CMD_GL_BIND_BUFFER_BASE:
        REQUIRE(V(0)==GL_UNIFORM_BUFFER && V(1)<1024 && V(2)<=UINT32_MAX);
    case GPU_CMD_GL_BIND_BUFFER_RANGE:
        REQUIRE(V(0)==GL_UNIFORM_BUFFER && V(1)<1024 && V(2)<=UINT32_MAX &&
            surf_range(V(3),V(4)) && V(4)>0 && V(4)<=256ull*1024*1024);
    case GPU_CMD_GL_COPY_BUFFER_SUB_DATA:
        REQUIRE(surf_buffer_target(V(0)) && surf_buffer_target(V(1)) &&
            surf_range(V(2),V(4)) && surf_range(V(3),V(4)) && V(4)<=256ull*1024*1024);
    case GPU_CMD_GL_UNIFORM_BLOCK_BINDING:
        REQUIRE(V(0)<=UINT32_MAX && V(1)<=UINT32_MAX && V(2)<1024);
    case GPU_CMD_GL_BIND_BUFFER:
        REQUIRE(surf_buffer_target(V(0)) && V(1)<=UINT32_MAX);
    case GPU_CMD_GL_BUFFER_DATA:
        REQUIRE(surf_buffer_target(V(0)) && V(1)<=256ull*1024*1024 &&
            (a[2].type==RMI_GPU_ARG_NULL || surf_bytes(&a[2],V(1))));
    case GPU_CMD_GL_BUFFER_SUB_DATA:
        REQUIRE(surf_buffer_target(V(0)) && surf_range(V(1),V(2)) && surf_bytes(&a[3],V(2)));
    case GPU_CMD_GL_GET_BUFFER_SUB_DATA:
        REQUIRE(surf_buffer_target(V(0)) && surf_range(V(1),V(2)) &&
            V(2)>0 && V(2)<=4080 && surf_out(&a[3],(uint32_t)V(2)));
    case GPU_CMD_GL_GET_FLOATV:
        if (V(0)==GL_ALIASED_LINE_WIDTH_RANGE || V(0)==GL_ALIASED_POINT_SIZE_RANGE)
            REQUIRE(surf_out(&a[1],8));
        REQUIRE(V(0)==GL_MAX_TEXTURE_LOD_BIAS && surf_out(&a[1],4));
    case GPU_CMD_GL_GET_INTEGERV:
        REQUIRE((V(0)==GL_COPY_WRITE_BUFFER_BINDING || V(0)==GL_COPY_READ_BUFFER_BINDING ||
                 V(0)==GL_MAJOR_VERSION || V(0)==GL_MINOR_VERSION ||
                 V(0)==GL_MAX_TEXTURE_SIZE || V(0)==GL_CONTEXT_PROFILE_MASK ||
                 V(0)==GL_CONTEXT_FLAGS || V(0)==GL_MAX_VERTEX_ATTRIBS ||
                 V(0)==GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS || V(0)==GL_MAX_TEXTURE_IMAGE_UNITS ||
                 V(0)==GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS || V(0)==GL_MAX_RENDERBUFFER_SIZE ||
                 V(0)==GL_MAX_COLOR_ATTACHMENTS || V(0)==GL_MAX_DRAW_BUFFERS ||
                 V(0)==GL_MAX_SAMPLES || V(0)==GL_MAX_LABEL_LENGTH || V(0)==GL_MAX_TEXTURE_MAX_ANISOTROPY ||
                 V(0)==GL_MAX_ELEMENTS_INDICES || V(0)==GL_MAX_ARRAY_TEXTURE_LAYERS ||
                 V(0)==GL_ARRAY_BUFFER_BINDING || V(0)==GL_ELEMENT_ARRAY_BUFFER_BINDING ||
                 V(0)==GL_CURRENT_PROGRAM || V(0)==GL_VERTEX_ARRAY_BINDING ||
                 V(0)==GL_DRAW_FRAMEBUFFER_BINDING || V(0)==GL_READ_FRAMEBUFFER_BINDING ||
                 V(0)==GL_DRAW_BUFFER || V(0)==GL_DRAW_BUFFER0 || V(0)==GL_READ_BUFFER ||
                 V(0)==GL_ACTIVE_TEXTURE || V(0)==GL_TEXTURE_BINDING_2D ||
                 V(0)==GL_MAX_VERTEX_UNIFORM_COMPONENTS || V(0)==GL_MAX_FRAGMENT_UNIFORM_COMPONENTS ||
                 V(0)==GL_UNIFORM_BUFFER_BINDING || V(0)==GL_MAX_UNIFORM_BUFFER_BINDINGS ||
                 V(0)==GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT || V(0)==GL_MAX_UNIFORM_BLOCK_SIZE ||
                 V(0)==GL_MAX_VERTEX_UNIFORM_BLOCKS || V(0)==GL_MAX_FRAGMENT_UNIFORM_BLOCKS) && surf_out(&a[1],4));
    case GPU_CMD_GL_GET_STRING:
        REQUIRE(V(0)==GL_VENDOR || V(0)==GL_RENDERER || V(0)==GL_VERSION ||
            V(0)==GL_SHADING_LANGUAGE_VERSION);
    case GPU_CMD_GL_GET_BUFFER_PARAMETERIV:
        REQUIRE(surf_buffer_target(V(0)) && (V(1)==GL_BUFFER_SIZE || V(1)==GL_BUFFER_USAGE ||
            V(1)==GL_BUFFER_MAPPED || V(1)==GL_BUFFER_ACCESS) && surf_out(&a[2],4));
    case GPU_CMD_GL_GET_BUFFER_PARAMETERI64V:
        REQUIRE(surf_buffer_target(V(0)) && V(1)==GL_BUFFER_SIZE && surf_out(&a[2],8));
    case GPU_CMD_GL_GET_SHADER_INFO_LOG: case GPU_CMD_GL_GET_PROGRAM_INFO_LOG:
        REQUIRE(V(1)>0 && V(1)<=4080 && a[2].type==RMI_GPU_ARG_NULL &&
            surf_out(&a[3],(uint32_t)V(1)));
    case GPU_CMD_GL_GET_QUERY_OBJECTIV: case GPU_CMD_GL_GET_QUERY_OBJECTUIV:
        REQUIRE((V(1)==GL_QUERY_RESULT || V(1)==GL_QUERY_RESULT_AVAILABLE) && surf_out(&a[2],4));
    case GPU_CMD_GL_GET_QUERY_OBJECTI64V: case GPU_CMD_GL_GET_QUERY_OBJECTUI64V:
        REQUIRE((V(1)==GL_QUERY_RESULT || V(1)==GL_QUERY_RESULT_AVAILABLE) && surf_out(&a[2],8));
    case GPU_CMD_GL_GET_SHADERIV:
        REQUIRE((V(1)==GL_COMPILE_STATUS || V(1)==GL_INFO_LOG_LENGTH || V(1)==GL_SHADER_TYPE || V(1)==GL_DELETE_STATUS || V(1)==GL_SHADER_SOURCE_LENGTH) && surf_out(&a[2],4));
    case GPU_CMD_GL_HINT:
        REQUIRE((V(0)==GL_GENERATE_MIPMAP_HINT || V(0)==GL_FRAGMENT_SHADER_DERIVATIVE_HINT ||
                 V(0)==GL_LINE_SMOOTH_HINT || V(0)==GL_POLYGON_SMOOTH_HINT) &&
                (V(1)==GL_FASTEST || V(1)==GL_NICEST || V(1)==GL_DONT_CARE));
    case GPU_CMD_GL_GET_ATTACHED_SHADERS:
        REQUIRE(V(0)<=UINT32_MAX && V(1)<=1019 && surf_out(&a[2],4) &&
            (V(1)?surf_out(&a[3],(uint32_t)V(1)*4):a[3].type==RMI_GPU_ARG_NULL));
    case GPU_CMD_GL_GET_ACTIVE_UNIFORM: case GPU_CMD_GL_GET_ACTIVE_ATTRIB:
        REQUIRE(V(0)<=UINT32_MAX && V(1)<=UINT32_MAX && V(2)<=4064 &&
            surf_out(&a[3],4) && surf_out(&a[4],4) && surf_out(&a[5],4) &&
            (V(2)?surf_out(&a[6],(uint32_t)V(2)):a[6].type==RMI_GPU_ARG_NULL));
    case GPU_CMD_GL_GET_PROGRAMIV:
        REQUIRE((V(1)==GL_LINK_STATUS || V(1)==GL_INFO_LOG_LENGTH || V(1)==GL_VALIDATE_STATUS || V(1)==GL_DELETE_STATUS || V(1)==GL_ACTIVE_UNIFORMS || V(1)==GL_ACTIVE_ATTRIBUTES || V(1)==GL_ATTACHED_SHADERS || V(1)==GL_ACTIVE_UNIFORM_MAX_LENGTH || V(1)==GL_ACTIVE_ATTRIBUTE_MAX_LENGTH || V(1)==GL_ACTIVE_UNIFORM_BLOCKS || V(1)==GL_ACTIVE_UNIFORM_BLOCK_MAX_NAME_LENGTH) && surf_out(&a[2],4));
    case GPU_CMD_GL_GET_ACTIVE_UNIFORM_BLOCKIV:
        REQUIRE((V(2)==GL_UNIFORM_BLOCK_BINDING || V(2)==GL_UNIFORM_BLOCK_DATA_SIZE ||
            V(2)==GL_UNIFORM_BLOCK_NAME_LENGTH || V(2)==GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS ||
            V(2)==GL_UNIFORM_BLOCK_REFERENCED_BY_VERTEX_SHADER || V(2)==GL_UNIFORM_BLOCK_REFERENCED_BY_FRAGMENT_SHADER) &&
            surf_out(&a[3],4));
    case GPU_CMD_GL_GET_UNIFORM_BLOCK_INDEX:
    case GPU_CMD_GL_GET_UNIFORM_LOCATION:
    case GPU_CMD_GL_GET_ATTRIB_LOCATION:
        REQUIRE(surf_string(&a[1],256));
    case GPU_CMD_GL_BIND_ATTRIB_LOCATION:
        REQUIRE(surf_string(&a[2],256));
    case GPU_CMD_GL_SHADER_SOURCE: {
        /* Same offsets-in-bytes encoding as existing LuOS shaders: one
         * NUL-terminated source, table offset 8, no foreign lengths pointer. */
        uint32_t off=0,padding=1;
        if (V(1)!=1 || a[2].type!=RMI_GPU_ARG_BYTES || a[2].len<9 ||
            a[2].len>GPU_BATCH_PAYLOAD || a[3].type!=RMI_GPU_ARG_NULL) return RMI_ERR_INVAL;
        memcpy(&off,a[2].data,4);memcpy(&padding,a[2].data+4,4);
        REQUIRE(off==8 && !padding &&
            memchr(a[2].data+8,0,a[2].len-8)==a[2].data+a[2].len-1);
    }
        case GPU_CMD_GL_UNIFORM1FV: case GPU_CMD_GL_UNIFORM1IV: case GPU_CMD_GL_UNIFORM1UIV:
        REQUIRE(V(1)>0 && V(1)<=256 && surf_bytes(&a[2],V(1)*4));
    case GPU_CMD_GL_UNIFORM2FV: case GPU_CMD_GL_UNIFORM2IV: case GPU_CMD_GL_UNIFORM2UIV:
        REQUIRE(V(1)>0 && V(1)<=256 && surf_bytes(&a[2],V(1)*8));
    case GPU_CMD_GL_UNIFORM3FV: case GPU_CMD_GL_UNIFORM3IV: case GPU_CMD_GL_UNIFORM3UIV:
        REQUIRE(V(1)>0 && V(1)<=256 && surf_bytes(&a[2],V(1)*12));
    case GPU_CMD_GL_UNIFORM4FV: case GPU_CMD_GL_UNIFORM4IV: case GPU_CMD_GL_UNIFORM4UIV:
        REQUIRE(V(1)>0 && V(1)<=256 && surf_bytes(&a[2],V(1)*16));
    case GPU_CMD_GL_UNIFORM_MATRIX2FV:
        REQUIRE(V(1)>0 && V(1)<=256 && V(2)<=1 && surf_bytes(&a[3],V(1)*16));
    case GPU_CMD_GL_UNIFORM_MATRIX3FV:
        REQUIRE(V(1)>0 && V(1)<=256 && V(2)<=1 && surf_bytes(&a[3],V(1)*36));
    case GPU_CMD_GL_UNIFORM_MATRIX4FV:
        REQUIRE(V(1)>0 && V(1)<=256 && V(2)<=1 && surf_bytes(&a[3],V(1)*64));
    case GPU_CMD_GL_UNIFORM_MATRIX2X3FV:
        REQUIRE(V(1)>0 && V(1)<=256 && V(2)<=1 && surf_bytes(&a[3],V(1)*24));
    case GPU_CMD_GL_UNIFORM_MATRIX3X2FV:
        REQUIRE(V(1)>0 && V(1)<=256 && V(2)<=1 && surf_bytes(&a[3],V(1)*24));
    case GPU_CMD_GL_UNIFORM_MATRIX2X4FV:
        REQUIRE(V(1)>0 && V(1)<=256 && V(2)<=1 && surf_bytes(&a[3],V(1)*32));
    case GPU_CMD_GL_UNIFORM_MATRIX4X2FV:
        REQUIRE(V(1)>0 && V(1)<=256 && V(2)<=1 && surf_bytes(&a[3],V(1)*32));
    case GPU_CMD_GL_UNIFORM_MATRIX3X4FV:
        REQUIRE(V(1)>0 && V(1)<=256 && V(2)<=1 && surf_bytes(&a[3],V(1)*48));
    case GPU_CMD_GL_UNIFORM_MATRIX4X3FV:
        REQUIRE(V(1)>0 && V(1)<=256 && V(2)<=1 && surf_bytes(&a[3],V(1)*48));
    case GPU_CMD_GL_VERTEX_DIVISOR:
        REQUIRE(V(0)<16 && V(1)<=UINT32_MAX);
    case GPU_CMD_GL_DRAW_ARRAYS_INSTANCED:
        REQUIRE(V(1)<=INT32_MAX && V(2)<=16ull*1024*1024 && V(3)<=65536);
    case GPU_CMD_GL_DRAW_ELEMENTS_INSTANCED:
        REQUIRE(V(1)<=16ull*1024*1024 && V(4)<=65536 &&
            (V(2)==GL_UNSIGNED_BYTE || V(2)==GL_UNSIGNED_SHORT || V(2)==GL_UNSIGNED_INT) && V(3)<=INT64_MAX);
    case GPU_CMD_GL_READ_PIXELS:
        REQUIRE(V(2)>0 && V(3)>0 && V(2)<=1020 && V(3)<=1020 && V(2)*V(3)<=1020 &&
            surf_rgba32(V(4),V(5)) && surf_out(&a[6],(uint32_t)(V(2)*V(3)*4)));
    case GPU_CMD_GL_PIXEL_STOREI:
        REQUIRE((V(0)==GL_PACK_ALIGNMENT || V(0)==GL_UNPACK_ALIGNMENT) && (V(1)==1 || V(1)==2 || V(1)==4));
    case GPU_CMD_GL_VERTEX_ATTRIB_I_POINTER:
        REQUIRE(V(0)<16 && V(1)>=1 && V(1)<=4 && V(3)<=INT32_MAX && V(4)<=INT64_MAX &&
            (V(2)==GL_BYTE || V(2)==GL_UNSIGNED_BYTE || V(2)==GL_SHORT ||
             V(2)==GL_UNSIGNED_SHORT || V(2)==GL_INT || V(2)==GL_UNSIGNED_INT));
    case GPU_CMD_GL_VERTEX_ATTRIB_POINTER:
        /* Verify core context before admitting any commands; pointer is
         * an integer VBO offset, not a client-memory or host pointer. */
        REQUIRE(V(0)<16 && V(1)>=1 && V(1)<=4 && V(3)<=1 && V(4)<=INT32_MAX && V(5)<=INT64_MAX);
    case GPU_CMD_GL_DRAW_ARRAYS:
        REQUIRE(V(1)<=INT32_MAX && V(2)<=16ull*1024*1024);
    case GPU_CMD_GL_DRAW_ELEMENTS:
        REQUIRE(V(1)<=16ull*1024*1024 &&
            (V(2)==GL_UNSIGNED_BYTE || V(2)==GL_UNSIGNED_SHORT || V(2)==GL_UNSIGNED_INT) && V(3)<=INT64_MAX);
    case GPU_CMD_GL_RENDERBUFFER_STORAGE:
        REQUIRE(V(0)==GL_RENDERBUFFER && V(2)>0 && V(2)<=8192 && V(3)>0 && V(3)<=8192);
    case GPU_CMD_GL_VERTEX_ATTRIB4F:
        REQUIRE(V(0)<16);
    case GPU_CMD_GL_DRAW_RANGE_ELEMENTS:
        REQUIRE(V(1)<=V(2) && V(2)<=UINT32_MAX && V(3)<=16ull*1024*1024 &&
            (V(4)==GL_UNSIGNED_BYTE || V(4)==GL_UNSIGNED_SHORT || V(4)==GL_UNSIGNED_INT) && V(5)<=INT64_MAX);
    case GPU_CMD_GL_DRAW_BUFFERS: {
        if(V(0)>16 || (!V(0) && a[1].type!=RMI_GPU_ARG_NULL) ||
            (V(0) && !surf_bytes(&a[1],V(0)*4)))return RMI_ERR_INVAL;
        for(uint32_t i=0;i<V(0);i++) {
            uint32_t m;memcpy(&m,a[1].data+4*i,4);
            if(m!=GL_NONE && m!=GL_BACK && !(m>=GL_COLOR_ATTACHMENT0 && m<GL_COLOR_ATTACHMENT0+16))
                return RMI_ERR_INVAL;
        }
        return RMI_OK;
    }
    case GPU_CMD_GL_TEX_STORAGE2D:
        REQUIRE((V(0)==GL_TEXTURE_2D || V(0)==GL_TEXTURE_CUBE_MAP) && V(1)>0 && V(1)<=15 &&
            surf_tex_format(V(2)) && surf_tex_size(V(3),V(4),V(0)==GL_TEXTURE_CUBE_MAP?6:1));
    case GPU_CMD_GL_TEX_STORAGE3D:
        REQUIRE((V(0)==GL_TEXTURE_2D_ARRAY || V(0)==GL_TEXTURE_3D) && V(1)>0 && V(1)<=15 &&
            surf_tex_format(V(2)) && surf_tex_size(V(3),V(4),V(5)));
    case GPU_CMD_GL_TEX_IMAGE2D_MULTISAMPLE:
        REQUIRE(V(0)==GL_TEXTURE_2D_MULTISAMPLE && V(1)>0 && V(1)<=16 && V(5)<=1 &&
            surf_tex_format(V(2)) && surf_tex_size(V(3),V(4),V(1)));
    case GPU_CMD_GL_TEX_IMAGE3D:
        REQUIRE((V(0)==GL_TEXTURE_3D || V(0)==GL_TEXTURE_2D_ARRAY) && V(1)<=15 &&
            surf_tex_format(V(2)) && surf_tex_size(V(3),V(4),V(5)) && V(6)==0 &&
            surf_rgba32(V(7),V(8)) &&
            (a[9].type==RMI_GPU_ARG_NULL || surf_bytes(&a[9],V(3)*V(4)*V(5)*4)));
    case GPU_CMD_GL_TEX_SUB_IMAGE3D:
        REQUIRE((V(0)==GL_TEXTURE_2D_ARRAY || V(0)==GL_TEXTURE_3D) && V(1)<=15 &&
            V(2)<=8192 && V(3)<=8192 && V(4)<=2048 && surf_tex_size(V(5),V(6),V(7)) &&
            surf_rgba32(V(8),V(9)) &&
            surf_bytes(&a[10],V(5)*V(6)*V(7)*4));
    case GPU_CMD_GL_TEX_IMAGE2D:
        REQUIRE(V(0)==GL_TEXTURE_2D && V(1)<=15 && (V(2)==GL_RGBA8 || V(2)==GL_RGBA || V(2)==GL_RGB10_A2) &&
            V(3)>0 && V(3)<=8192 && V(4)>0 && V(4)<=8192 && V(5)==0 &&
            surf_rgba32(V(6),V(7)) &&
            (a[8].type==RMI_GPU_ARG_NULL || surf_bytes(&a[8],V(3)*V(4)*4)));
    case GPU_CMD_GL_TEX_SUB_IMAGE2D:
        REQUIRE(V(0)==GL_TEXTURE_2D && V(1)<=15 && V(2)<=8192 && V(3)<=8192 &&
            V(4)>0 && V(4)<=8192 && V(5)>0 && V(5)<=8192 &&
            surf_rgba32(V(6),V(7)) && surf_bytes(&a[8],V(4)*V(5)*4));
    default:return RMI_ERR_NOIMPL;
    }
#undef V
#undef REQUIRE
}
