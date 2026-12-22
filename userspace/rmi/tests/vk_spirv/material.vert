// SPDX-License-Identifier: MIT
#version 450
layout(location=0) in vec3 point;
layout(location=1) in vec3 color;
layout(location=0) out vec3 uvw;
out gl_PerVertex { vec4 gl_Position; };
layout(push_constant) uniform Transform { mat4 model; } scene;
void main() {
    gl_Position=scene.model*vec4(point,1.0);
    uvw=color;
}
