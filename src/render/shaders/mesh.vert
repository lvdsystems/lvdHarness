#version 440
// SPDX-License-Identifier: Apache-2.0
layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inColor;
layout(location = 3) in vec4 iM0;
layout(location = 4) in vec4 iM1;
layout(location = 5) in vec4 iM2;
layout(location = 6) in vec4 iM3;
layout(location = 7) in vec4 iColor;

layout(std140, binding = 0) uniform Frame {
    mat4 viewProj;
    vec4 eye;        // xyz = eye position (persp) or view direction towards the camera (ortho); w = 1 if ortho
    vec4 lightDir;   // xyz = fixed key light direction (towards the light)
    vec4 clip[3];    // section planes: xyz = normal of the removed side, w = offset
    vec4 params;     // x = flat colour mode, y = bit mask of enabled section planes, z = (index of the plane left out of the clipping) + 1, 0 = none
    vec4 flatColor;
} u;

layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec4 vColor;
layout(location = 2) out vec3 vWorld;

out gl_PerVertex { vec4 gl_Position; };

void main() {
    mat4 model = mat4(iM0, iM1, iM2, iM3);
    vec4 world = model * vec4(inPos, 1.0);
    vWorld = world.xyz;
    vNormal = mat3(model) * inNormal;
    vColor = iColor.a > 0.5 ? vec4(iColor.rgb, 1.0) : inColor;  // per-instance colour override
    gl_Position = u.viewProj * world;
}
