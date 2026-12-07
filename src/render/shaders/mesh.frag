#version 440
// SPDX-License-Identifier: Apache-2.0
layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec4 vColor;
layout(location = 2) in vec3 vWorld;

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
    if (u.params.x > 0.5) {
        fragColor = u.flatColor;
        return;
    }
    vec3 v = u.eye.w > 0.5 ? normalize(u.eye.xyz) : normalize(u.eye.xyz - vWorld);
    vec3 n = normalize(vNormal);
    if (dot(n, v) < 0.0) n = -n;  // two-sided: tessellation winding is not trusted
    float headlight = max(dot(n, v), 0.0);
    float key = max(dot(n, normalize(u.lightDir.xyz)), 0.0);
    float spec = pow(max(dot(n, normalize(v + normalize(u.lightDir.xyz))), 0.0), 40.0) * 0.15;
    float lit = 0.28 + 0.50 * headlight + 0.30 * key;
    // params.w > 0: translucent draw (ghost pass: preview of a feature), its value is the opacity
    fragColor = vec4(vColor.rgb * lit + vec3(spec), u.params.w > 0.0 ? u.params.w : 1.0);
}
