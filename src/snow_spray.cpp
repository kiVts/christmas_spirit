// Christmas Spirit: snow thrown up, and snow in the tyres (see snow_spray.h).
#include "snow_spray.h"

#include "snow_gl.h"
#include "snow_marks.h"
#include "snow_clods.h"
#include "snow_pile_shaders.h"
#include "snow_shaders.h"

#include <algorithm>
#include <cmath>

namespace xmas {
using namespace gl;

namespace {
constexpr int kGrainTexture = 512;
constexpr float kGrainMetres = 0.55f; // it covers this much, over and over

// Grains of snow strewn over a tile: coverage; which way its surface leans (0.5: at the eye); its rank among all, 0..1.
std::vector<uint8_t> grain_pattern()
{
    constexpr int n = kGrainTexture;
    std::vector<uint8_t> px(size_t(n) * n * 4, 0);
    for (size_t i = 0; i < px.size(); i += 4) px[i + 1] = px[i + 2] = 128, px[i + 3] = 255;
    uint32_t state = 12345;
    auto chance = [&] { state = state * 1664525u + 1013904223u; return float((state >> 8) & 0xffffff) / 16777216.0f; };
    constexpr int kCount = 9000;
    for (int k = 0; k < kCount; ++k) {
        const float rank = float(kCount - k) / kCount;       // (the ones there from the first, low in rank, lie on top)
        const float x = chance() * n, y = chance() * n, big = chance(), size = 1.5f + 3.2f * big * big * big + (chance() < 0.012f ? 5.0f : 0.0f);
        const float turn = chance() * 6.2831853f, lobes = chance() * 6.2831853f, flat = 0.6f + 0.4f * chance(), c = std::cos(turn), s = std::sin(turn);
        const int r = int(size * 1.4f) + 2;
        for (int j = -r; j <= r; ++j)
            for (int i = -r; i <= r; ++i) {
                const float dx = float(int(x) + i) + 0.5f - x, dy = float(int(y) + j) + 0.5f - y, u_ = (dx * c + dy * s) / size, v_ = (-dx * s + dy * c) / (size * flat);
                const float d = std::hypot(u_, v_), a = std::atan2(v_, u_), edge = 1.0f + 0.22f * std::sin(a * 3 + lobes) + 0.13f * std::sin(a * 5 - lobes * 2);
                const float cover = std::clamp((edge - d) * size * 0.9f, 0.0f, 1.0f);
                if (cover <= 0) continue;
                uint8_t* p = &px[(size_t((int(y) + j) & (n - 1)) * n + size_t((int(x) + i) & (n - 1))) * 4];
                if (cover < 0.5f && p[0] > uint8_t(cover * 255)) continue;
                p[0] = uint8_t(cover * 255), p[1] = uint8_t(std::clamp(dx / size, -1.0f, 1.0f) * 127 + 128), p[2] = uint8_t(std::clamp(dy / size, -1.0f, 1.0f) * 127 + 128);
                p[3] = uint8_t(rank * 255);
            }
    }
    return px;
}
GLint u(GLuint p, const char* name) { return uniform_at(p, name); }

// One quad per flake; flake -> event by its number. Dust first, then sheets, chunks and grains, so that what is crisp lies on top.
constexpr const char* kSprayVertex = "#version 330 core\n" XMAS_COMMON XMAS_LAMPS R"(
uniform vec4 c0;
uniform mat4 vp3;
uniform vec2 proj_scale, viewport;
uniform sampler2D events;     // per event: place and age; velocity and strength; across and height over the ground; seed
uniform int part, each;       // 0 powder, 1 clumps, 2 grains, 3 sheets; how many of an event
uniform vec4 look;            // of this part: powder thickness, size, life, rise; clumps: how many (share), size, 0, 0
uniform vec4 fly;             // drag, spread, flatness, how drawn out
uniform vec3 wind;
out vec2 uv;
flat out vec4 color;          // light from everywhere, coverage
flat out vec3 sunlit;         // ... and from the sun
flat out vec4 shape;          // seed, share of its life, angle, softness (metres)
flat out vec4 bunch;          // sheets: half length and width in tiles of the grains' pattern, where in it, how solid a grain is (drawn out: less)
uniform float grain_metres;
out float view_z;
const vec2 corners[6] = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
void main() {
    int event = gl_InstanceID / each, k = gl_InstanceID % each;
    vec4 a = texelFetch(events, ivec2(0, event), 0), v = texelFetch(events, ivec2(1, event), 0), l = texelFetch(events, ivec2(2, event), 0);
    uint seed = uint(texelFetch(events, ivec2(3, event), 0).x);
    vec4 h1 = rnd(uvec4(seed, uint(k), uint(part), 11u)), h2 = rnd(uvec4(seed, uint(k), uint(part), 37u));
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    uv = vec2(0.0); color = vec4(0.0); sunlit = vec3(0.0); shape = vec4(0.0); view_z = 0.0; bunch = vec4(0.0);
    float t = a.w + h1.w * 0.034, speed = length(v.xyz), force = v.w;   // (between this event and the last)
    vec3 p = a.xyz + l.xyz * (h1.x * 2.0 - 1.0), way = v.xyz;
    vec3 side = normalize(vec3(-v.z, 0.0001, v.x));
    way += (side * (h1.y - 0.5) * 2.0 + vec3(0.0, h1.z * 1.2 - 0.1, 0.0)) * speed * fly.y;
    float size, life, cover, over;
    if (part == 0) {
        life = look.z * mix(0.55, 1.25, h2.x);
        if (t >= life) return;
        float s = t / life, k1 = fly.x * mix(0.8, 1.3, h2.y), gone = (1.0 - exp(-k1 * t)) / k1;
        p += way * mix(0.35, 1.0, h2.w) * gone + wind * max(t - gone, 0.0) * 0.8;
        p.y += look.w * t * mix(0.3, 1.0, h2.z);
        size = look.y * mix(0.18, 1.0, 1.0 - exp(-3.2 * s)) * mix(0.6, 1.25, h2.z);
        cover = look.x * force * smoothstep(0.0, 0.05, s) * pow(1.0 - s, 1.6) * 0.42;
        over = p.y + l.w - a.y;                                            // over the ground
        p.y += max(size * fly.z * 0.35 - over, 0.0);
    } else if (part == 3) {
        // A bunch of grains flying together: close at first, further and further apart, until it is on the ground.
        float drag = 0.9, gone = (1.0 - exp(-drag * t)) / drag;
        way *= mix(0.55, 1.15, h2.y);
        p += way * gone + wind * max(t - gone, 0.0) * 0.25;
        p.y -= 9.0 * (t - gone) / drag;
        over = p.y + l.w - a.y;
        float now_ = look.y * mix(0.6, 1.4, h2.z), wide = now_ * (0.45 + 2.6 * t);
        if (over < -wide * 0.4 || t > 1.8) return;
        life = 1.8, size = wide;
        cover = clamp(look.x * force * 1.5 / (1.0 + 26.0 * t * t), 0.0, 1.0);
        if (cover < 0.015) return;
        cover *= smoothstep(-wide * 0.4, wide * 0.25, over);
    } else {
        if (h2.x > look.x * mix(0.35, 1.0, force)) return;
        float drag = part == 1 ? 0.7 : 2.2, gone = (1.0 - exp(-drag * t)) / drag;
        way *= mix(0.45, 1.15, h2.y);
        if (part == 1) way.y += h2.z * 0.5;
        float fall = part == 1 ? 9.0 : 3.0;
        p += way * gone + wind * max(t - gone, 0.0) * (part == 1 ? 0.15 : 0.7);
        p.y -= fall * (t - gone) / drag * 0.95;
        over = p.y + l.w - a.y;
        life = part == 1 ? 1.6 : 1.5;
        if (over < 0.0 || t > life) return;                                // landed
        size = part == 1 ? look.y * mix(0.25, 1.6, h2.w * h2.w * h2.w) : 0.0045 * mix(0.7, 1.5, h2.w);
        cover = part == 1 ? 0.95 : 0.8;
        cover *= 1.0 - smoothstep(0.7, 1.0, t / life);
    }
    vec4 clip = c0 + vp3 * vec4(p, 0.0);
    if (clip.w < 0.15) return;
    float px = size * proj_scale.y * viewport.y * 0.5 / clip.w, least = part == 0 ? 1.0 : 0.8;
    vec3 rush = way * exp(-(part == 3 ? 0.9 : part == 1 ? 0.7 : 2.2) * t) - vec3(0.0, part == 0 ? 0.0 : part == 2 ? 3.0 * min(t, 0.5) : 8.0 * t, 0.0);
    if (part == 3) {
        // The quad lies along the way over the screen; its grains are drawn out by their speed (a hundredth of a second of it).
        vec4 ahead = c0 + vp3 * vec4(p + rush * 0.010, 0.0);
        vec2 streak = (ahead.xy / max(ahead.w, 0.1) - clip.xy / clip.w) * viewport * 0.5;
        float len_ = length(streak);
        vec2 along = len_ > 0.01 ? streak / len_ : vec2(1.0, 0.0), c = corners[gl_VertexID % 6];
        float metre = px / size, tile = grain_metres * metre, longer = 1.0 + min(len_, 14.0) / max(0.008 * metre, 1.5); // (how drawn out a grain is)
        uv = c;
        clip.xy += (along * c.x * (px * 1.2 + len_ * 0.5) + vec2(-along.y, along.x) * c.y * px * 0.85) * 2.0 / viewport * clip.w;
        gl_Position = clip;
        view_z = clip.w;
        float d3 = length(p);
        vec3 dir3 = p / max(d3, 0.01);
        color = vec4(mix(fog_color(dir3), albedo * (light_ambient + light_moon + (lamp_count > 0 ? lamp_light(p) : vec3(0.0))), exp(-d3 * fog_density)), cover);
        sunlit = albedo * light_sun * (0.62 + 0.55 * max(to_sun.y, 0.0) + 0.5 * pow(max(dot(dir3, to_sun), 0.0), 4.0)) * exp(-d3 * fog_density);
        shape = vec4(h2.w, clamp(over / 1.2, 0.0, 1.0), 0.0, 0.03);
        bunch = vec4((px * 1.2 + len_ * 0.5) / (tile * longer), px * 0.85 / tile, fract(h1.w * 97.0), 1.0 / sqrt(longer));
        return;
    }
    if (px < least) cover *= px * px / (least * least), px = least;
    if (part == 0) cover *= smoothstep(0.4 + size * 0.6, 2.0 + size * 2.2, clip.w);                  // (not a white wall in one's face)
    vec2 c = corners[gl_VertexID % 6];
    uv = c;
    float turn = h2.x * 6.2831853 + (h1.y - 0.5) * t * (part == 0 ? 0.9 : 9.0);
    vec2 at = c;
    if (part == 0) {
        at.y *= fly.z;
        if (fly.w > 1.0) {                                                 // streamers: along their way over the screen
            vec4 ahead = c0 + vp3 * vec4(p + way * 0.03 + wind * 0.01, 0.0);
            vec2 along = (ahead.xy / max(ahead.w, 0.1) - clip.xy / clip.w) * viewport;
            float seen = clamp(length(along) / max(length(way * 0.03) * proj_scale.y * viewport.y * 0.8 / clip.w, 0.01), 0.0, 1.0); // (coming at the eye: not at all)
            along = length(along) > 0.01 ? normalize(along) : vec2(1.0, 0.0);
            at = along * c.x * mix(1.0, fly.w, smoothstep(0.0, 0.15, t) * seen * seen) + vec2(-along.y, along.x) * c.y * fly.z;
        }
    }
    clip.xy += at * px * 2.0 / viewport * clip.w;
    gl_Position = clip;
    view_z = clip.w;
    float d = length(p);
    vec3 dir = p / max(d, 0.01), light;
    float mu = max(dot(dir, to_sun), 0.0), high = max(to_sun.y, 0.0);     // (high: the ground is at its brightest, and so is what comes off it)
    if (part == 0) light = albedo * (light_ambient * 0.95 + light_moon + light_sun * (0.10 + 0.25 * high)), sunlit = albedo * light_sun * (0.70 + 0.50 * high + 1.3 * pow(mu, 5.0)) * exp(-d * fog_density);
    else light = albedo * (light_ambient + light_moon), sunlit = albedo * light_sun * exp(-d * fog_density) * (part == 1 ? 1.0 : 0.8 + 5.0 * step(0.90, fract(h1.z * 7.0 + t * 3.0)) * h2.z);
    if (lamp_count > 0) light += albedo * lamp_light(p) * (part == 0 ? 0.75 : 1.0);
    color = vec4(mix(fog_color(dir), light, exp(-d * fog_density)), clamp(cover, 0.0, 1.0));
    shape = vec4(h2.w, t / life, turn, part == 0 ? max(size * 0.5, 0.08) : 0.05);
}
)";

constexpr const char* kSprayFragment = "#version 330 core\n" XMAS_FORWARD R"(
in vec2 uv;
flat in vec4 color, shape;
flat in vec3 sunlit;
flat in vec4 bunch;
in float view_z;
out vec4 out_color;
uniform sampler2D scene_depth, noise_tex, grain_tex;
uniform int part;
uniform vec2 sun_screen;      // where the light comes from, on the screen
uniform vec3 sun_view;        // ... right, up, toward the eye
uniform float coarse;         // pixels of the picture one of these stands for
void main() {
    float r = length(uv);
    if (r >= 1.0) discard;
    float soft = clamp((scene_forward(texelFetch(scene_depth, ivec2(gl_FragCoord.xy * coarse), 0).r) - view_z) / shape.w, 0.0, 1.0);
    if (soft <= 0.0) discard;
    if (part == 3) {
        // Uneven all through: clots and gaps, torn at the rim. Every grain has its place in the pattern and a rank: the fuller the
        // bunch, the more of them are there. Where it is thickest what is too fine to be seen fills the gaps.
        vec2 at = uv * bunch.xy;
        vec4 all_ = texture(noise_tex, uv * vec2(0.10, 0.13) + shape.x * 5.3);
        float n = all_.r * 0.52 + all_.b * 0.48;
        float full = color.a * smoothstep(1.0, 0.20, r) * smoothstep(0.25, 0.70, n) * 1.6;
        if (full <= 0.004) discard;
        vec4 g = texture(grain_tex, at + vec2(bunch.z, bunch.z * 0.37));
        float there = g.r * smoothstep(-0.10, 0.10, min(full, 1.1) - g.a), thick = smoothstep(0.45, 1.25, full);
        float a = max(there * bunch.w, thick * (0.55 + 0.45 * n)) * soft;
        if (a <= 0.01) discard;
        float lit = 0.74 + dot(g.gb * 2.0 - 1.0, sun_screen) * 0.42 * there + (n - 0.5) * 0.7;
        lit *= mix(1.0, 0.72 + 0.38 * clamp(dot(uv, sun_screen) + 0.4, 0.0, 1.0), thick);
        out_color = vec4((color.rgb * mix(1.0, 0.90, thick) + sunlit * clamp(lit, 0.25, 1.25)) * a, a);
        return;
    }
    if (part == 1) {
        // A chunk of packed snow: broken outline, a rough round body lit from the sun's side.
        vec2 round_ = uv / max(r, 0.001);
        float edge = clamp(0.34 + 0.92 * texture(noise_tex, round_ * 0.11 + shape.x * 3.1).r - 0.22 * texture(noise_tex, round_ * 0.33 + shape.x * 7.7).b, 0.38, 0.98);
        float a = color.a * soft * (1.0 - smoothstep(edge - max(fwidth(r) * 1.4, 0.05), edge, r));
        if (a <= 0.01) discard;
        vec2 q = uv / edge;
        vec2 rough = vec2(texture(noise_tex, uv * 0.21 + shape.x * 11.0).r, texture(noise_tex, uv * 0.21 + shape.x * 11.0 + 0.4).r) - 0.5;
        vec3 n = normalize(vec3(q * 0.8 + rough * 3.0, sqrt(max(1.0 - dot(q, q), 0.10))));
        float lit = 0.62 + 0.55 * max(dot(n, sun_view) * 0.75 + 0.25, 0.0);  // (light goes through snow: no black side)
        out_color = vec4((color.rgb * (0.90 + 0.14 * n.y) + sunlit * lit) * a, a);
        return;
    }
    if (part == 2) {
        float a = color.a * soft * (1.0 - smoothstep(0.55, 1.0, r));
        if (a <= 0.004) discard;
        out_color = vec4((color.rgb + sunlit) * a, a);
        return;
    }
    // Powder: billows cut out of the disc by two noises that slide apart as it spreads; each lit as a lump of its own.
    float ca = cos(shape.z), sa = sin(shape.z);
    vec2 q = mat2(ca, sa, -sa, ca) * uv;
    vec2 at = q * 0.17 + vec2(shape.x * 7.31, shape.x * 3.77);
    float slide = shape.y * 0.06;
    float n = texture(noise_tex, at + vec2(slide, 0.0)).r * 0.55 + texture(noise_tex, at * 2.7 - vec2(0.0, slide)).g * 0.30 + texture(noise_tex, at * 7.0).r * 0.15;
    float toward = texture(noise_tex, at + vec2(slide, 0.0) + (mat2(ca, sa, -sa, ca) * sun_screen) * 0.035).r - texture(noise_tex, at + vec2(slide, 0.0)).r;
    float body = 1.0 - r * r, a = smoothstep(mix(0.30, 0.50, shape.y), 0.90, body * 0.62 + n * 0.72) * smoothstep(0.0, 0.35, body);
    a = clamp(a * color.a, 0.0, 1.0) * soft;
    if (a <= 0.003) discard;
    float lit = clamp(0.52 + dot(uv, sun_screen) * 0.40 - toward * 5.0 + (n - 0.5) * 0.5, 0.06, 1.25);
    out_color = vec4((color.rgb * mix(0.80, 1.05, clamp(n * 1.2, 0.0, 1.0)) + sunlit * lit) * a, a);
}
)";

// The powder over the picture, from its quarter: neighbours whose depth is another's (behind an edge) count for little.
constexpr const char* kOverFragment = "#version 330 core\n" XMAS_DISTANCE R"(
out vec4 out_color;
uniform sampler2D powder, scene_depth;
void main() {
    vec2 pos = gl_FragCoord.xy * 0.25 - 0.5, part = fract(pos);
    ivec2 base = ivec2(floor(pos)), last = textureSize(powder, 0) - 1, most = textureSize(scene_depth, 0) - 1;
    float any = 0.0;
    for (int i = 0; i < 4; ++i) any += texelFetch(powder, clamp(base + ivec2(i & 1, i >> 1), ivec2(0), last), 0).a;
    if (any <= 0.004) discard;                                             // (none here: most of the picture)
    float here = depth_value(texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r), total = 0.0;
    vec4 sum = vec4(0.0);
    for (int i = 0; i < 4; ++i) {
        ivec2 o = ivec2(i & 1, i >> 1), c = clamp(base + o, ivec2(0), last);
        vec4 v = texelFetch(powder, c, 0);
        float there = depth_value(texelFetch(scene_depth, min(c * 4 + 2, most), 0).r);
        vec2 b = mix(1.0 - part, part, vec2(o));
        float w = b.x * b.y * (0.002 + exp(-abs(there - here) / (min(here, there) * 0.05 + 0.08)));
        sum += v * w, total += w;
    }
    sum /= max(total, 1e-6);
    if (sum.a <= 0.002) discard;
    out_color = sum;
}
)";

// The heap before a blade: rows across it, each from the blade over the top down to the toe. Its lumps go with it, and roll over.
#define XMAS_HEAP "#version 330 core\n" XMAS_LUMPS XMAS_CORNER R"(
uniform vec4 c0;
uniform mat4 vp3;
uniform sampler2D rows;              // place and height; way out times width, where along the blade
uniform int row_count;
uniform float rolled;
uniform int across;                  // quads from blade to toe
uniform float each;                  // row steps: 1 a row
out vec3 stuff, from_eye, normal;
out float hollow;
vec3 plain;                          // the heap's own way out, without lumps
vec3 place(float row, float s, out float low, out vec3 within) {
    int last = row_count - 1, i = int(floor(row));
    float k = row - float(i);
    ivec2 r0 = ivec2(0, clamp(i, 0, last)), r1 = ivec2(0, clamp(i + 1, 0, last));
    vec4 a = mix(texelFetch(rows, r0, 0), texelFetch(rows, r1, 0), k), o = mix(texelFetch(rows, r0 + ivec2(1, 0), 0), texelFetch(rows, r1 + ivec2(1, 0), 0), k);
    float width = max(length(o.xyz), 0.001), high = max(a.w, 0.001), u = pow(max(s, 0.0), 1.15);
    vec3 way = o.xyz / width;
    vec2 q = vec2(u * width, max(1.0 - pow(u, 1.6), 0.0) * high);  // (a slope down to the toe: Thrower::falls)
    vec3 n = normalize(way * (1.6 * pow(u, 0.6) * high / width) + vec3(0.0, 1.0, 0.0)), p = a.xyz + way * q.x + vec3(0.0, q.y, 0.0);
    float r = length(q), angle = atan(q.x, q.y) - rolled;  // (up the blade, over the top and down its front)
    within = vec3(o.w, r * cos(angle), r * sin(angle));
    low = lump(within), plain = n;
    float big = min(high, width) * 0.30 * smoothstep(0.0, 0.10, high);
    return p + n * low * big - vec3(0.0, 0.05 * smoothstep(0.75, 1.0, s), 0.0);
}
)"
constexpr const char* kPileVertex = XMAS_HEAP R"(
void main() {
    int quad = gl_VertexID / 6, c = gl_VertexID % 6;
    ivec2 k = ivec2(quad % across, quad / across) + ivec2(c == 1 || c == 2 || c == 4 ? 1 : 0, c == 2 || c == 4 || c == 5 ? 1 : 0);
    float s = float(k.x) / float(across), row = float(k.y) * each, unused;
    vec3 none;
    vec3 along = place(row + 0.25, s, unused, none) - place(row - 0.25, s, unused, none), over = place(row, min(s + 0.02, 1.0), unused, none) - place(row, max(s - 0.02, 0.0), unused, none);
    vec3 p = place(row, s, hollow, stuff);
    normal = normalize(cross(over, along));
    if (dot(normal, plain) < 0.0) normal = -normal;
    from_eye = p;
    gl_Position = corner(c0 + vp3 * vec4(p, 0.0), p, vec2(1.0, 0.0));
}
)";
// Clods in it: up the blade with the rest, over the top, down its front, and under again.
constexpr const char* kPileClodVertex = XMAS_HEAP XMAS_CLOD R"(
uniform vec2 clods[128];             // the row it is at, and which it is (by where along the blade)
void main() {
    vec3 of = vec3(clods[gl_InstanceID].y, 7.0, 5.0), n, unused;
    float luck = chance_(of), way = mod(chance_(of.yzx + 3.0) * 6.2831853 + rolled, 6.2831853);
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0), stuff = from_eye = normal = vec3(0.0), hollow = 0.0;
    if (way > 1.5) return;
    int last = row_count - 1, i = clamp(int(clods[gl_InstanceID].x), 0, last);
    float high = max(texelFetch(rows, ivec2(0, i), 0).w, 0.001), width = max(length(texelFetch(rows, ivec2(1, i), 0).xyz), 0.001), s = way / 1.5, none;
    float size = min(0.018 + 0.040 * luck * luck, min(high, width) * 0.22) * smoothstep(0.0, 0.14, s) * (1.0 - smoothstep(0.84, 0.97, s));
    if (size < 0.004) return;
    vec3 p = place(clods[gl_InstanceID].x, s, none, unused), me = clod(of, gl_VertexID, true, turned_(of), n);
    normal = n, stuff = me * size + of * 0.37, hollow = 0.30 + me.y * 0.55;
    from_eye = p + me * size * 1.35 + vec3(0.0, size * 0.15, 0.0);
    gl_Position = corner(c0 + vp3 * vec4(from_eye, 0.0), from_eye, vec2(1.0, 0.0));
}
)";
// The ground before it, darker toward its toe.
constexpr const char* kPileShadeVertex = XMAS_HEAP R"(
out float left;
void main() {
    int quad = gl_VertexID / 6, c = gl_VertexID % 6, last = row_count - 1;
    ivec2 k = ivec2(quad % 4, quad / 4) + ivec2(c == 1 || c == 2 || c == 4 ? 1 : 0, c == 2 || c == 4 || c == 5 ? 1 : 0);
    vec4 a = texelFetch(rows, ivec2(0, min(k.y, last)), 0), o = texelFetch(rows, ivec2(1, min(k.y, last)), 0);
    float width = max(length(o.xyz), 0.001), t = float(k.x) / 4.0;
    from_eye = a.xyz + o.xyz / width * (width * 0.94 + t * (0.12 + a.w * 0.9)) + vec3(0.0, 0.01, 0.0);
    left = 1.0 - 0.40 * (1.0 - t) * (1.0 - t) * min(a.w / 0.25, 1.0);
    stuff = normal = vec3(0.0), hollow = 0.0;
    gl_Position = corner(c0 + vp3 * vec4(from_eye, 0.0), from_eye, vec2(0.997, 0.03)); // (just before the ground)
}
)";
constexpr const char* kPileFragment = XMAS_PILE_IN "void more(inout vec3 n, inout vec3 white) {}\n" XMAS_PILE_OUT;

// A box around each wheel; what is seen in it and belongs to the tyre gets the snow that sticks there, turning with it.
constexpr const char* kTyreVertex = R"(#version 330 core
uniform vec4 c0;
uniform mat4 vp3;
uniform vec4 at[16], axle[16];    // middle, radius; axle, half width
uniform vec4 more[16];            // turned, packed
flat out int which;
void main() {
    which = gl_InstanceID;
    vec3 a = axle[which].xyz, e1 = normalize(abs(a.y) < 0.9 ? cross(a, vec3(0, 1, 0)) : cross(a, vec3(1, 0, 0))), e2 = cross(a, e1);
    const int faces[36] = int[36](0,1,3, 0,3,2, 4,6,7, 4,7,5, 0,4,5, 0,5,1, 2,3,7, 2,7,6, 0,2,6, 0,6,4, 1,5,7, 1,7,3);
    int c = faces[gl_VertexID];
    vec3 k = vec3(c & 1, (c >> 1) & 1, c >> 2) * 2.0 - 1.0;
    float r = at[which].w * 1.15;
    gl_Position = c0 + vp3 * vec4(at[which].xyz + a * k.x * (axle[which].w + 0.06) + e1 * k.y * r + e2 * k.z * r, 0.0);
}
)";
constexpr const char* kTyreFragment = "#version 330 core\n" XMAS_DISTANCE XMAS_MARKS R"(
flat in int which;
out vec4 out_color;
uniform sampler2D scene_depth, surface_normal, noise_tex;
uniform vec3 rays[3];
uniform vec3 row3;
uniform vec2 viewport;
uniform vec4 at[16], axle[16], more[16];
void main() {
    float depth = texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r;
    if (depth >= 0.9999) discard;
    vec2 ndc = gl_FragCoord.xy / viewport * 2.0 - 1.0;
    vec3 dir = normalize(rays[0] * ndc.x + rays[1] * ndc.y + rays[2]), rel = dir * distance_along(depth, dir, dot(row3, dir)) - at[which].xyz;
    vec3 a = axle[which].xyz, e1 = normalize(abs(a.y) < 0.9 ? cross(a, vec3(0, 1, 0)) : cross(a, vec3(1, 0, 0))), e2 = cross(a, e1);
    float along = dot(rel, a), half_width = axle[which].w, R = at[which].w, packed_ = more[which].y;
    vec3 q = rel - a * along;
    float r = length(q);
    if (abs(along) > half_width + 0.03 || r > R * 1.06 || packed_ <= 0.0) discard;
    float turn = atan(dot(q, e2), dot(q, e1)) - more[which].x, round_ = turn * R;
    vec4 nl = texelFetch(surface_normal, ivec2(gl_FragCoord.xy), 0);
    if (!marked_wheel(nl.a)) discard;                                  // (not the ground it stands on, nor blocks it turns into)
    vec3 n = normalize(nl.xyz);
    float face = smoothstep(0.55, 0.85, abs(dot(n, a)));              // the side of the wheel, else its tread
    vec2 tread = vec2(round_, along) * 1.3, side = q.xy * 0.0 + vec2(cos(turn), sin(turn)) * r * 1.25;
    vec2 where = mix(tread, side + float(which) * 0.37, face);
    float n1 = texture(noise_tex, where).r, n2 = texture(noise_tex, where * 4.3 + 0.31).g, uneven = n1 * 0.65 + n2 * 0.35;
    float deep = smoothstep(0.004, 0.030, R - r);                      // between the lugs
    float on_tread = smoothstep(1.02 - packed_ * 0.95, 1.22 - packed_ * 0.80, uneven * 0.55 + deep * 0.75);
    // On the side it sits along the shoulder of the tyre, and in the ring where the rim begins.
    float shoulder = smoothstep(0.74, 0.97, r / R), rim = smoothstep(0.50, 0.58, r / R) * (1.0 - smoothstep(0.60, 0.72, r / R));
    float on_side = smoothstep(1.04 - packed_ * 0.72, 1.30 - packed_ * 0.62, uneven * 0.80 + shoulder * 0.52 + rim * 0.36);
    float cover = mix(on_tread, on_side, face) * 0.96;
    vec3 snow = mix(vec3(0.70, 0.74, 0.80), vec3(0.88, 0.90, 0.93), uneven);
    if (cover <= 0.004) discard;
    out_color = vec4(snow * cover, cover);
}
)";

// Snow on a track's links: a box around each, and what is seen in it and was marked. Caked where the links meet, on the plate between, thin on the
// edges that carry; the same on all of them (LinkPose).
constexpr const char* kLinkVertex = R"(#version 330 core
uniform vec4 c0;
uniform mat4 vp3;
uniform vec4 mid[32], ax[32], ay[32], az[32]; // middle, packed; axis, half as long
flat out int which;
void main() {
    which = gl_InstanceID;
    const int faces[36] = int[36](0,1,3, 0,3,2, 4,6,7, 4,7,5, 0,4,5, 0,5,1, 2,3,7, 2,7,6, 0,2,6, 0,6,4, 1,5,7, 1,7,3);
    int c = faces[gl_VertexID];
    vec3 k = vec3(c & 1, (c >> 1) & 1, c >> 2) * 2.0 - 1.0;
    gl_Position = c0 + vp3 * vec4(mid[which].xyz + ax[which].xyz * k.x * (ax[which].w + 0.01) + ay[which].xyz * k.y * (ay[which].w + 0.01) + az[which].xyz * k.z * (az[which].w + 0.01), 0.0);
}
)";
constexpr const char* kLinkFragment = "#version 330 core\n" XMAS_DISTANCE XMAS_MARKS R"(
flat in int which;
out vec4 out_color;
uniform sampler2D scene_depth, surface_normal, noise_tex;
uniform vec3 rays[3];
uniform vec3 row3;
uniform vec2 viewport;
uniform vec4 mid[32], ax[32], ay[32], az[32];
void main() {
    float depth = texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r;
    if (depth >= 0.9999) discard;
    vec4 nl = texelFetch(surface_normal, ivec2(gl_FragCoord.xy), 0);
    if (!marked_link(nl.a)) discard;
    vec2 ndc = gl_FragCoord.xy / viewport * 2.0 - 1.0;
    vec3 dir = normalize(rays[0] * ndc.x + rays[1] * ndc.y + rays[2]), rel = dir * distance_along(depth, dir, dot(row3, dir)) - mid[which].xyz;
    vec3 half_ = vec3(ax[which].w, ay[which].w, az[which].w), p = vec3(dot(rel, ax[which].xyz), dot(rel, ay[which].xyz), dot(rel, az[which].xyz)), q = p / half_;
    if (any(greaterThan(abs(p), half_ + 0.008))) discard;
    vec3 n = normalize(nl.xyz), side = vec3(dot(n, ax[which].xyz), dot(n, ay[which].xyz), dot(n, az[which].xyz));
    float packed_ = mid[which].w, size = half_.y;
    vec2 where = abs(side.z) > 0.6 ? p.xy : abs(side.x) > 0.6 ? p.zy + 0.37 : p.xz + 0.71;
    float uneven = texture(noise_tex, where * 1.7 + size).r * 0.60 + texture(noise_tex, where * 6.1 + 0.31).g * 0.40;
    float ends = smoothstep(0.45, 0.95, abs(q.x)), rim = smoothstep(0.86, 1.0, abs(q.y));
    float deep = side.z < -0.6 ? 0.50 + 0.50 * ends - 0.35 * rim      // the side it stands on
               : side.z > 0.6 ? 0.42 + 0.45 * smoothstep(0.35, 0.8, abs(q.y)) // inside: the wheels run along its middle
               : 0.55 + 0.35 * ends;                                  // its edges
    deep -= 0.55 * smoothstep(0.05, 0.20, q.z) + 0.22 * smoothstep(0.90, 1.0, max(abs(q.x), abs(q.y))); // (its tooth and its outermost edges are rubbed clean)
    float cover = smoothstep(1.06 - packed_ * 0.70, 1.36 - packed_ * 0.66, uneven * 0.66 + deep * 0.78) * 0.95;
    if (cover <= 0.004) discard;
    out_color = vec4(mix(vec3(0.70, 0.74, 0.80), vec3(0.88, 0.90, 0.93), uneven) * cover, cover);
}
)";
} // namespace

unsigned clods_texture()
{
    static GLuint made = 0;
    if (made) return made;
    const std::vector<float> all = clod_shapes();
    glGenTextures(1, &made);
    glBindTexture(TEXTURE_2D, made);
    glTexImage2D(TEXTURE_2D, 0, RGBA32F, kClodWidth, kClodShapes * 2, 0, RGBA, FLOAT_TYPE, all.data());
    glTexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, NEAREST);
    glTexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, NEAREST);
    return made;
}

bool Spray::init()
{
    if (init_) return ready_;
    init_ = true;
    spray_ = Renderer::link(kSprayVertex, kSprayFragment, "thrown snow", log_);
    tyre_ = Renderer::link(kTyreVertex, kTyreFragment, "snow in the tyres", log_);
    link_ = Renderer::link(kLinkVertex, kLinkFragment, "snow on a tank's tracks", log_);
    over_ = Renderer::link(kFullVertex, kOverFragment, "powder over the picture", log_);
    pile_ = Renderer::link(kPileVertex, kPileFragment, "snow before a blade", log_);
    pile_shade_ = Renderer::link(kPileShadeVertex, XMAS_SHADE_IN "in float left;\nvoid main() { shade(left); }\n", "the shade before a blade", log_);
    pile_clods_ = Renderer::link(kPileClodVertex, kPileFragment, "clods before a blade", log_);
    glGenTextures(1, &rows_);
    glBindTexture(TEXTURE_2D, rows_);
    glTexImage2D(TEXTURE_2D, 0, RGBA32F, 2, kMostRows, 0, RGBA, FLOAT_TYPE, nullptr);
    glTexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, NEAREST);
    glTexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, NEAREST);
    glGenVertexArrays(1, &vao_);
    glGenFramebuffers(1, &small_fb_);
    glGenTextures(1, &events_);
    glBindTexture(TEXTURE_2D, events_);
    glTexImage2D(TEXTURE_2D, 0, RGBA32F, 4, kMostEvents, 0, RGBA, FLOAT_TYPE, nullptr);
    glTexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, NEAREST);
    glTexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, NEAREST);
    glGenTextures(1, &grains_);
    glBindTexture(TEXTURE_2D, grains_);
    glTexImage2D(TEXTURE_2D, 0, RGBA8, kGrainTexture, kGrainTexture, 0, RGBA, UNSIGNED_BYTE, grain_pattern().data());
    glGenerateMipmap(TEXTURE_2D);
    glTexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, LINEAR_MIPMAP_LINEAR);
    glTexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, LINEAR);
    glTexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, REPEAT);
    glTexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, REPEAT);
    glBindTexture(TEXTURE_2D, 0);
    return ready_ = spray_ && tyre_ && link_ && pile_ && pile_clods_ && pile_shade_ && rows_ && over_ && small_fb_ && vao_ && events_;
}

void Spray::draw(unsigned framebuffer, const Frame& f, const Look& look, V3 eye, const std::vector<SprayEvent>& all, const SprayStyle& s, V3 wind, unsigned noise, unsigned depth)
{
    if (all.empty() || !init()) return;
    // Only what can be seen, and only the part of the picture it is in: from where it was thrown along its way, and down to the ground.
    float box[4] = {1, 1, -1, -1};
    std::vector<const SprayEvent*> order;
    for (const SprayEvent& e : all) {
        const double t = std::min(double(e.age) + 0.04, 1.8), far_ = len(e.velocity), r = far_ * t * (1.7 * s.spread + 0.1) + 0.5 * len(e.across) + s.powder_size * 1.3 * std::max(s.stretch, 1.0f) + s.sheet_size * 6 * t + 0.4 + len(wind) * t;
        float mine[4] = {1, 1, -1, -1};
        bool all_of_it = false;
        for (int k = 0; k < 3 && !all_of_it; ++k) {
            V3 at = e.at + e.velocity * (k == 0 ? 0.0 : t * 1.15) - eye;
            if (k == 2) at.y = e.ground - eye.y;
            const double w = f.c0[3] + f.vp3[3] * at.x + f.vp3[7] * at.y + f.vp3[11] * at.z;
            if (w < -r) continue;
            if (w < r + 0.3) { all_of_it = true; break; }
            for (int a = 0; a < 2; ++a) {
                const double at_a = f.c0[a] + f.vp3[a] * at.x + f.vp3[4 + a] * at.y + f.vp3[8 + a] * at.z, wide = r * (f.proj_scale[a] + 1);
                mine[a] = std::min(mine[a], float((at_a - wide) / (w - r))), mine[2 + a] = std::max(mine[2 + a], float((at_a + wide) / (w - r)));
                mine[a] = std::min(mine[a], float((at_a - wide) / (w + r))), mine[2 + a] = std::max(mine[2 + a], float((at_a + wide) / (w + r)));
            }
        }
        if (all_of_it) mine[0] = mine[1] = -1, mine[2] = mine[3] = 1;
        if (mine[0] >= 1 || mine[1] >= 1 || mine[2] <= -1 || mine[3] <= -1 || mine[0] >= mine[2]) continue;
        order.push_back(&e);
        for (int a = 0; a < 2; ++a) box[a] = std::min(box[a], std::max(mine[a], -1.0f)), box[2 + a] = std::max(box[2 + a], std::min(mine[2 + a], 1.0f));
    }
    if (order.empty()) return;
    auto only_there = [&](int w, int h) {
        const int x0 = std::max(int((box[0] * 0.5f + 0.5f) * float(w)) - 2, 0), y0 = std::max(int((box[1] * 0.5f + 0.5f) * float(h)) - 2, 0);
        glScissor(x0, y0, std::min(int((box[2] * 0.5f + 0.5f) * float(w)) + 3, w) - x0, std::min(int((box[3] * 0.5f + 0.5f) * float(h)) + 3, h) - y0);
    };
    // The far ones first: what is thrown nearer covers them.
    std::sort(order.begin(), order.end(), [&](const SprayEvent* a, const SprayEvent* b) { return len(a->at + a->velocity * std::min(a->age, 0.4f) - eye) > len(b->at + b->velocity * std::min(b->age, 0.4f) - eye); });
    if (order.size() > size_t(kMostEvents)) order.erase(order.begin(), order.end() - kMostEvents);
    std::vector<float> px;
    for (const SprayEvent* e : order) {
        const V3 at = e->at - eye;
        const float row[16] = {float(at.x), float(at.y), float(at.z), e->age, float(e->velocity.x), float(e->velocity.y), float(e->velocity.z), e->strength,
                               float(e->across.x), float(e->across.y), float(e->across.z), float(e->at.y - e->ground), float(e->seed & 0xffffff), 0, 0, 0};
        px.insert(px.end(), row, row + 16);
    }
    const int n = int(order.size());
    glActiveTexture(TEXTURE0 + 2);
    glBindTexture(TEXTURE_2D, events_);
    glTexSubImage2D(TEXTURE_2D, 0, 0, 0, 4, n, RGBA, FLOAT_TYPE, px.data());
    glActiveTexture(TEXTURE0 + 4);
    glBindTexture(TEXTURE_2D, grains_);
    glActiveTexture(TEXTURE0 + 1);
    glBindTexture(TEXTURE_2D, noise);
    glActiveTexture(TEXTURE0);
    glBindTexture(TEXTURE_2D, depth);
    glDisable(DEPTH_TEST);
    glDisable(CULL_FACE);
    glEnable(BLEND);
    glBlendEquationSeparate(FUNC_ADD, FUNC_ADD);
    glBlendFuncSeparate(ONE, ONE_MINUS_SRC_ALPHA, ZERO, ONE);
    glBindVertexArray(vao_);
    const GLuint p = spray_;
    glUseProgram(p);
    glUniform3fv(u(p, "light_ambient"), 1, f.ambient);
    glUniform3fv(u(p, "light_sun"), 1, f.sun);
    glUniform3fv(u(p, "light_moon"), 1, f.moon);
    glUniform3fv(u(p, "to_sun"), 1, f.to_sun);
    glUniform3fv(u(p, "sky_horizon"), 1, f.sky_horizon);
    glUniform3fv(u(p, "sky_zenith"), 1, f.sky_zenith);
    glUniform1f(u(p, "fog_density"), f.fog_density);
    glUniform1f(u(p, "albedo"), 0.86f * std::clamp(look.brightness, 0.1f, 2.0f));
    glUniform4fv(u(p, "c0"), 1, f.c0);
    glUniformMatrix4fv(u(p, "vp3"), 1, 0, f.vp3);
    glUniform2fv(u(p, "proj_scale"), 1, f.proj_scale);
    glUniform2f(u(p, "viewport"), float(f.width), float(f.height));
    set_distance(p, f);
    set_lamps(p, f);
    glUniform1i(u(p, "scene_depth"), 0);
    glUniform1i(u(p, "noise_tex"), 1);
    glUniform1i(u(p, "events"), 2);
    glUniform1i(u(p, "grain_tex"), 4);
    glUniform1f(u(p, "grain_metres"), kGrainMetres);
    glUniform3f(u(p, "wind"), float(wind.x), float(wind.y), float(wind.z));
    float sun[2] = {};
    for (int r = 0; r < 2; ++r) sun[r] = (f.vp3[r] * f.to_sun[0] + f.vp3[4 + r] * f.to_sun[1] + f.vp3[8 + r] * f.to_sun[2]) / std::max(f.proj_scale[r], 0.01f);
    const float l = std::max(std::hypot(sun[0], sun[1]), 1e-3f);
    glUniform2f(u(p, "sun_screen"), sun[0] / l, sun[1] / l);
    glUniform3f(u(p, "sun_view"), sun[0], sun[1], -(f.row3[0] * f.to_sun[0] + f.row3[1] * f.to_sun[1] + f.row3[2] * f.to_sun[2]));
    glUniform4f(u(p, "fly"), s.drag, s.spread, s.flat, s.stretch);
    const int each[4] = {kPowder, kClumps, kGrains, kSheet};
    for (int part : {0, 3, 1, 2}) {
        if ((part == 0 ? s.powder : part == 1 ? s.clumps : part == 2 ? s.grains : s.sheet) <= 0) continue;
        glUniform1i(u(p, "part"), part);
        glUniform1i(u(p, "each"), each[part]);
        if (part == 0) glUniform4f(u(p, "look"), s.powder, s.powder_size, s.powder_life, s.rise);
        else if (part == 3) glUniform4f(u(p, "look"), s.sheet, s.sheet_size, 0, 0);
        else glUniform4f(u(p, "look"), part == 1 ? s.clumps : s.grains, s.clump_size, 0, 0);
        glUniform1f(u(p, "coarse"), part == 0 ? 4.0f : 1.0f);
        const int w = part == 0 ? int(f.width + 3) / 4 : int(f.width), h = part == 0 ? int(f.height + 3) / 4 : int(f.height);
        glUniform2f(u(p, "viewport"), float(w), float(h));
        glViewport(0, 0, w, h);
        glEnable(SCISSOR_TEST), only_there(w, h);
        glBindFramebuffer(DRAW_FRAMEBUFFER, framebuffer);
        if (part > 0) {
            glDrawArraysInstanced(TRIANGLES, 0, 6, n * each[part]);
            continue;
        }
        if (!small_ || w != small_w_ || h != small_h_) {
            if (small_) glDeleteTextures(1, &small_);
            glActiveTexture(TEXTURE0 + 3);
            glGenTextures(1, &small_);
            glBindTexture(TEXTURE_2D, small_);
            glTexImage2D(TEXTURE_2D, 0, RGBA16F, w, h, 0, RGBA, FLOAT_TYPE, nullptr);
            glTexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, NEAREST);
            glTexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, NEAREST);
            glBindTexture(TEXTURE_2D, 0);
            small_w_ = w, small_h_ = h;
        }
        const GLfloat none[4] = {0, 0, 0, 0};
        glBindFramebuffer(DRAW_FRAMEBUFFER, small_fb_);
        glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, small_, 0);
        glClearBufferfv(COLOR, 0, none);
        glBlendFuncSeparate(ONE, ONE_MINUS_SRC_ALPHA, ONE, ONE_MINUS_SRC_ALPHA); // (the coverage adds up here)
        glDrawArraysInstanced(TRIANGLES, 0, 6, n * each[part]);
        glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, 0, 0);
        glBindFramebuffer(DRAW_FRAMEBUFFER, framebuffer);
        glViewport(0, 0, int(f.width), int(f.height));
        only_there(int(f.width), int(f.height));
        glBlendFuncSeparate(ONE, ONE_MINUS_SRC_ALPHA, ZERO, ONE);
        glUseProgram(over_);
        glActiveTexture(TEXTURE0 + 3);
        glBindTexture(TEXTURE_2D, small_);
        glUniform1i(u(over_, "powder"), 3);
        glUniform1i(u(over_, "scene_depth"), 0);
        set_distance(over_, f);
        glDrawArrays(TRIANGLES, 0, 3);
        glBindTexture(TEXTURE_2D, 0);
        glUseProgram(p);
    }
    glDisable(SCISSOR_TEST);
    glBindVertexArray(0);
    glUseProgram(0);
}

void Spray::pile(const Frame& f, V3 eye, const std::vector<PileRow>& all, float rolled, unsigned noise)
{
    if (all.size() < 2 || !init()) return;
    const int n = int(std::min<size_t>(all.size(), kMostRows));
    std::vector<float> px;
    for (int i = 0; i < n; ++i) {
        const PileRow& r = all[size_t(i)];
        const V3 at = r.at - eye, out = r.out * std::max(r.width, 0.001f);
        const float row[8] = {float(at.x), float(at.y), float(at.z), r.height, float(out.x), float(out.y), float(out.z), r.along};
        px.insert(px.end(), row, row + 8);
    }
    // Clods, twelve to a metre of the blade, each always at its place along it.
    std::vector<float> clods;
    for (int i = 0; i + 1 < n && clods.size() < 256; ++i) {
        const float from = all[size_t(i)].along, to = all[size_t(i) + 1].along;
        if (!(to > from)) continue;
        for (int k = int(std::ceil(from * 12)); k < to * 12 && clods.size() < 256; ++k) clods.push_back(float(i) + (float(k) / 12 - from) / (to - from)), clods.push_back(float(k + 4096));
    }
    glActiveTexture(TEXTURE0);
    glBindTexture(TEXTURE_2D, rows_);
    glTexSubImage2D(TEXTURE_2D, 0, 0, 0, 2, n, RGBA, FLOAT_TYPE, px.data());
    glActiveTexture(TEXTURE0 + 2);
    glBindTexture(TEXTURE_2D, clods_texture());
    glActiveTexture(TEXTURE0 + 1);
    glBindTexture(TEXTURE_2D, noise);
    auto begin = [&](GLuint p) {
        glUseProgram(p);
        glUniform1i(u(p, "rows"), 0), glUniform1i(u(p, "row_count"), n);
        glUniform1i(u(p, "noise_tex"), 1), glUniform1i(u(p, "clod_shapes"), 2);
        glUniform4fv(u(p, "c0"), 1, f.c0);
        glUniformMatrix4fv(u(p, "vp3"), 1, 0, f.vp3);
        glUniform1f(u(p, "rolled"), rolled);
        set_distance(p, f);
    };
    begin(pile_shade_);
    glEnable(DEPTH_TEST), glDepthFunc(LESS), glDepthMask(0), glDisable(CULL_FACE);
    glEnable(BLEND);
    glBlendEquationSeparate(FUNC_ADD, FUNC_ADD), glBlendFuncSeparate(ZERO, SRC_COLOR, ZERO, ONE);
    glBindVertexArray(vao_);
    glDrawArrays(TRIANGLES, 0, (n - 1) * 4 * 6);
    const GLuint p = pile_;
    begin(p);
    constexpr int kAcross = 40, kSteps = 4;                           // (four rows of corners for each one given)
    glUniform1i(u(p, "across"), kAcross);
    glUniform1f(u(p, "each"), 1.0f / kSteps);
    glEnable(DEPTH_TEST);
    glDepthFunc(LESS);
    glDepthMask(1);
    glEnable(BLEND);                                                  // (written as it is, but the alphas stay: they are the game's, how it lights a place)
    glBlendEquationSeparate(FUNC_ADD, FUNC_ADD);
    glBlendFuncSeparate(ONE, ZERO, ZERO, ONE);
    glDisable(CULL_FACE);
    glBindVertexArray(vao_);
    glDrawArrays(TRIANGLES, 0, (n - 1) * kSteps * kAcross * 6);
    if (!clods.empty()) {
        begin(pile_clods_);
        glUniform2fv(u(pile_clods_, "clods"), GLsizei(clods.size() / 2), clods.data());
        glDrawArraysInstanced(TRIANGLES, 0, 144, GLsizei(clods.size() / 2));
    }
    glDepthMask(0);
    glDisable(DEPTH_TEST);
    glBindVertexArray(0);
    glUseProgram(0);
}

void Spray::wheels(const Frame& f, V3 eye, const std::vector<WheelPose>& all, unsigned noise, unsigned depth, unsigned normal)
{
    if (all.empty() || !init()) return;
    const int n = int(std::min<size_t>(all.size(), 16));
    float at[64], axle[64], more[64] = {};
    for (int i = 0; i < n; ++i) {
        const V3 p = all[size_t(i)].at - eye, a = all[size_t(i)].axle;
        const float row[3][4] = {{float(p.x), float(p.y), float(p.z), all[size_t(i)].radius}, {float(a.x), float(a.y), float(a.z), all[size_t(i)].half_width}, {all[size_t(i)].turned, all[size_t(i)].packed, 0, 0}};
        std::copy_n(row[0], 4, at + i * 4), std::copy_n(row[1], 4, axle + i * 4), std::copy_n(row[2], 4, more + i * 4);
    }
    const GLuint p = tyre_;
    glUseProgram(p);
    const GLuint in[3] = {depth, normal, noise};
    const char* const names[3] = {"scene_depth", "surface_normal", "noise_tex"};
    for (int i = 0; i < 3; ++i) glActiveTexture(TEXTURE0 + i), glBindTexture(TEXTURE_2D, in[i]), glUniform1i(u(p, names[i]), i);
    glUniform4fv(u(p, "c0"), 1, f.c0);
    glUniformMatrix4fv(u(p, "vp3"), 1, 0, f.vp3);
    glUniform3fv(u(p, "rays"), 3, f.rays);
    glUniform3fv(u(p, "row3"), 1, f.row3);
    glUniform2f(u(p, "viewport"), float(f.width), float(f.height));
    set_distance(p, f);
    glUniform4fv(u(p, "at"), n, at), glUniform4fv(u(p, "axle"), n, axle), glUniform4fv(u(p, "more"), n, more);
    glDisable(DEPTH_TEST);
    glEnable(CULL_FACE);                                              // (one side of each box, so nothing is painted twice)
    glEnable(BLEND);
    glBlendEquationSeparate(FUNC_ADD, FUNC_ADD);
    glBlendFuncSeparate(ONE, ONE_MINUS_SRC_ALPHA, ZERO, ONE);
    glBindVertexArray(vao_);
    glDrawArraysInstanced(TRIANGLES, 0, 36, n);
    glDisable(CULL_FACE);
    glBindVertexArray(0);
    glUseProgram(0);
}

void Spray::links(const Frame& f, V3 eye, const std::vector<LinkPose>& all, unsigned noise, unsigned depth, unsigned normal)
{
    if (all.empty() || !init()) return;
    const GLuint p = link_;
    glUseProgram(p);
    const GLuint in[3] = {depth, normal, noise};
    const char* const names[3] = {"scene_depth", "surface_normal", "noise_tex"};
    for (int i = 0; i < 3; ++i) glActiveTexture(TEXTURE0 + i), glBindTexture(TEXTURE_2D, in[i]), glUniform1i(u(p, names[i]), i);
    glUniform4fv(u(p, "c0"), 1, f.c0);
    glUniformMatrix4fv(u(p, "vp3"), 1, 0, f.vp3);
    glUniform3fv(u(p, "rays"), 3, f.rays);
    glUniform3fv(u(p, "row3"), 1, f.row3);
    glUniform2f(u(p, "viewport"), float(f.width), float(f.height));
    set_distance(p, f);
    glDisable(DEPTH_TEST);
    glEnable(CULL_FACE);
    glEnable(BLEND);
    glBlendEquationSeparate(FUNC_ADD, FUNC_ADD);
    glBlendFuncSeparate(ONE, ONE_MINUS_SRC_ALPHA, ZERO, ONE);
    glBindVertexArray(vao_);
    const char* const rows[4] = {"mid", "ax", "ay", "az"};
    for (size_t from = 0; from < std::min(all.size(), kMostLinks); from += 32) {
        const int n = int(std::min<size_t>(std::min(all.size(), kMostLinks) - from, 32));
        float row[4][32 * 4];
        for (int i = 0; i < n; ++i) {
            const LinkPose& l = all[from + size_t(i)];
            const V3 v[4] = {l.middle - eye, l.x, l.y, l.z};
            const float w[4] = {l.packed, l.half[0], l.half[1], l.half[2]};
            for (int k = 0; k < 4; ++k) row[k][i * 4] = float(v[k].x), row[k][i * 4 + 1] = float(v[k].y), row[k][i * 4 + 2] = float(v[k].z), row[k][i * 4 + 3] = w[k];
        }
        for (int k = 0; k < 4; ++k) glUniform4fv(u(p, rows[k]), n, row[k]);
        glDrawArraysInstanced(TRIANGLES, 0, 36, n);
    }
    glDisable(CULL_FACE);
    glBindVertexArray(0);
    glUseProgram(0);
}

} // namespace xmas
