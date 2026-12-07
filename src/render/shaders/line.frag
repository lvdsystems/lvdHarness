#version 440
// SPDX-License-Identifier: Apache-2.0
layout(location = 0) in vec3 vWorld;

layout(std140, binding = 0) uniform Frame {
    mat4 viewProj;
    vec4 eye;
    vec4 lightDir;
    vec4 clip[3];
    vec4 params;
    vec4 flatColor;
} u;

layout(location = 0) out vec4 fragColor;

void main() {
    int mask = int(u.params.y + 0.5);
    int skip = int(u.params.z + 0.5) - 1;  // params.z = index of the left-out plane + 1, 0 = none
    for (int i = 0; i < 3; ++i) {
        if (((mask >> i) & 1) != 0 && i != skip && dot(vWorld, u.clip[i].xyz) - u.clip[i].w > 0.0) discard;
    }
    fragColor = u.flatColor;
}
