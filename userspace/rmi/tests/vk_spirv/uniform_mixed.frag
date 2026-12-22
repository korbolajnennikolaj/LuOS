// SPDX-License-Identifier: MIT
#version 450
layout(location=0) in vec3 uvw;
layout(location=0) out vec4 pixel;
layout(set=0,binding=0) uniform sampler2D material;
layout(set=0,binding=1,std140) uniform Tint { vec4 value; } tint;
void main() { pixel=texture(material,uvw.xy)*tint.value; }
