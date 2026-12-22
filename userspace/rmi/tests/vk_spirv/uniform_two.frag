// SPDX-License-Identifier: MIT
#version 450
layout(location=0) out vec4 pixel;
layout(set=0,binding=1,std140) uniform TintA { vec4 value; } a;
layout(set=0,binding=3,std140) uniform TintB { vec4 value; } b;
void main() { pixel=a.value+b.value; }
