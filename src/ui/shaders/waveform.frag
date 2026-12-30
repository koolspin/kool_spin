#version 440
// SPDX-License-Identifier: GPL-3.0-or-later
// A deck's row: its bands, grid lines, ends, and the playhead
// (specs/waveforms/spec.md requirements 15 to 17). Its work depends on the
// pixels alone: at most 5 points are read for each.

layout(std140, binding = 0) uniform Row {
    mat4 clip;
    /// The row in the target: x, y, width, height.
    vec4 rect;
    /// x: the point at the left edge, as what's left after level.w; y: points
    /// in a pixel, at most 2; z: 1 with a waveform.
    vec4 points;
    /// The level's first texel, its points, the texture's width, and the whole
    /// number of points before the left edge.
    ivec4 level;
    /// The first grid line, their spacing (0 without), and the playhead.
    vec4 lines;
    /// The track's start and end; z: 1 with a track.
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
layout(binding = 1) uniform sampler2D waveform;

layout(location = 0) in vec2 place;
layout(location = 0) out vec4 color;

/// Each band's height, as a part of the row's.
const vec3 kHeights = vec3(1.0, 0.8, 0.55);

/// The bands of a point, counted from the left edge; silence outside the track.
vec3 point_at(int index) {
    int n = index + row.level.w;
    if (n < 0 || n >= row.level.y) {
        return vec3(0.0);
    }
    n += row.level.x;
    return texelFetch(waveform, ivec2(n % row.level.z, n / row.level.z), 0).rgb;
}

/// Between two points, whose values are at their middles.
vec3 between(float at) {
    float shifted = at - 0.5;
    float whole = floor(shifted);
    return mix(point_at(int(whole)), point_at(int(whole) + 1), shifted - whole);
}

/// How much of the pixel a line of `width` pixels at `x` covers.
float line_cover(float x, float width) {
    return clamp((width * 0.5) + 0.5 - abs(place.x - x), 0.0, 1.0);
}

void main() {
    vec3 shown = row.background.rgb;
    bool inside = row.track.z > 0.5 && place.x >= row.track.x && place.x <= row.track.y;

    if (row.points.z > 0.5) {
        float left = row.points.x + ((place.x - 0.5) * row.points.y);
        float right = left + row.points.y;
        // The highest of what the pixel covers: its edges, and the points
        // whose middles are between them, of which there are at most 3.
        vec3 value = max(between(left), between(right));
        int first = int(ceil(left - 0.5));
        for (int n = 0; n < 3; ++n) {
            if (float(first + n) + 0.5 <= right) {
                value = max(value, point_at(first + n));
            }
        }
        float half_height = row.rect.w * 0.5;
        vec3 heights = sqrt(value) * kHeights * half_height;
        // Silence has no height at all, not a line.
        vec3 cover = clamp(heights - abs(place.y - half_height) + 0.5, 0.0, 1.0) *
                     step(vec3(0.001), value);
        shown = mix(shown, row.low.rgb, cover.x);
        shown = mix(shown, row.mid.rgb, cover.y);
        shown = mix(shown, row.high.rgb, cover.z);
    }
    if (row.lines.y > 0.0 && inside) {
        // None before the first one.
        float n = max(round((place.x - row.lines.x) / row.lines.y), 0.0);
        shown = mix(shown, row.grid.rgb, line_cover(row.lines.x + (n * row.lines.y), 1.0));
    }
    if (row.track.z > 0.5) {
        shown = mix(shown, row.track_edge.rgb,
                    max(line_cover(row.track.x, 2.0), line_cover(row.track.y, 2.0)));
    }
    if (place.y > row.rect.w - 1.0) {
        shown = row.row_edge.rgb;
    }
    shown = mix(shown, row.playhead.rgb, line_cover(row.lines.z, 2.0));
    color = vec4(shown, 1.0);
}
