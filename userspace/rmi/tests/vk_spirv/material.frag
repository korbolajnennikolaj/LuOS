// SPDX-License-Identifier: MIT
#version 450
layout(location=0) in vec3 uvw;
layout(location=0) out vec4 pixel;
layout(set=0,binding=0) uniform sampler2D material;
void main() {
    vec4 c=texture(material,uvw.xy);
    pixel=vec4(c.b, c.r, c.g, 1.0);
}
