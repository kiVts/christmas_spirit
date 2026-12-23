// Christmas Spirit: the snow's shaders (GLSL 3.30, the game's own version).
//
// Near flakes (kFlakeVertex / kFlakeFragment): four vertices (two triangles) per flake, no vertex buffer. Everything about a flake comes from a hash of its index and shell. Positions are relative to the camera
// (metres, graphics-space axes): clip = c0 + vp3 * rel, where c0 = view_proj * (camera, 1), which keeps full float
// precision however far the camera is from the world origin.
//
// Distant flakes (kFarVertex / kFarFragment): the outer shells as point sprites. Haze (kFullVertex / kHazeFragment):
// one full-screen triangle, a white veil that thickens with snowfall.
//
// Both draw with premultiplied alpha over the game's HDR image (before its tonemap), read the game's logarithmic depth
// for soft edges against geometry, and are lit with the game's own sun, moon, ambient and fog values.
#pragma once

namespace xmas {

#define XMAS_DISTANCE R"(
uniform vec2 log_depth;       // far * C + 1, C (the game's logarithmic depth)
uniform int depth_ray;
uniform vec3 depth_from;      // that corner, from the camera
float depth_value(float depth) { return (pow(log_depth.x, depth) - 1.0) / log_depth.y; }
// Along a line of sight (unit vector) whose share forward is `forward`: the distance to what is seen there.
float distance_along(float depth, vec3 dir, float forward) {
    float d = depth_value(depth);
    if (depth_ray == 0) return d / max(forward, 0.05);
    float along = dot(dir, depth_from);
    return along + sqrt(max(d * d - dot(depth_from, depth_from) + along * along, 0.0));
}
)"
// ... for the flakes, which compare with how far forward they are: that of what is seen at this pixel.
#define XMAS_FORWARD XMAS_DISTANCE R"(
uniform vec2 proj_scale, viewport;
float scene_forward(float depth) {
    float d = depth_value(depth);
    if (depth_ray == 0) return d;
    vec2 side = (gl_FragCoord.xy / viewport * 2.0 - 1.0) / proj_scale;
    return d / sqrt(1.0 + dot(side, side));
}
)"

#define XMAS_COMMON R"(
const float TAU = 6.28318530718;
const float PERIOD = 256.0;          // the clock wraps here: angular speeds are whole multiples of TAU / PERIOD
uvec4 pcg4(uvec4 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.w; v.y += v.z * v.x; v.z += v.x * v.y; v.w += v.y * v.z;
    v ^= v >> 16u;
    v.x += v.y * v.w; v.y += v.z * v.x; v.z += v.x * v.y; v.w += v.y * v.z;
    return v;
}
vec4 rnd(uvec4 v) { return vec4(pcg4(v)) * (1.0 / 4294967296.0); }
float spin(float steps, float t, float phase) { return floor(steps) * (TAU / PERIOD) * t + phase * TAU; }
uniform vec3 light_ambient;   // the game's ambient light
uniform vec3 light_sun;       // sun colour * global intensity
uniform vec3 light_moon;      // moon colour * global intensity
uniform vec3 to_sun;          // unit vector toward the sun (world axes)
uniform vec3 sky_horizon;     // fog colours, horizon .. zenith
uniform vec3 sky_zenith;
uniform float fog_density;
uniform float albedo;         // how white the flakes are
vec3 fog_color(vec3 dir) { return mix(sky_horizon, sky_zenith, dir.y * 0.5 + 0.5); }
// The game's map of what is under a roof, around the camera.
uniform vec4 w0;              // roof map coordinates of the camera
uniform mat4 wm3;             // ... and of a camera-relative offset
uniform sampler2D weather_depth;
uniform int use_weather;
vec3 roof_uvz(vec3 rel) {
    vec4 wc = w0 + wm3 * vec4(rel, 0.0);
    return (wc.xyz / wc.w) * 0.5 + 0.5;
}
// Under a roof (or inside a vehicle) at this camera-relative point. Past the map's edge (it covers less than the
// distant snow reaches) and only when the camera itself is under a roof, the map's border in that direction stands in:
// still under the hangar roof inside a large building, open ground when looking out of a vehicle.
bool roof_covered(vec3 rel) {
    if (use_weather == 0) return false;
    vec3 p = roof_uvz(rel);
    vec2 uv = p.xy;
    if (any(lessThan(uv, vec2(0.004))) || any(greaterThan(uv, vec2(0.996)))) {
        vec3 cam = roof_uvz(vec3(0.0));
        vec2 c = cam.xy;
        if (any(lessThan(c, vec2(0.004))) || any(greaterThan(c, vec2(0.996)))) return false;
        // Only from under a roof (in a building or a vehicle): outdoors, past the map is open sky. (From high up, the
        // border would otherwise put the sea "under" the land at the map's edge.)
        float dc = textureLod(weather_depth, c, 0.0).r;
        if (!(dc < 0.9999 && cam.z < 1.0 && dc < cam.z)) return false;
        vec2 d = uv - c;
        float k = 1.0;
        if (d.x > 0.0) k = min(k, (0.996 - c.x) / d.x);
        if (d.x < 0.0) k = min(k, (0.004 - c.x) / d.x);
        if (d.y > 0.0) k = min(k, (0.996 - c.y) / d.y);
        if (d.y < 0.0) k = min(k, (0.004 - c.y) / d.y);
        uv = c + d * max(k, 0.0);
    }
    // Nothing in the map there (its far value) or the point is outside its depth range (from high up the ground can be
    // below it): open sky, not "under everything".
    float dm = textureLod(weather_depth, uv, 0.0).r;
    if (dm >= 0.9999 || p.z >= 1.0) return false;
    return dm < p.z;
}
// A flake lit with the game's ambient light, sun and moon, plus light scattered forward through the ice when
// looking toward the sun.
vec3 flake_light(vec3 dir) {
    float mu = max(dot(dir, to_sun), 0.0);
    float forward = 1.0 + 1.6 * pow(mu, 6.0) + 2.5 * pow(mu, 40.0);
    return albedo * (light_ambient + light_moon + light_sun * forward);
}
)"

// Lamps near the camera (headlights, floodlights, bulbs), with the game's own falloff. Positions are camera-relative.
#define XMAS_LAMPS R"(
uniform int lamp_count;
uniform vec4 lamp_pos[16];    // position, range
uniform vec4 lamp_color[16];  // colour, 1 = a spot light
uniform mat4 lamp_beam[16];   // spot: camera-relative point -> the beam's clip space
vec3 lamp_at(int i, vec3 rel) {
    float d = length(rel - lamp_pos[i].xyz), range = lamp_pos[i].w;
    if (d >= range) return vec3(0.0);
    if (lamp_color[i].w < 0.5) return lamp_color[i].rgb * 0.16 * (1.0 / max(d, 0.05) - 1.0 / range);
    vec4 clip = lamp_beam[i] * vec4(rel, 1.0);
    if (clip.w <= 0.0) return vec3(0.0);
    float k = d / range;
    k = 1.0 - k * k * k * k;
    float cone = 1.0 - smoothstep(0.55, 1.0, length(clip.xy / clip.w));
    return lamp_color[i].rgb * 100.0 * cone * min(k * k / (d * d + 1.0), 1.0);
}
vec3 lamp_light(vec3 rel) {
    vec3 sum = vec3(0.0);
    for (int i = 0; i < lamp_count; ++i) sum += lamp_at(i, rel);
    return min(sum, vec3(12.0));
}
)"

constexpr const char* kFlakeVertex = "#version 330 core\n" XMAS_COMMON XMAS_LAMPS R"(
uniform vec4 c0;              // view_proj * (camera, 1)
uniform mat4 vp3;             // view_proj with its translation column zeroed (camera-relative points)
uniform vec3 offs[16];        // per motion class: drift minus camera, wrapped into this shell's box
uniform vec3 rel_vel[16];     // per motion class: velocity relative to the camera (m/s)
uniform float box;
uniform vec4 band;            // fade-in from, to; fade-out from, to (metres)
uniform int shell;
uniform float clock;          // seconds, wraps at PERIOD
uniform vec2 proj_scale;      // projection x/y scale
uniform vec2 viewport;        // pixels
uniform float sea_y;          // camera height above the sea
uniform vec2 size_range;      // flake diameter: smallest, largest (metres)
uniform float size_boost;     // the outer near shells draw their flakes larger, so mid-range snow still reads
uniform float flutter;        // sway and spin
uniform float sparkle;        // glints
uniform float streak_time;    // seconds of motion a streak shows (0 = none)
uniform float opacity;
out vec2 uv;                  // quad coordinates in units of the flake's minor radius
out vec4 color;               // radiance (rgb), coverage (a)
out float view_z;
flat out vec4 shape;          // crystal amount, edge softness (uv units), streak half-length (uv units),
                              // shape variant + seed (integer part: which crystal type; fraction: its own seed)

uniform int first;            // flake of vertex 0
const vec2 corners[4] = vec2[4](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, 1));

void cull() {
    gl_Position = vec4(0.0, 0.0, 2.0, 1.0);
    color = vec4(0.0); uv = vec2(0.0); view_z = 0.0; shape = vec4(0.0);
}

void main() {
    uint id = uint(first + (gl_VertexID >> 2));
    uint sh = uint(shell);
    vec4 h1 = rnd(uvec4(id, sh, 0x5eedu, 17u));
    vec4 h2 = rnd(uvec4(id, sh, 0xf1a4u, 91u));
    vec4 h3 = rnd(uvec4(id, sh, 0xc0deu, 33u));
    uint cls = id & 15u;

    // Sway: a slow lissajous loop with a little bob, its own size, speeds and phases.
    float amp = mix(0.03, 0.32, h2.z * h2.z) * flutter;
    vec3 sway = vec3(sin(spin(mix(28.0, 96.0, h2.x), clock, h1.w)),
                     0.3 * sin(spin(mix(40.0, 120.0, h3.x), clock, h3.y)),
                     cos(spin(mix(24.0, 88.0, h2.y), clock, h3.z))) * amp;
    vec3 rel = mod(h1.xyz * box + offs[cls] + sway, box) - 0.5 * box;
    float d = length(rel);

    float weight = smoothstep(band.x, band.y, d) * (1.0 - smoothstep(band.z, band.w, d));
    weight *= smoothstep(0.12, 0.5, d);                       // nothing right at the lens
    weight *= smoothstep(-0.3, 0.15, sea_y + rel.y);           // nothing under the sea
    if (weight < 0.002) { cull(); return; }

    vec4 clip = c0 + vp3 * vec4(rel, 0.0);
    if (clip.w < 0.08) { cull(); return; }

    // Size on screen. Most flakes are small, a few are big clumps.
    float diameter = mix(size_range.x, size_range.y, pow(h2.w, 2.6)) * size_boost;
    float r_px = 0.5 * diameter * proj_scale.y * viewport.y * 0.5 / clip.w;
    float coverage = opacity * weight;
    float r = max(r_px, 0.75);                                 // never smaller than a pixel: fade instead
    coverage *= min(1.0, (r_px * r_px) / (r * r));
    float defocus = clamp((r_px - 12.0) / 36.0, 0.0, 1.0);     // flakes close to the lens go soft
    r *= 1.0 + defocus * 0.6;
    coverage /= 1.0 + defocus * 1.8;

    // Beside the picture (its corners and the longest streak too), or under a roof (see roof_covered).
    vec2 ndc = clip.xy / clip.w;
    if (any(greaterThan(abs(ndc), 1.0 + (r * 1.5 + 26.0) * 2.0 / viewport)) || roof_covered(rel)) { cull(); return; }

    // Spin and tumble: the flake turns in view and its face swings toward and away from the viewer.
    float rot = spin(mix(-36.0, 36.0, h3.w) * flutter, clock, h2.x);
    float face = abs(cos(spin(mix(18.0, 80.0, h3.y), clock, h1.z)));
    float squash = mix(0.38, 1.0, face);

    // Motion streak: where the flake was streak_time ago, relative to the camera.
    vec2 streak = vec2(0.0);
    if (streak_time > 0.0) {
        vec4 prev = c0 + vp3 * vec4(rel - rel_vel[cls] * streak_time, 0.0);
        if (prev.w > 0.08) streak = (ndc - prev.xy / prev.w) * viewport * 0.5;
        float l = length(streak);
        if (l > 24.0) streak *= 24.0 / l;
    }
    float streak_len = length(streak);

    vec2 corner = corners[gl_VertexID & 3];
    vec2 offset_px;
    float half_len = 0.0;
    if (streak_len > r * 2.5) {
        vec2 ax = streak / streak_len;
        vec2 ay = vec2(-ax.y, ax.x);
        half_len = streak_len * 0.5 / r;                       // in minor-radius units
        uv = vec2(corner.x * (half_len + 1.0), corner.y);
        offset_px = ax * (uv.x * r) + ay * (uv.y * r) - streak * 0.5;
        coverage *= 2.0 / (2.0 + 2.0 * half_len);
        squash = 1.0;
    } else {
        vec2 ax = vec2(cos(rot), sin(rot));
        vec2 ay = vec2(-ax.y, ax.x);
        uv = corner;
        offset_px = ax * (corner.x * r) + ay * (corner.y * r * squash);
    }
    clip.xy += offset_px / (viewport * 0.5) * clip.w;
    gl_Position = clip;
    view_z = clip.w;

    // Light. Glints: a short flash when a flat face turns square to the light.
    vec3 dir = rel / max(d, 0.001);
    vec3 c = flake_light(dir);
    float glint = pow(face, 90.0) * step(0.35, h3.x) * sparkle * (1.0 - defocus);
    c += albedo * (light_sun * 14.0 + light_moon * 6.0) * glint;
    if (lamp_count > 0) c += albedo * lamp_light(rel) * (1.0 + 2.0 * glint);
    c = mix(fog_color(dir), c, exp(-d * fog_density));
    color = vec4(c, coverage);

    // Crystals only on the closest shell (the outer shells' flakes are drawn larger than life: they stay soft dots).
    float crystal = smoothstep(4.0, 11.0, r) * (1.0 - defocus) * step(0.25, h3.z) * (half_len > 0.0 ? 0.0 : 1.0) *
                    (size_boost > 1.0 ? 0.0 : 1.0);
    // Crystal types (weights): stellar dendrite 26%, fern 14%, six-point star 14%, sectored plate 12%, hexagonal
    // plate 10%, needle / capped column 10%, cluster of small stars 14%. Clumps use the seed for their lobes.
    vec4 h4 = rnd(uvec4(id, sh, 0xbeefu, 5u));
    float pick = h4.x, variant;
    if (pick < 0.26) variant = 0.0;
    else if (pick < 0.40) variant = 1.0;
    else if (pick < 0.54) variant = 2.0;
    else if (pick < 0.66) variant = 3.0;
    else if (pick < 0.76) variant = 4.0;
    else if (pick < 0.86) variant = 5.0;
    else variant = 6.0;
    shape = vec4(crystal, 1.6 / r + defocus * 0.6, half_len, variant + h4.y * 0.98);
}
)";

constexpr const char* kFlakeFragment = "#version 330 core\n" XMAS_FORWARD R"(
in vec2 uv;
in vec4 color;
in float view_z;
flat in vec4 shape;
out vec4 out_color;
uniform sampler2D scene_depth;

// Snowflake shapes, in quad coordinates (radius 1). Six-fold ones fold the point into the +x arm's upper half (q.x along
// the arm, 0 <= q.y <= q.x * tan 30). Each returns coverage 0..1; aa is the edge width in quad units.
float inside(float edge, float x, float aa) { return 1.0 - smoothstep(edge, edge + aa, x); }
vec2 fold6(vec2 p) {
    const float SECTOR = 1.04719755;
    float a = atan(p.y, p.x);
    float f = mod(a + SECTOR * 0.5, SECTOR) - SECTOR * 0.5;
    return vec2(cos(f), abs(sin(f))) * length(p);
}
float hexr(vec2 q) { return dot(q, vec2(0.8660254, 0.5)) / 0.8660254; } // 1 at a vertex on the arm, hexagon edges between
// A side branch leaving the arm at b, at 60 degrees, of length l and half-width w.
float branch(vec2 q, float b, float l, float w, float aa) {
    vec2 o = q - vec2(b, 0.0);
    float along = dot(o, vec2(0.5, 0.8660254));
    float perp = abs(dot(o, vec2(-0.8660254, 0.5)));
    return inside(w, perp, aa) * smoothstep(-aa, 0.0, along) * inside(l, along, aa);
}
float stellar(vec2 q, float aa) {          // stellar dendrite: arm, two pairs of branches, hexagonal core
    float m = inside(0.045, q.y, aa) * inside(0.9, q.x, aa);
    m = max(m, branch(q, 0.38, 0.31, 0.035, aa));
    m = max(m, branch(q, 0.64, 0.18, 0.035, aa));
    return max(m, inside(0.17, hexr(q), aa));
}
float fern(vec2 q, float aa) {             // fernlike dendrite: thin arm, three pairs of shorter branches, a little tip
    float m = inside(0.032, q.y, aa) * inside(0.95, q.x, aa);
    m = max(m, branch(q, 0.28, 0.30, 0.026, aa));
    m = max(m, branch(q, 0.48, 0.24, 0.026, aa));
    m = max(m, branch(q, 0.68, 0.15, 0.026, aa));
    return max(m, inside(0.12, hexr(q), aa));
}
float star(vec2 q, float aa) {             // simple six-point star: tapered arms
    float w = 0.09 * (1.0 - q.x) + 0.012;
    return max(inside(w, q.y, aa) * inside(0.92, q.x, aa), inside(0.14, hexr(q), aa));
}
float sectored(vec2 q, float aa) {         // sectored plate: faint hexagon, rim, ribs along the arms, little notches
    float h = hexr(q);
    float m = inside(0.72, h, aa) * 0.45;
    m = max(m, inside(0.03, abs(h - 0.7), aa));
    m = max(m, inside(0.03, q.y, aa) * inside(0.72, q.x, aa));
    m = max(m, branch(q, 0.45, 0.16, 0.022, aa) * inside(0.72, h, aa));
    return m;
}
float plate(vec2 q, float aa) {            // hexagonal plate: faint body, rim, an inner ring and a small centre
    float h = hexr(q);
    float m = inside(0.66, h, aa) * 0.4;
    m = max(m, inside(0.035, abs(h - 0.64), aa));
    m = max(m, inside(0.025, abs(h - 0.36), aa) * 0.85);
    return max(m, inside(0.08, h, aa));
}
float needle(vec2 uv, float seed, float aa) { // needle, or a capped column (a small plate on each end)
    vec2 d = vec2(max(abs(uv.x) - 0.78, 0.0), uv.y);
    float m = inside(0.09, length(d), aa);
    if (seed > 0.5) m = max(m, inside(0.26, hexr(fold6(uv - vec2(sign(uv.x) * 0.8, 0.0))), aa));
    return m;
}
float cluster(vec2 uv, float seed, float aa) { // two or three small stars stuck together
    float m = 0.0;
    int n = seed > 0.5 ? 3 : 2;
    for (int i = 0; i < 3; ++i) {
        if (i >= n) break;
        float a = seed * 40.0 + float(i) * 2.2;
        vec2 c = vec2(cos(a), sin(a)) * 0.42;
        m = max(m, stellar(fold6((uv - c) / 0.52), aa / 0.52));
    }
    return m;
}
float crystal_shape(vec2 uv, float variant, float seed, float aa) {
    if (variant < 0.5) return stellar(fold6(uv), aa);
    if (variant < 1.5) return fern(fold6(uv), aa);
    if (variant < 2.5) return star(fold6(uv), aa);
    if (variant < 3.5) return sectored(fold6(uv), aa);
    if (variant < 4.5) return plate(fold6(uv), aa);
    if (variant < 5.5) return needle(uv, seed, aa);
    return cluster(uv, seed, aa);
}
// A soft clump: a few overlapping lobes, its own lumpy outline.
float clump_shape(float r, vec2 uv, float seed, float aa) {
    float m = 1.0 - smoothstep(0.32 - aa * 0.5, 0.82, r);
    for (int i = 0; i < 4; ++i) {
        float a = seed * 50.0 + float(i) * 1.7;
        vec2 c = vec2(cos(a), sin(a)) * (0.14 + 0.1 * fract(seed * 7.3 + float(i) * 0.37));
        m = max(m, (1.0 - smoothstep(0.18 - aa * 0.5, 0.62, length(uv - c))) * 0.9);
    }
    return m;
}

void main() {
    float scene_z = scene_forward(texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r);
    float soft = clamp((scene_z - view_z) / max(0.06, view_z * 0.015), 0.0, 1.0);
    if (soft <= 0.0) discard;

    float aa = shape.y;
    float m;
    if (shape.z > 0.0) {
        // streak: a capsule
        vec2 p = vec2(max(abs(uv.x) - shape.z, 0.0), uv.y);
        float t = abs(uv.x) / (shape.z + 1.0);                               // 0 at the middle, 1 at the ends
        m = (1.0 - smoothstep(0.6 - aa, 1.0, length(p))) * (1.0 - 0.65 * t * t); // soft, fading toward the ends
    } else {
        float r = length(uv);
        float variant = floor(shape.w), seed = fract(shape.w);
        float clump = clump_shape(r, uv, seed, aa);                        // a soft, fluffy clump
        m = clump;
        if (shape.x > 0.0) m = mix(clump, max(crystal_shape(uv, variant, seed, min(aa, 0.12)), clump * 0.25), shape.x);
        m *= 1.0 - smoothstep(0.92, 1.0, r);                                  // never reaches the quad's corners
    }
    float a = color.a * m * soft;
    if (a <= 0.0005) discard;
    out_color = vec4(color.rgb * a, a);
}
)";

constexpr const char* kFullVertex = R"(#version 330 core
out vec2 ndc;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    ndc = p * 2.0 - 1.0;
    gl_Position = vec4(ndc, 0.0, 1.0);
})";

// The haze's part of a full-screen pass. In front of it: XMAS_COMMON, XMAS_DISTANCE. Vertex shader: kSkyVertex, which works out once
// what is the same all over the picture.
#define XMAS_HAZE R"(
flat in float indoor;         // how far the camera is under a roof
uniform float haze_k;         // haze extinction per metre; 0: no haze
uniform float haze_max;

// The veil heavy snow puts over everything past the first few metres: how much of it covers what is seen `scene_dist` away.
float haze_at(vec3 dir, float scene_dist) {
    float hz = haze_max * (1.0 - exp2(-1.4427 * haze_k * max(scene_dist - 12.0, 0.0)));
    if (hz <= 0.0005) return 0.0;
    // The haze is in the outdoor air. Outdoors it covers everything past the first few metres. From under a roof (or
    // in a vehicle) only the stretch of each line of sight that runs under open sky counts: the roof map is sampled at
    // points in the air along the line (never on a surface, which flickers in stripes on walls under a roof edge), with
    // a per-pixel jitter so the steps don't show as bands.
    if (indoor > 0.0) {
        // March the line of sight through the roof map until it reaches open air; from there on it counts as outdoors
        // (a line leaving through a door doesn't go back under a roof). Only samples inside the map count: past its
        // edge nothing is guessed, and a line that hasn't reached open air by then stays indoors (a large building).
        const int STEPS = 12;
        float reach = min(scene_dist, 80.0);
        float step_len = reach / float(STEPS);
        float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
        float first_open = -1.0;
        for (int i = 0; i < STEPS; ++i) {
            float t = (float(i) + jitter) * step_len;
            vec3 p = dir * t;
            vec2 uv = roof_uvz(p).xy;
            if (use_weather == 0 || any(lessThan(uv, vec2(0.004))) || any(greaterThan(uv, vec2(0.996)))) break;
            if (!roof_covered(p)) {
                first_open = max(t - 0.5 * step_len, 0.0);
                break;
            }
        }
        float outdoor = first_open < 0.0 ? 0.0 : max(scene_dist - first_open, 0.0);
        float hz_in = haze_max * (1.0 - exp2(-1.4427 * haze_k * max(outdoor - 4.0, 0.0)));
        hz = mix(hz, hz_in, indoor);
    }
    return hz <= 0.0005 ? 0.0 : hz;
}
vec3 haze_color(vec3 dir) { return mix(fog_color(dir), albedo * (light_ambient + light_moon + light_sun * 0.85), 0.4); }
)"

// A full-screen triangle with the line of sight through each place (not of unit length: it runs straight across the picture).
constexpr const char* kSkyVertex = "#version 330 core\n" XMAS_COMMON R"(
out vec2 ndc;
out vec3 ray;
flat out float indoor;
uniform vec3 rays[3];        // see Frame
uniform float haze_k;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    ndc = p * 2.0 - 1.0;
    gl_Position = vec4(ndc, 0.0, 1.0);
    ray = rays[0] * ndc.x + rays[1] * ndc.y + rays[2];
    // How far the camera is "inside" comes from five points around it, so walking through a doorway blends the two.
    indoor = 0.0;
    if (haze_k > 0.0) {
        indoor += roof_covered(vec3(0.0, 0.3, 0.0)) ? 0.2 : 0.0;
        indoor += roof_covered(vec3(1.5, 0.3, 0.0)) ? 0.2 : 0.0;
        indoor += roof_covered(vec3(-1.5, 0.3, 0.0)) ? 0.2 : 0.0;
        indoor += roof_covered(vec3(0.0, 0.3, 1.5)) ? 0.2 : 0.0;
        indoor += roof_covered(vec3(0.0, 0.3, -1.5)) ? 0.2 : 0.0;
    }
}
)";

// The haze alone (where the air's pass, which draws it too, doesn't run).
constexpr const char* kHazeFragment = "#version 330 core\n" XMAS_COMMON XMAS_DISTANCE XMAS_HAZE R"(
in vec3 ray;
out vec4 out_color;
uniform sampler2D scene_depth;
uniform vec3 row3;           // view depth of a camera-relative point: dot(row3, p)
void main() {
    vec3 dir = normalize(ray);
    float hz = haze_at(dir, distance_along(texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r, dir, dot(row3, dir)));
    if (hz <= 0.0) discard;
    out_color = vec4(haze_color(dir) * hz, hz);
}
)";

// Distant flakes (the outer shells): one point sprite per flake, a soft dot a pixel or two across, lit and fogged like
// the near ones. Cost follows the flake count, not the screen size.
constexpr const char* kFarVertex = "#version 330 core\n" XMAS_COMMON XMAS_LAMPS R"(
uniform vec4 c0;
uniform mat4 vp3;
uniform vec3 offs[16];
uniform float box;
uniform vec4 band;
uniform int shell;
uniform float clock;
uniform vec2 proj_scale;
uniform vec2 viewport;
uniform float sea_y;
uniform float radius;         // flake radius, metres (larger than a real flake: what a distant flurry reads as)
uniform float flutter;
uniform float opacity;
out vec4 color;
out float view_z;
out vec2 sprite;              // drawn radius, sprite size (pixels)

void main() {
    uint id = uint(gl_VertexID), sh = uint(shell);
    vec4 h1 = rnd(uvec4(id, sh, 0x5eedu, 17u));
    vec4 h2 = rnd(uvec4(id, sh, 0xf1a4u, 91u));
    uint cls = id & 15u;
    float amp = mix(0.05, 0.4, h2.z) * flutter;
    vec3 sway = vec3(sin(spin(mix(28.0, 96.0, h2.x), clock, h1.w)), 0.0, cos(spin(mix(24.0, 88.0, h2.y), clock, h2.w))) * amp;
    vec3 rel = mod(h1.xyz * box + offs[cls] + sway, box) - 0.5 * box;
    float d = length(rel);
    float weight = smoothstep(band.x, band.y, d) * (1.0 - smoothstep(band.z, band.w, d)) * smoothstep(-0.3, 0.15, sea_y + rel.y);
    vec4 clip = c0 + vp3 * vec4(rel, 0.0);
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    gl_PointSize = 0.0;
    color = vec4(0.0); view_z = 0.0; sprite = vec2(0.0);
    if (weight < 0.002 || clip.w < 0.08 || any(greaterThan(abs(clip.xy), vec2(clip.w * 1.02)))) return;
    if (roof_covered(rel)) return;
    float r_true = radius * mix(0.6, 1.4, h2.w) * proj_scale.y * viewport.y * 0.5 / clip.w;
    float r = max(r_true, 0.75);
    float coverage = opacity * weight * min(1.0, r_true * r_true / (r * r));
    vec3 dir = rel / d;
    vec3 c = mix(fog_color(dir), flake_light(dir), exp2(-1.4427 * d * fog_density));
    if (lamp_count > 0) c += albedo * lamp_light(rel) * exp2(-1.4427 * d * fog_density);
    gl_Position = clip;
    gl_PointSize = 2.0 * r + 2.0;
    view_z = clip.w;
    color = vec4(c, coverage);
    sprite = vec2(r, 2.0 * r + 2.0);
}
)";

constexpr const char* kFarFragment = "#version 330 core\n" XMAS_FORWARD R"(
in vec4 color;
in float view_z;
in vec2 sprite;
out vec4 out_color;
uniform sampler2D scene_depth;
void main() {
    float scene_z = scene_forward(texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r);
    if (scene_z < view_z) discard;
    float dp = length(gl_PointCoord - 0.5) * sprite.y;
    float a = color.a * (1.0 - smoothstep(sprite.x - 0.5, sprite.x + 0.5, dp));
    if (a <= 0.0005) discard;
    out_color = vec4(color.rgb * a, a);
}
)";

} // namespace xmas
