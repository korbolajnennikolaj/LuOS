// SPDX-License-Identifier: MIT
#version 450
layout(location=0) in vec3 rgb;
layout(location=0) out vec4 pixel;
void main() { pixel=vec4(rgb,1.0); }
