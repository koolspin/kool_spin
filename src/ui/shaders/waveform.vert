#version 440
// SPDX-License-Identifier: GPL-3.0-or-later
// One quad for each row. The uniform buffer is RowUniforms in
// waveform_renderer.cpp.

layout(std140, binding = 0) uniform Row {
    mat4 clip;
    vec4 rect;
    vec4 points;
    ivec4 level;
    vec4 lines;
    vec4 track;
    vec4 low;
    vec4 mid;
    vec4 high;
    vec4 background;
    vec4 row_edge;
    vec4 grid;
    vec4 track_edge;
    vec4 playhead;
}
row;

/// In pixels, from the row's top left corner.
layout(location = 0) out vec2 place;

void main() {
    vec2 corner = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1);
    place = corner * row.rect.zw;
    gl_Position = row.clip * vec4(row.rect.xy + place, 0.0, 1.0);
}
