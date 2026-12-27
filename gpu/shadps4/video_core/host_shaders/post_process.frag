// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

layout (location = 0) in vec2 uv;
layout (location = 0) out vec4 color;

layout (binding = 0) uniform sampler2D texSampler;

layout (push_constant) uniform settings {
    float gamma;
    bool hdr;
    bool srgb_input;
    float sharpen; // 0: plain scaling, else the picture is made larger along its edges
} pp;

const float cutoff = 0.0031308, a = 1.055, b = 0.055, d = 12.92;
vec3 gamma(vec3 rgb) {
    return mix(
        a * pow(rgb, vec3(1.0 / (2.4 + 1.0 - pp.gamma))) - b,
        d * rgb / pp.gamma,
        lessThan(rgb, vec3(cutoff))
    );
}

// Exact inverse of gamma() at unit gamma, for buffers that are sRGB encoded but must be sampled
// through a UNORM view because Vulkan has no sRGB variant of the 10-bit format.
vec3 degamma(vec3 rgb) {
    return mix(
        pow(max(rgb + b, 0.0) / a, vec3(2.4)),
        rgb / d,
        lessThan(rgb, vec3(d * cutoff))
    );
}

// gow3: a small picture on a large screen. The 12 nearest pixels are weighted along the edge they form, the
// way FidelityFX FSR 1 (EASU, (c) AMD, MIT licence, host_shaders/fsr/ffx_fsr1.h) does it, but for the
// brightness alone (green): four gathers and one more read, cheap enough for a phone. The difference to the
// plain scaling then goes onto all three colours. Brightness counts as the eye sees it (square root).
vec4 GatherGreen(vec2 corner, vec2 pixel) {
    vec4 green = textureGather(texSampler, corner * pixel, 1);
    return pp.srgb_input ? green : sqrt(green);
}

void AddEdge(inout vec2 dir, inout float len, float w, float up, float left, float mid, float right, float down) {
    float dx = right - left, dy = down - up;
    float lx = clamp(abs(dx) / max(max(abs(right - mid), abs(mid - left)), 1.0 / 32768.0), 0.0, 1.0);
    float ly = clamp(abs(dy) / max(max(abs(down - mid), abs(mid - up)), 1.0 / 32768.0), 0.0, 1.0);
    dir += vec2(dx, dy) * w;
    len += (lx * lx + ly * ly) * w;
}

void AddPixel(inout float sum, inout float weight, vec2 off, vec2 dir, vec2 len, float lob, float clip, float value) {
    vec2 v = vec2(dot(off, dir), dot(off, vec2(-dir.y, dir.x))) * len;
    float d2 = min(dot(v, v), clip);
    float base = 0.4 * d2 - 1.0, window = lob * d2 - 1.0;
    float w = (1.5625 * base * base - 0.5625) * window * window;
    sum += value * w;
    weight += w;
}

// How much brighter (or darker) this place is than plain scaling makes it.
float EdgeDetail(float plain) {
    vec2 size = vec2(textureSize(texSampler, 0)), pixel = 1.0 / size;
    vec2 place = uv * size - 0.5, corner = floor(place), f = place - corner;
    // Most of a picture has no edge here: then the four pixels around this place are all it takes (the idea of Snapdragon
    // GSR 1). The result would lie between them anyway, so nobody sees where this begins.
    vec4 inner = GatherGreen(corner + 1.0, pixel);
    vec2 inner_low = min(inner.xy, inner.zw), inner_high = max(inner.xy, inner.zw);
    if (max(inner_high.x, inner_high.y) - min(inner_low.x, inner_low.y) < 5.0 / 255.0) {
        return 0.0;
    }
    //      b c
    //    e f g h      f: the pixel up left of this place
    //    i j k l
    //      n o
    // A gather returns down left, down right, up right, up left of the corner.
    vec4 ul = GatherGreen(corner, pixel);
    vec4 ur = GatherGreen(corner + vec2(2.0, 0.0), pixel);
    vec4 dl = GatherGreen(corner + vec2(0.0, 2.0), pixel);
    vec4 dr = GatherGreen(corner + vec2(2.0, 2.0), pixel);
    float b = ul.z, e = ul.x, ff = ul.y, c = ur.w, g = ur.x, h = ur.y;
    float i = dl.w, j = dl.z, n = dl.y, k = dr.w, l = dr.z, o = dr.x;

    vec2 dir = vec2(0.0);
    float len = 0.0;
    AddEdge(dir, len, (1.0 - f.x) * (1.0 - f.y), b, e, ff, g, j);
    AddEdge(dir, len, f.x * (1.0 - f.y), c, ff, g, h, k);
    AddEdge(dir, len, (1.0 - f.x) * f.y, ff, i, j, k, n);
    AddEdge(dir, len, f.x * f.y, g, j, k, l, o);
    float strength = dot(dir, dir);
    dir = strength < 1.0 / 32768.0 ? vec2(1.0, 0.0) : dir / sqrt(strength);
    len *= 0.5;
    len *= len;
    float stretch = dot(dir, dir) / max(abs(dir.x), abs(dir.y));
    vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lob = 0.5 - 0.29 * len, clip = 1.0 / lob;

    float sum = 0.0, weight = 0.0;
    AddPixel(sum, weight, vec2(0.0, -1.0) - f, dir, len2, lob, clip, b);
    AddPixel(sum, weight, vec2(1.0, -1.0) - f, dir, len2, lob, clip, c);
    AddPixel(sum, weight, vec2(-1.0, 0.0) - f, dir, len2, lob, clip, e);
    AddPixel(sum, weight, vec2(0.0, 0.0) - f, dir, len2, lob, clip, ff);
    AddPixel(sum, weight, vec2(1.0, 0.0) - f, dir, len2, lob, clip, g);
    AddPixel(sum, weight, vec2(2.0, 0.0) - f, dir, len2, lob, clip, h);
    AddPixel(sum, weight, vec2(-1.0, 1.0) - f, dir, len2, lob, clip, i);
    AddPixel(sum, weight, vec2(0.0, 1.0) - f, dir, len2, lob, clip, j);
    AddPixel(sum, weight, vec2(1.0, 1.0) - f, dir, len2, lob, clip, k);
    AddPixel(sum, weight, vec2(2.0, 1.0) - f, dir, len2, lob, clip, l);
    AddPixel(sum, weight, vec2(0.0, 2.0) - f, dir, len2, lob, clip, n);
    AddPixel(sum, weight, vec2(1.0, 2.0) - f, dir, len2, lob, clip, o);
    float value = sum / weight;
    // A little contrast against the surroundings, but never beyond the four pixels around this place: no halos.
    float around = (b + c + e + h + i + l + n + o) * 0.125;
    value += (value - around) * pp.sharpen;
    vec4 near = vec4(ff, g, j, k);
    vec2 low = min(near.xy, near.zw), high = max(near.xy, near.zw);
    return clamp(value, min(low.x, low.y), max(high.x, high.y)) - (pp.srgb_input ? plain : sqrt(plain));
}

void main() {
    vec4 color_linear = texture(texSampler, uv);
    float detail = pp.sharpen > 0.0 && !pp.hdr ? EdgeDetail(color_linear.g) : 0.0;
    if (pp.hdr) {
        color = color_linear;
    } else {
        if (pp.srgb_input) color_linear.rgb = degamma(color_linear.rgb);
        color = vec4(clamp(gamma(color_linear.rgb) + detail, 0.0, 1.0), color_linear.a);
    }
}
