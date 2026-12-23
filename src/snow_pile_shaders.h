// Christmas Spirit: what pushed snow looks like (GLSL 3.30): the heap before a blade (snow_spray.cpp) and the banks and heaps that
// lie (snow_pile_view.cpp). The same lumps and the same grain in both, so nothing changes when the one becomes the other.
#pragma once

// Lumps of a hand's to a head's size, about -1..1 (snow_piles.h Lumps: the same, to the last lump).
#define XMAS_LUMPS R"(
uniform sampler2D noise_tex;
float smooth_(vec2 uv) {              // the noise without its texels showing
    vec2 q = uv * 64.0 - 0.5, f = fract(q);
    return textureLod(noise_tex, (floor(q) + f * f * f * (f * (f * 6.0 - 15.0) + 10.0) + 0.5) / 64.0, 2.0).b;
}
float lump(vec3 p) {
    float a = smooth_(p.xz * 0.075 + p.y * 0.055) + smooth_(p.zy * 0.083 + p.x * 0.047 + 0.4) - 1.0;
    float b = smooth_(p.xz * 0.21 + p.y * 0.17) + smooth_(p.yx * 0.23 + p.z * 0.13 + 0.7) - 1.0;
    a = sqrt(a * a + 0.010), b = sqrt(b * b + 0.008);                        // (round tops, soft clefts between)
    return (0.40 - a * 1.8) * 1.1 + (0.30 - b * 1.7) * 0.75;
}
)"

// Where a corner goes in the picture, its depth as the game writes it: the logarithm of how far it is (as XMAS_DISTANCE). From corner
// to corner of squares this small that is straight to a hair; so what is hidden is known before it is shaded. less: nearer by so much.
#define XMAS_CORNER R"(
uniform vec3 depth_from;
uniform vec2 log_depth;
uniform int depth_ray;
vec4 corner(vec4 clip, vec3 p, vec2 less) {
    float away = (depth_ray == 0 ? clip.w : distance(p, depth_from)) * less.x - less.y;
    return vec4(clip.xy, (log2(max(away * log_depth.y + 1.0, 1e-3)) / log2(log_depth.x) * 2.0 - 1.0) * clip.w, clip.w);
}
)"

// A clod or a crumb, one of the shapes in snow_clods.h. of: its place in the snow (it decides the shape); vertex: 0..35, or 0..143 in
// four times as many triangles (fine). Gives the corner (about 0.7 from its middle) and the normal there, turned with it.
#define XMAS_CLOD R"(
uniform sampler2D clod_shapes;
float chance_(vec3 p) { p = fract(p * vec3(0.1031, 0.1030, 0.0973)); p += dot(p, p.yzx + 33.33); return fract((p.x + p.y) * p.z); }
mat3 turned_(vec3 of) {
    float a = chance_(of + 1.7) * 6.2831853, b = (chance_(of + 4.1) - 0.5) * 1.8, c = (chance_(of + 9.3) - 0.5) * 1.8;
    return mat3(cos(a), 0, sin(a), 0, 1, 0, -sin(a), 0, cos(a)) * mat3(1, 0, 0, 0, cos(b), -sin(b), 0, sin(b), cos(b)) * mat3(cos(c), -sin(c), 0, sin(c), cos(c), 0, 0, 0, 1);
}
vec3 clod(vec3 of, int vertex, bool fine_, mat3 turn, out vec3 n) {
    ivec2 at = ivec2(vertex + (fine_ ? 0 : 144), min(int(chance_(of + 5.3) * 64.0), 63) * 2);
    n = turn * texelFetch(clod_shapes, at + ivec2(0, 1), 0).xyz;
    return turn * texelFetch(clod_shapes, at, 0).xyz;
}
)"

// What lies in a pile's shade, multiplied with what is there (the normals by one). left: how much light is.
#define XMAS_SHADE_IN R"(#version 330 core
layout(location = 0) out vec4 out_color;
layout(location = 1) out vec4 out_normal;
void shade(float left) {
    if (left > 0.995) discard;
    out_color = vec4(pow(vec3(left), vec3(1.12, 1.0, 0.86)), 1.0);                      // (what is left is the sky's)
    out_normal = vec4(1.0);
}
)"

// The surface: colour and normal into the game's. stuff: where in the snow (it goes with the snow);
// from_eye: where it is; hollow: less than 0 in a cleft. Put MORE_LOOK between: void more(inout vec3 n, inout vec3 white).
#define XMAS_PILE_IN R"(#version 330 core
in vec3 stuff, from_eye, normal;
in float hollow;
layout(location = 0) out vec4 out_color;
layout(location = 1) out vec4 out_normal;
uniform sampler2D noise_tex;
float grain(vec2 p) { return texture(noise_tex, p * 0.9).b * 0.6 + texture(noise_tex, p.yx * 2.3 + 0.37).a * 0.4; }
// The grain, seen from the three sides (each where the surface faces it: from any other it would be drawn out to lines): how high
// it is, and which way it rises.
vec4 fine(vec3 p, vec3 n) {
    vec3 w = max(abs(n) - 0.25, 0.0);
    w /= w.x + w.y + w.z;
    const float E = 0.012;
    vec4 all = vec4(0.0);
    if (w.y > 0.0) { float f = grain(p.xz); all += w.y * vec4(grain(p.xz + vec2(E, 0.0)) - f, 0.0, grain(p.xz + vec2(0.0, E)) - f, f); }
    if (w.x > 0.0) { float f = grain(p.zy + 0.5); all += w.x * vec4(0.0, grain(p.zy + vec2(0.5, 0.5 + E)) - f, grain(p.zy + vec2(0.5 + E, 0.5)) - f, f); }
    if (w.z > 0.0) { float f = grain(p.xy + 0.2); all += w.z * vec4(grain(p.xy + vec2(0.2 + E, 0.2)) - f, grain(p.xy + vec2(0.2, 0.2 + E)) - f, 0.0, f); }
    return all;
}
// Pushed snow is rubble: the nearest of the crumbs it is made of. The way from its middle, and how far the gap to the next one is.
vec4 rubble(vec3 p) {
    vec3 base = floor(p - 0.5), nearest = vec3(0.0);
    float one = 9.0, two = 9.0;
    for (int i = 0; i < 8; ++i) {
        vec3 c = base + vec3(i & 1, (i >> 1) & 1, i >> 2), h = fract(mod(c, 500.0) * vec3(0.1031, 0.1030, 0.0973)); // (the same every kilometre: places are told within one)
        h += dot(h, h.yxz + 33.33);
        vec3 way = p - (c + 0.14 + 0.72 * fract((h.xxy + h.yxx) * h.zyx));
        float d = dot(way, way);
        if (d < one) two = one, one = d, nearest = way;
        else two = min(two, d);
    }
    return vec4(nearest, sqrt(two) - sqrt(one));
}
)"
#define XMAS_PILE_OUT R"(
void main() {
    vec3 even = normalize(normal);
    vec4 grained = fine(stuff, even);
    // Rubble of a hand's size and of a finger's, more of it in some places than in others; none where it is finer than a pixel.
    float wide = length(fwidth(stuff));
    vec4 much = texture(noise_tex, stuff.xz * 0.13 + stuff.y * 0.09);
    vec2 seen = vec2(0.28 + 0.62 * smoothstep(0.34, 0.62, much.r), 0.34 + 0.56 * smoothstep(0.34, 0.62, much.g)) * (1.0 - smoothstep(vec2(0.25), vec2(0.80), wide * vec2(8.0, 23.0)));
    vec3 broken = vec3(0.0);
    float gaps = 0.0;
    if (seen.x > 0.01) { vec4 r = rubble(stuff * mix(vec3(6.5, 8.0, 7.0), vec3(8.5, 7.0, 9.5), step(0.5, much.b)) + grained.w * 0.8); broken += r.xyz * 0.95 * seen.x, gaps += (1.0 - smoothstep(0.0, 0.20, r.w)) * seen.x * 0.42; }
    if (seen.y > 0.01) { vec4 r = rubble(stuff.yzx * 21.0 + grained.w * 1.3); broken += r.zxy * 0.80 * seen.y, gaps += (1.0 - smoothstep(0.0, 0.26, r.w)) * seen.y * 0.36; }
    // Light goes through snow and comes out beside where it went in: its shapes are softer in light than they are.
    // (The game's sky lights hardly anything from the side: what doesn't face up is black there. Snow never is.)
    vec3 n = normalize(mix(even, vec3(0.0, 1.0, 0.0), 0.50) + broken * 0.62 - even * dot(broken, even) * 0.45 - grained.xyz * 0.6);
    n = normalize(vec3(n.x, max(n.y, 0.42), n.z));
    float deep = smoothstep(0.30, -0.80, hollow + (grained.w - 0.5) * 0.6);          // clefts: a little less gets in
    vec3 white = mix(vec3(0.865, 0.885, 0.915), vec3(0.62, 0.69, 0.79), deep * 0.9) * (1.0 - gaps * vec3(0.34, 0.27, 0.20));
    more(n, white);
    out_color = vec4(white, 1.0);
    out_normal = vec4(n, 1.0);
}
)"
