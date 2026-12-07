#version 440
// SPDX-License-Identifier: Apache-2.0
layout(location = 0) in vec3 inPos;
layout(location = 1) in vec4 iM0;
layout(location = 2) in vec4 iM1;
layout(location = 3) in vec4 iM2;
layout(location = 4) in vec4 iM3;

layout(std140, binding = 0) uniform Frame {
    mat4 viewProj;
    vec4 eye;
    vec4 lightDir;
    vec4 clip[3];
    vec4 params;
    vec4 flatColor;
} u;

layout(location = 0) out vec3 vWorld;

out gl_PerVertex { vec4 gl_Position; };

void main() {
    mat4 model = mat4(iM0, iM1, iM2, iM3);
    vec4 world = model * vec4(inPos, 1.0);
    vWorld = world.xyz;
    gl_Position = u.viewProj * world;
}
