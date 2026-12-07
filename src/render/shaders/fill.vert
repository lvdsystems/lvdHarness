#version 440
// SPDX-License-Identifier: Apache-2.0
// Clip space triangle (stencil clear between section cap batches).
layout(location = 0) in vec3 inPos;

out gl_PerVertex { vec4 gl_Position; };

void main() {
    gl_Position = vec4(inPos.xy, 0.0, 1.0);
}
