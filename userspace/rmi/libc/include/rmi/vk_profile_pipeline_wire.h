/* SPDX-License-Identifier: MIT */
#ifndef RMI_VK_PROFILE_PIPELINE_WIRE_H
#define RMI_VK_PROFILE_PIPELINE_WIRE_H
#include <stdint.h>
#define RMI_VK_PROFILE_BINDINGS 4u
#define RMI_VK_PROFILE_ATTRS 16u
#define RMI_VK_PROFILE_COLORS 4u
struct rmi_vk_profile_binding {
    uint32_t binding, stride, rate;
};
struct rmi_vk_profile_attr {
    uint32_t location, binding, format, offset;
};
struct rmi_vk_profile_blend {
    uint32_t enable, src, dst, op, src_alpha, dst_alpha, op_alpha, mask;
};
struct rmi_vk_profile_pipeline {
    uint32_t version, topology, cull, front, depth_test, depth_write, depth_compare;
    uint32_t bindings, attrs, colors, depth_format, reserved;
    uint64_t layout, vertex, fragment;
    struct rmi_vk_profile_binding binding[RMI_VK_PROFILE_BINDINGS];
    struct rmi_vk_profile_attr attr[RMI_VK_PROFILE_ATTRS];
    uint32_t color_format[RMI_VK_PROFILE_COLORS];
    struct rmi_vk_profile_blend blend[RMI_VK_PROFILE_COLORS];
    uint32_t bias_enable,bias_constant,bias_slope,bias_reserved;
};
#endif
