// Christmas Spirit: the snow map (see snow_ground.h).
#include "snow_ground.h"

#include <optional>

#include "snow_gl.h"
#include "snow_render.h"
#include "snow_shaders.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace xmas {
using namespace gl;

namespace {
GLint u(GLuint p, const char* name) { return uniform_at(p, name); }

// A mesh seen straight from above: x and z across the map, height as depth.
constexpr const char* kHeightVertex = R"(#version 330 core
layout(location = 0) in vec3 position;
uniform mat4 world;      // -> metres from the map's centre (x, z) and from the top height (y)
uniform float half_size, range, zero;
out float height;
void main() {
    vec3 p = (world * vec4(position, 1.0)).xyz;
    height = p.y + zero;
    gl_Position = vec4(p.x / half_size, p.z / half_size, -p.y / range * 2.0 - 1.0, 1.0);
})";
constexpr const char* kHeightFragment = R"(#version 330 core
in float height;
out vec4 color;
uniform int rolls, scrapes;
// Kept at their highest: the top, minus the underside, the top of what rolls, minus the underside of what scrapes.
void main() { color = vec4(height, -height, rolls != 0 ? height : -1000.0, scrapes != 0 ? -height + float(scrapes - 1) * 0.13 : -1000.0); } // (scrapes 2: a blade at work, lower than it is: it clears as far up as it takes snow, kBladeCuts)
)";

// A rectangle of the map (0..1), drawn at its place in the tracks' texture, which wraps around at its edges: four copies.
constexpr const char* kPatchVertex = R"(#version 330 core
uniform vec4 rect;       // from, to
uniform vec2 torus;
out vec2 uv;
void main() {
    vec2 c = vec2(gl_VertexID == 1 || gl_VertexID == 2 || gl_VertexID == 4 ? 1.0 : 0.0, gl_VertexID == 2 || gl_VertexID == 4 || gl_VertexID == 5 ? 1.0 : 0.0);
    uv = mix(rect.xy, rect.zw, c);
    vec2 at = uv + torus - vec2(gl_InstanceID & 1, gl_InstanceID >> 1);
    gl_Position = vec4(at * 2.0 - 1.0, 0.0, 1.0);
})";
// ... in squares of 1.12 m, those only where something that moves is low over the ground (in the coarse map of that) or a foot is.
constexpr const char* kPressVertex = R"(#version 330 core
uniform vec4 rect;
uniform vec2 torus;
uniform sampler2D gaps;
uniform int use_movers, feet;
uniform vec4 foot[16];
out vec2 uv;
void main() {
    vec2 c = vec2(gl_VertexID == 1 || gl_VertexID == 2 || gl_VertexID == 4 ? 1.0 : 0.0, gl_VertexID == 2 || gl_VertexID == 4 || gl_VertexID == 5 ? 1.0 : 0.0);
    ivec2 from = ivec2(floor(rect.xy * 64.0)), size = max(ivec2(ceil(rect.zw * 64.0)) - from, ivec2(1));
    int square = gl_InstanceID / 4, copy = gl_InstanceID & 3;
    ivec2 at = from + ivec2(square % size.x, square / size.x);
    uv = clamp((vec2(at) + c) / 64.0, rect.xy, rect.zw);
    vec2 shift = torus - vec2(copy & 1, copy >> 1);
    gl_Position = vec4((uv + shift) * 2.0 - 1.0, 0.0, 1.0);
    vec2 low = vec2(at) / 64.0 + shift;
    bool wanted = false;
    if (square < size.x * size.y && all(lessThan(low, vec2(1.0))) && all(greaterThan(low + 1.0 / 64.0, vec2(0.0)))) {
        for (int i = 0; i < feet && !wanted; ++i) { vec2 d = abs(foot[i].xy - (vec2(at) + 0.5) * 1.12); wanted = max(d.x, d.y) < 1.1; }
        if (use_movers != 0)
            for (int i = 0; i < 64 && !wanted; ++i) wanted = texelFetch(gaps, clamp(at * 4 + ivec2(i & 7, i >> 3) - 2, ivec2(0), ivec2(255)), 0).b < 0.9;
    }
    if (!wanted) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
})";
// Pressed snow: an underside lower than the snow's surface, or the sole of a boot.
constexpr const char* kPressFragment = R"(#version 330 core
in vec2 uv;
layout(location = 0) out vec4 color;
layout(location = 1) out vec4 own;  // the same, into the tracks pressed here (with tracks shared: what is sent)
uniform sampler2D ground, movers;
uniform float ground_top;         // above mover height 0
uniform float sea;                // ... and the sea: no snow on its floor
uniform sampler2D lay;            // full depth of the snow
uniform float lying;
uniform int use_movers, use_scrapers, feet;
uniform sampler2D gaps;           // how far over the ground what rolls and what scrapes is at its lowest, every 28 cm
// The game's wheels hang a little over the ground they drive on, or in it: their lowest point is taken as touching.
float lift_of(vec2 uv) {
    ivec2 c = ivec2(uv * 256.0);
    float low = 9.0;
    for (int z = -2; z <= 2; ++z) for (int x = -2; x <= 2; ++x) low = min(low, texelFetch(gaps, clamp(c + ivec2(x, z), ivec2(0), ivec2(255)), 0).r);
    return low < 0.25 ? max(low, 0.0) : 0.0;
}
// A blade's changes evenly from place to place, and as it comes off the ground: it leaves no steps where it only half touches.
float blade_lift_of(vec2 uv) {
    vec2 t = uv * 256.0 - 0.5, f = fract(t);
    ivec2 c = ivec2(floor(t));
    vec4 low = vec4(9.0);
    for (int z = -2; z <= 3; ++z) for (int x = -2; x <= 3; ++x) {
        float g = texelFetch(gaps, clamp(c + ivec2(x, z), ivec2(0), ivec2(255)), 0).g;
        if (x < 3 && z < 3) low.x = min(low.x, g);
        if (x > -2 && z < 3) low.y = min(low.y, g);
        if (x < 3 && z > -2) low.z = min(low.z, g);
        if (x > -2 && z > -2) low.w = min(low.w, g);
    }
    low = max(low, 0.0) * (1.0 - smoothstep(vec4(0.09), vec4(0.17), low));
    return mix(mix(low.x, low.y, f.x), mix(low.z, low.w, f.x), f.y);
}
uniform vec4 foot[16];            // place in the map (metres from its corner), forward
uniform vec4 shape[16];           // side, apart, width and length over the sole's below
float gone(float gap, float thick) { return gap < -1.5 ? 0.0 : 1.0 - smoothstep(thick * 0.45, thick * 1.05, gap); }
// Under what rolls or just stands the snow is packed; under what slides it is gone.
float press_at(ivec2 c, float thick, vec2 lift) {
    c = clamp(c, ivec2(0), ivec2(2047));
    vec4 m = texelFetch(movers, c, 0);
    vec2 low = -m.ga;
    if (low.x > 900.0) return 0.0;                          // (nothing over it: the ground isn't read)
    float d = texelFetch(ground, c, 0).r;
    if (d >= 1.0) return 0.0;
    float top = ground_top - d * 400.0;
    if (top < sea + 0.15) return 0.0;
    return max(0.6 * gone(low.x - top - (m.b > -900.0 ? lift.x : 0.0), thick), low.y > 900.0 ? 0.0 : gone(low.y - top - lift.y, thick));
}
float chance(vec2 c) { return fract(sin(dot(c, vec2(12.9898, 78.233))) * 43758.5453); }
// Soft lumps, one to a cell.
float lumps(vec2 p) {
    vec2 c = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(chance(c), chance(c + vec2(1.0, 0.0)), f.x), mix(chance(c + vec2(0.0, 1.0)), chance(c + vec2(1.0, 1.0)), f.x), f.y);
}
float ellipse(vec2 p, vec2 at, vec2 r) { return length((p - at) / r) - 1.0; }
void main() {
    float p = 0.0, ridge = 0.0;
    vec2 lift = vec2(0.0);
    vec4 here = use_movers != 0 ? textureLod(movers, uv, 0.0) : vec4(-1000.0);
    if (here.b > -900.0) lift.x = lift_of(uv);
    bool near_one = false;                                  // most of the map is nowhere near anything that slides
    if (use_scrapers != 0)
        for (int i = 0; i < 9 && !near_one; ++i) near_one = textureLod(movers, uv + vec2(i % 3 - 1, i / 3 - 1) * 0.22 / 71.68, 0.0).a > -900.0;
    if (near_one) lift.y = blade_lift_of(uv);
    if (use_movers != 0) {
        vec2 t = uv * 2048.0 - 0.5, f = fract(t);
        ivec2 c = ivec2(floor(t));
        // (with nothing over any of the four the press is none: most of the rectangle)
        bool over = false;
        for (int i = 0; i < 4 && !over; ++i) over = !(texelFetch(movers, c + ivec2(i & 1, i >> 1), 0).g < -900.0); // (as press_at: -g > 900 is nothing)
        ivec2 mid = ivec2(uv * 2048.0);
        bool close = over;
        for (int i = 0; i < 4 && !close; ++i) close = !(texelFetch(movers, clamp(mid + ivec2(i % 2 * 6 - 3, i / 2 * 6 - 3), ivec2(0), ivec2(2047)), 0).g < -900.0);
        float deep = close ? max(textureLod(lay, uv, 0.0).r * 0.3 * lying, 0.025) : 0.0; // even a dusting takes a mark
        if (over) p = mix(mix(press_at(c, deep, lift), press_at(c + ivec2(1, 0), deep, lift), f.x), mix(press_at(c + ivec2(0, 1), deep, lift), press_at(c + ivec2(1, 1), deep, lift), f.x), f.y);
        // What isn't a wheel leaves an even edge: a line, not a flight of stairs. (Looked at closely only where there is one.)
        if (close && here.b < -900.0) {
            float least = p, most = p;
            for (int i = 0; i < 8; ++i) {
                ivec2 o = ivec2(i < 3 ? i : i < 5 ? (i - 3) * 2 : i - 5, i < 3 ? 0 : i < 5 ? 1 : 2) * 3 - 3;
                float v = press_at(mid + o, deep, lift);
                least = min(least, v), most = max(most, v);
            }
            if (most > least + 0.02) {
                vec2 a = fract(uv * 2048.0) - 0.5;
                float all = 0.0, some = 0.0, sum = 0.0;
                for (int i = 0; i < 49; ++i) {
                    ivec2 o = ivec2(i % 7 - 3, i / 7 - 3);
                    vec2 d = vec2(o) - a;
                    float w = exp(-dot(d, d) * 0.18), v = texelFetch(movers, clamp(mid + o, ivec2(0), ivec2(2047)), 0).b > -900.0 ? 0.0 : press_at(mid + o, deep, lift);
                    all += w, sum += w * v, some += v > 0.01 ? w : 0.0;
                }
                // (softer outward only: up to its very edge it is as pressed as there, however thin the blade, and where one
                // step's stretch ends and the next one's begins)
                if (some > 0.0) p = max(p, sum / some * min(some / all * 2.0, 1.0));
            }
        }
    }
    if (near_one && p < 0.7) {
        // Beside something that clears: what it pushes up. (Where it goes next it clears that too.)
        float deep = max(textureLod(lay, uv, 0.0).r * 0.3 * lying, 0.0);
        // Broken up by a pattern fixed to the ground: lumps, no lines along the edge.
        vec2 spot = mat2(0.8, 0.6, -0.6, 0.8) * gl_FragCoord.xy * 2.0; // (in 1.75 cm: the lumps keep their size)
        float h = clamp(lumps(spot / 5.0) * 0.65 + lumps(spot / 2.3 + 37.0) * 0.35, 0.0, 1.0), h2 = lumps(spot / 3.7 + 91.0);
        for (int i = 0; i < 24; ++i) {
            float a = float(i) * 2.3999632 + h * 6.2831853, d = sqrt((float(i) + h2) / 24.0) * 0.30;
            if (press_at(ivec2((uv + vec2(cos(a), sin(a)) * d / 71.68) * 2048.0), max(deep, 0.025), lift) > 0.85) ridge = max(ridge, (1.0 - d / 0.31) * mix(0.55, 1.0, h));
        }
        ridge *= clamp(deep / 0.07, 0.0, 1.0);
    }
    for (int i = 0; i < feet; ++i) {
        vec2 d = uv * 71.68 - foot[i].xy;
        vec2 q = vec2(dot(d, vec2(foot[i].w, -foot[i].z)), dot(d, foot[i].zw));   // right of the foot, along it
        q.x -= shape[i].x * shape[i].y;
        q /= shape[i].zw;                                                     // a boot 11 cm wide and 30 cm long
        float sole = min(ellipse(q, vec2(0.0, 0.045), vec2(0.056, 0.105)), ellipse(q, vec2(-0.006 * shape[i].x, -0.095), vec2(0.042, 0.055)));
        p = max(p, 0.42 * (1.0 - smoothstep(-0.25, 0.12, sole)));             // feet press, they don't clear
    }
    if (max(p, ridge) <= 0.004) discard;
    color = vec4(p, ridge, 0.0, 0.0);
    own = color;
})";
// The sharp tracks into the wide ones, and back where the sharp map comes to a place again.
constexpr const char* kCopyFragment = R"(#version 330 core
in vec2 uv;
out vec4 color;
uniform sampler2D from;
uniform vec4 place;      // of this map's corner in the other, how much of the other this one covers
uniform vec2 from_torus;
uniform float spread;    // between the samples, in the other
void main() {
    vec2 at = place.xy + uv * place.zw;
    if (any(lessThan(at, vec2(0.0))) || any(greaterThan(at, vec2(1.0)))) discard;
    vec2 p = vec2(0.0);
    for (int i = 0; i < 4; ++i) p += 0.25 * textureLod(from, at + from_torus + vec2(i < 2 ? -spread : spread, (i & 1) == 0 ? -spread : spread), 0.0).rg;
    color = vec4(p, 0.0, 0.0);
})";
// --- water and warmth on the ground --------------------------------------------------------------------------------
// A texture over the sharp map (7 cm cells, fixed to the world and wrapping as the tracks): R water, metres deep; G how far
// the snow is melted by it (0: not at all); B wet ground, drying; A warmth: the snow it can still
// melt. Water runs to where it is lower and takes its warmth along; melting uses the warmth up, so it stops by itself.
#define XMAS_WATER R"(
uniform sampler2D ground;    // depth: 0 highest .. 1 nothing
float height_of(ivec2 c) { return -400.0 * texelFetch(ground, clamp(c * 2 + 1, ivec2(0), ivec2(2047)), 0).r; } // under the map's top
)"
constexpr const char* kPourFragment = "#version 330 core\n" XMAS_WATER R"(
in vec2 uv;
out vec4 color;
uniform vec4 spot;           // place in the map (metres), height under the map's top, radius
uniform vec3 what;           // water, warmth, how high above the ground it may be
uniform sampler2D noise;
void main() {
    float over = spot.z - height_of(ivec2(floor(uv * 1024.0)));
    if (over > what.z || over < -0.6) discard;                // on something above this ground, or under this roof
    // (from higher up it reaches less far: as far as it does for someone standing there)
    float d = length(vec3(uv * 71.68 - spot.xy, max(over - 1.0, 0.0))) / spot.w;
    if (d >= 1.0) discard;
    float ragged = 0.55 + 0.9 * textureLod(noise, uv * 48.0 + spot.xy * 0.37, 0.0).r, f = (1.0 - d * d) * (1.0 - d * d) * ragged;
    color = vec4(what.x * f, 0.0, 0.0, what.y * f);
})";
constexpr const char* kRunFragment = "#version 330 core\n" XMAS_WATER R"(
in vec2 uv;
out vec4 color;
uniform sampler2D water, tracks, lay;
uniform ivec2 start;         // the texel of the map's first cell
uniform ivec4 part;          // the cells water is let run in
uniform vec2 torus;
uniform float dt, lying, dry, snowed;
vec4 cell(ivec2 c) { return texelFetch(water, (c + start) & 1023, 0); }
float snow_at(vec2 at) { return textureLod(lay, at, 0.0).r * 0.3 * lying; }
// Snow still lying holds water back a little: it finds the ways already melted.
float bed(ivec2 c) {
    vec2 at = (vec2(c) + 0.5) / 1024.0;
    return height_of(c) + (1.0 - textureLod(tracks, at + torus, 0.0).r) * min(snow_at(at), 0.06) * 0.2;
}
float flow(float high, float low, float w) { return clamp((high - low) * 0.22, 0.0, max(w - 0.0005, 0.0) * 0.22); }
void main() {
    ivec2 c = ivec2(floor(uv * 1024.0));
    vec4 me = cell(c);
    float h = bed(c), w = me.r, warm = me.a;
    if (h < -399.9) { color = vec4(0.0); return; }            // nothing there: over the edge
    float into = 0.0, out_of = 0.0, warm_in = 0.0;
    for (int i = 0; i < 4; ++i) {
        ivec2 n = c + ivec2(i < 2 ? i * 2 - 1 : 0, i < 2 ? 0 : i * 2 - 5);
        if (any(lessThan(n, part.xy)) || any(greaterThanEqual(n, part.zw))) continue;
        vec4 other = cell(n);
        if (w <= 0.0 && other.r <= 0.0) continue;
        float hn = bed(n), gives = flow(hn + other.r, h + w, other.r);
        into += gives, warm_in += gives * other.a / max(other.r, 1e-4);
        out_of += flow(h + w, hn + other.r, w);
    }
    warm = max(warm + warm_in - me.a * min(out_of / max(w, 1e-4), 1.0), 0.0);
    w = max(w + into - out_of, 0.0);
    // Melting: from what the tracks have there now.
    // It keeps its own count: the tracks hold too coarse amounts to add a little to. New snow takes from both alike.
    float from = max(me.g - snowed, 0.0);
    if (from <= 0.0) from = textureLod(tracks, uv + torus, 0.0).r;
    float had = me.g > snowed ? from : 0.0;
    float deep = snow_at(uv), cost = 0.15 + deep * 8.0;
    float melts = min(min(dt * min(warm * 6.0, 0.9 + warm * 0.5), 1.0 - from), warm / cost); // (the hotter the faster)
    melts = max(melts, 0.0);
    warm = max(warm - melts * cost, 0.0) * (1.0 - 0.12 * dt);
    w += melts * deep * 0.10;                                 // what melted is water now (cold)
    w = max(w - dt * (0.0002 + w * 0.15), 0.0);
    color = vec4(min(w, 0.25), melts > 0.0 ? from + melts : had, max(me.b - dry, smoothstep(0.0002, 0.0015, w)), min(warm, 8.0));
})";
// What is melted, into the tracks: gone altogether is 1 in both (nothing that is pushed up gets that high: see bare_at). The
// rim is steep: thinned snow isn't pressed snow, and would look like it.
constexpr const char* kMeltedFragment = R"(#version 330 core
in vec2 uv;
layout(location = 0) out vec4 color;
layout(location = 1) out vec4 own;
uniform sampler2D water, noise;
uniform vec2 torus;
void main() {
    float gone = textureLod(water, uv + torus, 0.0).g;
    gone = clamp(gone + (textureLod(noise, (uv + torus) * 60.0, 0.0).g - 0.5) * 1.6 * gone * (1.0 - gone), 0.0, 1.0);
    gone = smoothstep(0.5, 0.85, gone);
    if (gone <= 0.004) discard;
    color = vec4(gone, smoothstep(0.85, 0.99, gone), 0.0, 0.0);
    own = color;
})";
// Beyond the sharp map: straight into the wide tracks.
constexpr const char* kFarMeltFragment = R"(#version 330 core
in vec2 uv;
out vec4 color;
uniform vec3 spot;           // place in the wide map, radius: in its size
uniform float much;
void main() {
    float d = length(uv - spot.xy) / spot.z;
    if (d >= 1.0) discard;
    color = vec4(much * (1.0 - d * d));
})";
// Shared tracks: a rectangle of a texture's cells over the same cells of a tracks map (the higher value stays: MAX blending),
// at their place in the map's texture (which wraps at its edges: four copies).
constexpr const char* kSharePutVertex = R"(#version 330 core
uniform vec2 origin;  // the texel the rectangle starts at
uniform vec2 extent;  // texels
uniform float size;   // the map's texels a side
flat out vec2 start;
void main() {
    vec2 c = vec2(gl_VertexID == 1 || gl_VertexID == 2 || gl_VertexID == 4 ? 1.0 : 0.0, gl_VertexID == 2 || gl_VertexID == 4 || gl_VertexID == 5 ? 1.0 : 0.0);
    start = origin - vec2(gl_InstanceID & 1, gl_InstanceID >> 1) * size;
    gl_Position = vec4((start + c * extent) / size * 2.0 - 1.0, 0.0, 1.0);
})";
constexpr const char* kSharePutFragment = R"(#version 330 core
out vec4 color;
uniform sampler2D cells;
uniform ivec2 from;   // the cell of `cells` the rectangle starts at
flat in vec2 start;
void main() { color = texelFetch(cells, ivec2(floor(gl_FragCoord.xy - start)) + from, 0); }
)";
constexpr const char* kFlatFragment = R"(#version 330 core
layout(location = 0) out vec4 color;
layout(location = 1) out vec4 own;
uniform float value;
void main() { color = vec4(value); own = color; }
)";
// How the snow lies: deeper where something tall keeps the wind off (most on the side away from the usual wind) and in
// hollows, thin in the open in places; and the share of open sky above. Worked out once for each place, so it never moves.
constexpr const char* kBakeFragment = "#version 330 core\n" XMAS_DEPTH R"(
out vec4 color;
uniform sampler2D ground, old_ground, old_lay, old_tracks;
uniform int have_old;
uniform vec4 old_at;     // this map's corner in the old one, where the old tracks start
uniform float old_top;   // height of the old map's depth 0 over this one's
float at(vec2 uv) { float d = textureLod(ground, clamp(uv, 0.0, 1.0), 0.0).r; return d >= 1.0 ? -1e4 : -d * 400.0; }
void main() {
    vec2 uv = gl_FragCoord.xy / 1024.0;
    float here = at(uv), open = 0.0, shelter = 0.0, around = 0.0;
    if (here < -9e3) { color = vec4(0.2, 1.0, 1.0, 0.0); return; }
    // Everything is measured from the slope the place lies on: uphill is no wall and no roof. Along each axis the slope to
    // both sides, the gentler one counting for more: beside a wall it is the ground's.
    const float E = 0.35;
    vec4 side = vec4(at(uv + vec2(E, 0.0) / 71.68) - here, here - at(uv - vec2(E, 0.0) / 71.68), at(uv + vec2(0.0, E) / 71.68) - here, here - at(uv - vec2(0.0, E) / 71.68)) / E;
    side = clamp(side, -1e3, 1e3);
    vec2 a2 = side.xz, b2 = side.yw, wa = b2 * b2 + 1e-3, wb = a2 * a2 + 1e-3;
    vec2 slope = clamp((a2 * wa + b2 * wb) / (wa + wb), -2.0, 2.0);
    // What stands close by, over the ground here; and over the ground beside it, for the floor just under an eave.
    float tops[32], floor_at = 0.0, eave = 0.0;
    for (int i = 0; i < 32; ++i) {
        float a = float(i) * 2.3999632, d = sqrt((float(i) + 0.5) / 32.0) * 0.7;
        vec2 o = vec2(cos(a), sin(a)) * d;
        float top = at(uv + o / 71.68) - here - dot(slope, o);
        tops[i] = top - d * 0.6;
        if (top > -9e3) floor_at = min(floor_at, top);
    }
    for (int i = 0; i < 32; ++i) {
        open += 1.0 - smoothstep(0.40, 0.65, tops[i]);
        eave += 1.0 - smoothstep(0.40, 0.65, tops[i] - floor_at);
    }
    // Nothing lower beside it: the ground next to an eave goes on under it; a roof away from its edges covers for good.
    if (floor_at > -0.6) eave = open < 31.5 ? open : 0.0;
    for (int i = 0; i < 16; ++i) {
        float a = float(i) * 0.3926991 + 0.2;
        vec2 dir = vec2(cos(a), sin(a));
        float lee = 0.55 + 0.45 * dot(dir, vec2(0.8, 0.6));
        float before = 0.0, gone = 0.0, rise = 0.0;          // rise: what goes up like a wall on the way; a hillside doesn't
        for (int k = 0; k < 6; ++k) {                        // at distances that all differ: no terraces along a wall
            float d = 0.25 + (float(k) + fract(float((i & 7) * 6 + k) * 0.6180340)) * 0.6, h = at(uv + dir * d / 71.68) - here;
            rise += max(h - before - (d - gone) * 1.9, 0.0);
            before = h, gone = d;
            shelter += smoothstep(0.05, 1.5, rise) * lee * (1.1 - d * 0.22) * 0.375;
        }
        float w = 1.0 - smoothstep(0.0, 0.2, rise);          // (opposite ways at the same distance: a slope cancels out)
        around += clamp(before, -6.0, 6.0) * w;
    }
    float deep = depth_in_the_open(uv * 71.68);
    deep += 0.13 * smoothstep(0.0, 4.2, shelter) * (0.6 + deep * 4.0);
    deep += clamp(around / 16.0 * 0.10, -0.04, 0.06);
    // Put down on top of tracks (a vehicle, a crate): those are under it, not on it.
    float put = 0.0;
    vec2 was_at = uv + old_at.xy;
    if (have_old != 0 && all(greaterThan(was_at, vec2(0.0))) && all(lessThan(was_at, vec2(1.0)))) {
        float d = textureLod(old_ground, was_at, 0.0).r, was = old_top - d * 400.0;
        if (d < 1.0) {
            if (abs(here - was) < 0.3) put = step(0.5, textureLod(old_lay, was_at, 0.0).a);
            else if (here > was && textureLod(old_tracks, was_at + old_at.zw, 0.0).r > 0.02) put = 1.0;
        }
    }
    color = vec4(clamp(deep, 0.012, 0.28) / 0.3, open / 32.0, eave / 32.0, put);
})";
// The heights every 28 cm, for the game's threads: the highest of a few places in each square.
constexpr const char* kShrinkFragment = R"(#version 330 core
in vec2 ndc;
out vec4 color;
uniform sampler2D ground;
void main() {
    ivec2 at = ivec2(gl_FragCoord.xy) * 8;
    float d = 1.0;
    for (int y = 1; y < 8; y += 3) for (int x = 1; x < 8; x += 3) d = min(d, texelFetch(ground, at + ivec2(x, y), 0).r);
    color = vec4(d);
})";

constexpr const char* kGapsFragment = R"(#version 330 core
out vec4 color;
uniform sampler2D ground, movers;
uniform float ground_top;         // above mover height 0
void main() {
    ivec2 from = ivec2(gl_FragCoord.xy) * 8;
    vec3 low = vec3(99.0);
    for (int i = 0; i < 32; ++i) {                          // every other place
        ivec2 c = from + ivec2((i & 3) * 2 + (i >> 2 & 1), i >> 2);
        vec4 m = texelFetch(movers, c, 0);
        if (m.g < -900.0) continue;
        float d = texelFetch(ground, c, 0).r, top = ground_top - d * 400.0;
        if (d >= 1.0) continue;
        low.z = min(low.z, -m.g - top);
        if (m.b > -900.0) low.x = min(low.x, -m.g - top);
        if (m.a > -900.0) low.y = min(low.y, -m.a - top);
    }
    color = vec4(low, 0.0);
})";
// The tracks every 28 cm, as much as is cleared on the average.
constexpr const char* kShrinkTracksFragment = R"(#version 330 core
in vec2 ndc;
out vec4 color;
uniform sampler2D tracks;
uniform vec2 torus;
void main() {
    vec2 from = floor(gl_FragCoord.xy) / 256.0 + torus;
    float sum = 0.0;
    for (int i = 0; i < 16; ++i) sum += textureLod(tracks, from + (vec2(i & 3, i >> 2) + 0.5) / 1024.0, 0.0).r;
    color = vec4(sum / 16.0);
})";

GLuint make_texture(int internal_format, int n, GLenum format, GLenum type, int filter, int wrap)
{
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(TEXTURE_2D, t);
    glTexImage2D(TEXTURE_2D, 0, internal_format, n, n, 0, format, type, nullptr);
    glTexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, filter);
    glTexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, filter);
    glTexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, wrap);
    glTexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, wrap);
    return t;
}
} // namespace

uint64_t Movers::key(const MeshDraw& d)
{
    return (uint64_t(d.vertices) << 32 | d.indices) ^ uint64_t(uint32_t(d.first)) * 0x9e3779b97f4a7c15ull ^ uint64_t(uint32_t(d.count)) << 17;
}

bool Movers::is_mover(const MeshDraw& d) const
{
    const auto it = meshes_.find(key(d));
    return (it != meshes_.end() && it->second.mover) || (d.total && told_.count(Name{d.vertices, d.indices, d.total}.key()));
}

// (Both come from the same doubles where nothing moved, to the last bit; less than a tenth of a millimetre in a tick is no movement.)
float Movers::elsewhere(const float* before, const float* now)
{
    float went = 0, turned = 0;
    for (int i = 0; i < 16; ++i) {
        const float off = std::fabs(now[i] - before[i]);
        if (!(off < 1e6f)) return 0; // (not a place)
        (i >= 12 ? went : turned) = std::max(i >= 12 ? went : turned, off);
    }
    return went > 1e-4f ? went : turned > 1e-5f ? 1e-4f : 0;
}

void Movers::told(const Name& mesh, float far_)
{
    if (told_.size() >= 65536) told_.clear();
    Told& t = told_[mesh.key()];
    t.drawn = clock_, t.vertices = mesh.vertices;
    if (far_ > 0.02f) t.far_at = clock_;
}

bool Movers::known(const Name& mesh)
{
    const auto it = told_.find(mesh.key());
    if (it == told_.end()) return false;
    it->second.drawn = clock_;
    return true;
}

namespace {
// How far a turns into b, radians, and about which axis.
double turn_between(const float* a, const float* b, V3& axis)
{
    axis = {};
    const Axes from = axes_of(a), to = axes_of(b); // (a part stretched by hand turns as any does)
    if (!from.flat || from.flat != to.flat || from.first != to.first || from.second != to.second) return 0;
    if (from.flat == 1) {                          // (a line: only where it points is known)
        const V3 n = cross(from.x, to.x);
        if (len(n) > 1e-9) axis = n * (1 / len(n));
        return std::atan2(len(n), dot(from.x, to.x));
    }
    double r[3][3];
    const double p[3][3] = {{from.x.x, from.x.y, from.x.z}, {from.y.x, from.y.y, from.y.z}, {from.z.x, from.z.y, from.z.z}}, q[3][3] = {{to.x.x, to.x.y, to.x.z}, {to.y.x, to.y.y, to.y.z}, {to.z.x, to.z.y, to.z.z}};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r[i][j] = q[0][i] * p[0][j] + q[1][i] * p[1][j] + q[2][i] * p[2][j];
    const V3 v = {r[2][1] - r[1][2], r[0][2] - r[2][0], r[1][0] - r[0][1]};
    const double s = len(v);
    if (s > 1e-9) axis = v * (1 / s);
    return std::atan2(s * 0.5, (r[0][0] + r[1][1] + r[2][2] - 1) * 0.5);
}
} // namespace

// Where things are is only known to some millimetres: the offset between the game's two spaces is a float, kilometres long.
// So nothing counts as moving for less than kJitter from one frame to the next or kDrift from where it first was.
bool Movers::sort(const std::vector<MeshDraw>& draws, V3 offset, double dt, std::vector<char>& mover, std::vector<Way>* ways)
{
    static constexpr double kJitter = 0.009, kDrift = 0.016, kTurn = 0.012, kNear = 4;
    if (ways) ways->assign(draws.size(), {});
    ++frame_, clock_ += dt, since_ = 0;
    mover.assign(draws.size(), stands);
    pose_of_.assign(draws.size(), -1);
    std::vector<Mesh*> mesh(draws.size());
    auto& seen = seen_;
    seen.clear();
    bool grew = false;
    for (size_t i = 0; i < draws.size(); ++i) {
        Mesh& m = *(mesh[i] = &meshes_[key(draws[i])]);
        m.vertices = draws[i].vertices;
        if (draws[i].total && believes() && (!m.mover || m.by_word))
            if (const auto word = told_.find(Name{draws[i].vertices, draws[i].indices, draws[i].total}.key()); word != told_.end()) {
                if (!m.mover) grew = true, ++movers_, moving_.insert(m.vertices), m.mover = m.by_word = true, m.stood = 0;
                m.said_far = word->second.far_at + 0.2 > clock_;
            }
        if (m.frame != frame_) {
            if (m.frame + 1 == frame_) m.before.swap(m.now);
            else m.before.clear(), m.came = frame_, m.link = false; // (another mesh may have its name now)
            if (m.before.empty()) m.first.clear();
            m.now.clear();
            m.frame = frame_, m.seen = clock_, m.count = 0;
            m.stepped = m.drifted = m.watched = false;
            m.way = {}, m.turned = {}, m.whirled = 0;
            seen.push_back(&m);
        }
        ++m.count;
    }
    size_t still = 0;
    for (size_t i = 0; i < draws.size(); ++i) {
        const MeshDraw& d = draws[i];
        Mesh& m = *mesh[i];
        Pose p;
        for (int k = 0; k < 3; ++k) p.at[k] = double(d.world[12 + k]) - (k == 0 ? offset.x : k == 1 ? offset.y : offset.z);
        for (int c = 0; c < 3; ++c)
            for (int r = 0; r < 3; ++r) p.turn[c * 3 + r] = d.world[c * 4 + r];
        // (looked for where it should have come from, each as fast as it was itself: the same parts side by side on a ship under way aren't
        // each other)
        auto nearest = [&](const std::vector<Pose>& of, double& best, bool goes = false, bool any = true) {
            // (they are drawn in the same order from frame to frame, mostly: the one that was in its place then is looked at first, and is it if
            // it is where it should be)
            const Pose* found = nullptr;
            best = kNear;
            const ptrdiff_t n = ptrdiff_t(of.size()), guess = std::min(ptrdiff_t(m.now.size()), n - 1);
            for (ptrdiff_t k = 0; k < 2 * n && best > 0.002; ++k) {       // (then those beside it, farther and farther)
                const ptrdiff_t at = guess + (k & 1 ? (k + 1) / 2 : -k / 2);
                if (at < 0 || at >= n) continue;
                const Pose& q = of[size_t(at)];
                if (!any && q.taken) continue;
                const V3 went = goes ? q.speed * dt : V3{};
                const double dist = std::max({std::fabs(p.at[0] - went.x - q.at[0]), std::fabs(p.at[1] - went.y - q.at[1]), std::fabs(p.at[2] - went.z - q.at[2])});
                if (dist < best) best = dist, found = &q;
            }
            return found;
        };
        auto turned = [&](const Pose& q) {
            double turn = 0;
            for (int k = 0; k < 9; ++k) turn = std::max(turn, double(std::fabs(p.turn[k] - q.turn[k])));
            return turn;
        };
        double step = 0, drift = 0;
        const Pose* last = m.now.size() < kInstances ? nearest(m.before, step, m.mover) : nullptr; // (more of one mesh than that aren't told apart)
        bool another = false;                         // (one more of them than there were)
        if (last && last->taken) {
            double as_well = 0;
            const Pose* free = m.mover ? nearest(m.before, as_well, true, false) : nullptr;
            if (free && as_well < step + 0.15) last = free, step = as_well;
            else another = true;
        }
        // One more of them than a frame ago, at a new place: it has come into sight, not moved.
        if (last && step > 0.05 && m.count > m.before.size()) last = nullptr;
        // The blades of a rotor are all in one place: which of them this was a moment ago is told by how fast it went round.
        if (last && m.before.size() > 1 && turned(*last) > 1e-4) {
            const Pose* const first = last;
            double least = 1e9;
            for (const Pose& q : m.before) {
                if (q.taken && !another) continue;
                if (std::max({std::fabs(q.at[0] - first->at[0]), std::fabs(q.at[1] - first->at[1]), std::fabs(q.at[2] - first->at[2])}) > 0.02) continue;
                V3 axis;
                const double turn = turn_between(q.turn, p.turn, axis), off = len(axis * turn - V3{0, q.whirl * dt, 0});
                if (off < least - 1e-6) least = off, last = &q;
            }
        }
        if (last) {
            step = 0;
            for (int k = 0; k < 3; ++k) step = std::max(step, std::fabs(p.at[k] - last->at[k]));
        }
        if (!last) {
            if (m.first.size() < kInstances) m.first.push_back(p);
            p.part = ++parts_, p.speed = m.speed, p.drags = m.drags;
        } else {
            const V3 way = {p.at[0] - last->at[0], p.at[1] - last->at[1], p.at[2] - last->at[2]};
            p.whirl = last->whirl, p.speed = last->speed, p.way = way, p.dragged = last->dragged, p.tilted = last->tilted, p.drags = last->drags;
            if (another) p.part = ++parts_;
            else p.part = last->part, p.glides = last->glides, p.works = last->works, p.thin = last->thin, last->taken = true;
            if (ways) (*ways)[i].moved = way;
            const bool stepped = step > kJitter || turned(*last) > kTurn;
            still += !stepped;
            m.stepped = m.stepped || stepped;
            if (!m.mover && m.count <= kInstances) {
                m.watched = true;
                const Pose* first = nearest(m.first, drift);
                m.drifted = m.drifted || !first || drift > kDrift || turned(*first) > kTurn;
            }
            m.way = m.way + way * (1.0 / m.count);
            if (dt > 1e-4) {
                // What turns about a level axis as it goes rolls: a wheel of at most 4 m.
                V3 axis;
                const double turn = turn_between(last->turn, p.turn, axis);
                if (ways) (*ways)[i].turned = axis * turn;
                const double round = std::fabs(axis.y) > 0.7 ? (axis.y > 0 ? turn : -turn) / dt : 0;
                p.whirl = last->whirl + (round - last->whirl) * (1 - std::exp(-dt / 0.08));
                if (std::fabs(axis.y) > 0.7) m.whirled += (axis.y > 0 ? turn : -turn) / double(m.count); // (a rotor; a vehicle that turns, slowly)
                if (std::fabs(axis.y) < 0.5) p.tilted = p.tilted + axis * turn; // (however slowly)
                if (std::fabs(axis.y) < 0.5 && turn > std::max(step - 0.004, 0.0) * 0.24 && turn > 0.12 * dt) m.turned = m.turned + axis * (turn / m.count);
            }
        }
        if (m.now.size() < kInstances) pose_of_[i] = int(m.now.size()), m.now.push_back(p);
    }
    // All of a sudden nothing stands still: the renderer shifting its origin, not an earthquake. (Out at sea all there is may
    // be one ship under way: there nothing stood still before either.)
    if (still) stood_ = frame_;
    const bool shifted = !still && stood_ && stood_ + 10 >= frame_;
    shifts_ += shifted;
    // If nothing at all is where it first was, and stays so, that is what it is too.
    size_t watched = 0, drifted = 0;
    for (const Mesh* m : seen) watched += m->watched, drifted += m->watched && m->drifted;
    const bool astray = drifted >= 4 && drifted == watched && still;
    astray_ = astray ? astray_ + 1 : 0;
    const bool all_drifted = astray_ == 2;
    for (Mesh* m : seen) {
        // Said to move, and then never seen anywhere else for a long time: whatever the game says there, it isn't that.
        if (m->by_word && !shifted && !astray) {
            if (len(m->way) > 2e-3) m->by_word = false;
            else if (std::exchange(m->said_far, false) && ++m->stood > 600) m->by_word = false, ++astray_told_;
        }
        if (all_drifted && !m->mover) m->first = m->now, m->moves = 0;
        else if (!shifted && !astray && !m->mover) {
            m->moves = m->stepped || m->drifted ? m->moves + 1 : std::max(m->moves - 1, 0);
            if (m->moves >= 3) {
                m->mover = grew = true;
                ++movers_;
                moving_.insert(m->vertices);
            }
        }
        if (shifted) continue;
        const double soon = 1 - std::exp(-dt / 0.08);
        if (dt > 1e-4) m->speed = m->speed + (m->way * (1 / dt) - m->speed) * soon;
        if (dt > 1e-4) m->spin = m->spin + (m->turned * (1 / dt) - m->spin) * soon;
        if (dt > 1e-4) m->whirl += (m->whirled / dt - m->whirl) * soon;
        const double speed = len(m->speed);
        m->rolling = len(m->spin) > std::max(0.1, speed * 0.2);
        // Over half a turn one way, however long it takes: no arm or shovel goes that far, and back again takes it off.
        m->rolled = m->rolled + m->turned;
        const bool wheel = m->roller;
        if (m->mover && len(m->rolled) > 3.3) m->roller = true;
        // Ten metres without turning: no wheel after all.
        m->slid = m->rolling || !m->roller ? 0 : m->slid + (speed > 0.3 ? speed * dt : 0);
        if (m->slid > 10) m->roller = false, m->rolled = {}, m->slid = 0;
        // What scrapes has gone a little way along the ground without turning. What drops on its wheels, or sets off on them, hasn't.
        const bool dragged = m->drags;
        m->dragged = 0;
        for (Pose& p : m->now) {
            if (dt > 1e-4) p.speed = p.speed + (p.way * (1 / dt) - p.speed) * soon;
            const double along = std::hypot(p.speed.x, p.speed.z);
            if (!m->mover || m->roller || len(p.tilted) > 0.15) p.dragged = 0, p.tilted = {};
            else if (!m->rolling && along > 0.08) p.dragged += along * dt;
            p.drags = !m->roller && (p.drags || p.dragged > 1.5);
            m->dragged = std::max(m->dragged, p.dragged), m->drags = m->drags || p.drags;
        }
        m->drags = m->drags && !m->roller;
        if ((m->roller != wheel || m->drags != dragged) && changes_.size() < 1000) {
            const double* at = m->now.empty() ? nullptr : m->now[0].at;
            changes_.push_back({m->vertices, m->count, at ? V3{at[0], at[1], at[2]} : V3{}, speed, len(m->spin), len(m->rolled), m->dragged, m->roller ? "a wheel" : m->drags ? "scrapes" : wheel ? "no wheel" : "doesn't scrape"});
        }
    }
    for (size_t i = 0; i < draws.size(); ++i) {
        const Mesh& m = *mesh[i];
        mover[i] = m.roller || (m.link && m.mover) ? rolls : m.mover ? moves : stands;
        if (!ways) continue;
        Way& w = (*ways)[i];
        if (shifted || !m.mover) w = {};
        const Pose* p = pose_of_[i] >= 0 ? &m.now[size_t(pose_of_[i])] : nullptr; // (none: one of hundreds)
        const V3 speed = p ? p->speed : m.speed;
        const bool slides = m.mover && !m.roller && !m.link && !m.rolling && (p ? p->drags : m.drags);
        w.glides = slides && p && p->glides, w.scrapes = slides && !w.glides && std::hypot(speed.x, speed.z) > 0.08, w.works = w.scrapes && p && p->works, w.thin = w.works && p->thin;
    }
    if (frame_ % 900 == 0) {
        moving_.clear();
        std::erase_if(told_, [&](const auto& t) { return t.second.drawn + 1000 < clock_; });
        if (believes())
            for (const auto& t : told_) moving_.insert(t.second.vertices);
        else
            told_.clear();
        for (auto it = meshes_.begin(); it != meshes_.end();) {
            // (a vehicle left behind is still one later on)
            if (it->second.frame + 600 < frame_ && (!it->second.mover || it->second.seen + 1000 < clock_)) {
                movers_ -= it->second.mover;
                it = meshes_.erase(it);
            } else {
                if (it->second.mover) moving_.insert(it->second.vertices);
                ++it;
            }
        }
    }
    return grew;
}

void GroundMap::fail(const char* why)
{
    if (off_) return;
    off_ = true;
    char text[200];
    snprintf(text, sizeof text, "snow: %s: no tracks and no settled snow", why);
    log_(text);
}

bool GroundMap::init()
{
    if (init_) return !off_;
    init_ = true;
    GLint bound = 0, vao = 0, buffer = 0, pack = 0;
    glGetIntegerv(TEXTURE_BINDING_2D, &bound);
    glGetIntegerv(VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(ARRAY_BUFFER_BINDING, &buffer);
    glGetIntegerv(PIXEL_PACK_BUFFER_BINDING, &pack);
    clear_ = Renderer::link(kFullVertex, kFlatFragment, "track tiles", log_);
    heights_ = Renderer::link(kHeightVertex, kHeightFragment, "ground height", log_);
    press_ = Renderer::link(kPressVertex, kPressFragment, "snow track", log_);
    fill_ = Renderer::link(kPatchVertex, kFlatFragment, "snow refill", log_);
    widen_ = Renderer::link(kPatchVertex, kCopyFragment, "wide snow track", log_);
    bake_ = Renderer::link(kFullVertex, kBakeFragment, "snow depth", log_);
    shrink_ = Renderer::link(kFullVertex, kShrinkFragment, "ground readback", log_);
    glGenVertexArrays(1, &vao_);
    glGenVertexArrays(1, &empty_vao_);
    glGenFramebuffers(1, &fb_);
    gaps_ = Renderer::link(kFullVertex, kGapsFragment, "wheel height", log_);
    shrink_tracks_ = Renderer::link(kFullVertex, kShrinkTracksFragment, "track readback", log_);
    share_put_ = Renderer::link(kSharePutVertex, kSharePutFragment, "shared tracks", log_);
    pour_ = Renderer::link(kPatchVertex, kPourFragment, "water on the snow", log_);
    run_ = Renderer::link(kPatchVertex, kRunFragment, "running water", log_);
    melted_ = Renderer::link(kPatchVertex, kMeltedFragment, "melted snow", log_);
    far_melt_ = Renderer::link(kPatchVertex, kFarMeltFragment, "melted snow far away", log_);
    glGenBuffers(1, &pack_gaps_);
    glBindBuffer(PIXEL_PACK_BUFFER, pack_gaps_);
    glBufferData(PIXEL_PACK_BUFFER, kSmall * kSmall * 16, nullptr, STREAM_READ);
    glGenBuffers(1, &pack_tracks_);
    glBindBuffer(PIXEL_PACK_BUFFER, pack_tracks_);
    glBufferData(PIXEL_PACK_BUFFER, kSmall * kSmall, nullptr, STREAM_READ);
    glGenBuffers(1, &pack_);
    glBindBuffer(PIXEL_PACK_BUFFER, pack_);
    glBufferData(PIXEL_PACK_BUFFER, kSmall * kSmall * 4, nullptr, STREAM_READ);
    glBindBuffer(PIXEL_PACK_BUFFER, pack);
    ground_ = make_texture(DEPTH_COMPONENT32F, kCells, DEPTH_COMPONENT, FLOAT_TYPE, NEAREST, CLAMP_TO_EDGE);
    next_ground_ = make_texture(DEPTH_COMPONENT32F, kCells, DEPTH_COMPONENT, FLOAT_TYPE, NEAREST, CLAMP_TO_EDGE);
    // (in half as many bits a height a few metres from the camera's is told in steps of 8 mm: on a slope they made a pattern of dots along what slid there)
    movers_tex_ = make_texture(RGBA32F, kCells, RGBA, FLOAT_TYPE, NEAREST, CLAMP_TO_EDGE);
    far_ = make_texture(DEPTH_COMPONENT32F, kFarCells, DEPTH_COMPONENT, FLOAT_TYPE, NEAREST, CLAMP_TO_EDGE);
    next_far_ = make_texture(DEPTH_COMPONENT32F, kFarCells, DEPTH_COMPONENT, FLOAT_TYPE, NEAREST, CLAMP_TO_EDGE);
    tracks_ = make_texture(RG8, kSharpCells, RG, UNSIGNED_BYTE, LINEAR, REPEAT);
    wide_tracks_ = make_texture(R8, kTrackCells, RED, UNSIGNED_BYTE, LINEAR, REPEAT);
    distant_ = make_texture(R8, kDistantCells, RED, UNSIGNED_BYTE, LINEAR, REPEAT); // (without it: as far as the wide ones go)
    distant_part_ = make_texture(R8, kDistantTile, RED, UNSIGNED_BYTE, NEAREST, CLAMP_TO_EDGE);
    lay_ = make_texture(RGBA16, kLayCells, RGBA, UNSIGNED_SHORT, LINEAR, CLAMP_TO_EDGE);
    next_lay_ = make_texture(RGBA16, kLayCells, RGBA, UNSIGNED_SHORT, LINEAR, CLAMP_TO_EDGE);
    small_gaps_ = make_texture(RGBA32F, kSmall, RGBA, FLOAT_TYPE, NEAREST, CLAMP_TO_EDGE);
    small_tracks_ = make_texture(R8, kSmall, RED, UNSIGNED_BYTE, NEAREST, CLAMP_TO_EDGE);
    small_ = make_texture(R32F, kSmall, RED, FLOAT_TYPE, NEAREST, CLAMP_TO_EDGE);
    share_tile_ = make_texture(RG8, share::kTile, RG, UNSIGNED_BYTE, NEAREST, CLAMP_TO_EDGE);
    share_wide_ = make_texture(R8, kShareWide, RED, UNSIGNED_BYTE, NEAREST, CLAMP_TO_EDGE);
    glBindTexture(TEXTURE_2D, bound);
    glBindVertexArray(vao);
    glBindBuffer(ARRAY_BUFFER, buffer);
    if (!gaps_ || !small_gaps_ || !shrink_tracks_ || !share_put_ || !share_tile_ || !share_wide_ || !small_tracks_ || !clear_ || !next_ground_ || !next_lay_ || !next_far_ || !heights_ || !press_ || !fill_ || !shrink_ || !bake_ || !lay_ || !far_ || !widen_ || !wide_tracks_ || !vao_ || !fb_ || !ground_ || !movers_tex_ || !tracks_ || !small_)
        fail("the snow map couldn't start");
    return !off_;
}

void GroundMap::draw_meshes(const std::vector<MeshDraw>& draws, bool movers, V3 offset, long long cx, long long cz, double top, double range,
                            double half_size, bool sweep)
{
    const GLuint p = heights_;
    glUseProgram(p);
    glUniform1f(u(p, "half_size"), float(half_size));
    glUniform1f(u(p, "range"), float(range));
    glUniform1f(u(p, "zero"), float(top - movers_base_));
    const GLint world = u(p, "world"), rolls = u(p, "rolls"), scrapes = u(p, "scrapes");
    int extra = 800; // draws at most for what is fast
    const bool sorted = &draws == sorted_;
    int rolling = -1, scraping = -1;
    glBindVertexArray(vao_);
    glEnableVertexAttribArray(0);
    // graphics space -> metres from the map's centre and its top height, worked out in double: small numbers for the GPU
    const V3 origin = V3{double(cx) * kCell, top, double(cz) * kCell} + offset;
    unsigned vertices = 0, indices = 0;
    for (size_t i = 0; i < draws.size(); ++i) {
        const MeshDraw& d = draws[i];
        const char kind = sorted ? mover_[i] : movers_.is_mover(d) ? Movers::moves : Movers::stands;
        if ((kind != Movers::stands) != movers || d.count <= 0 || !d.vertices || !d.indices) continue;
        if (!sorted && far_drawing_ >= 0 && part_of(d) != far_drawing_) continue;
        float m[16];
        std::memcpy(m, d.world, sizeof m);
        m[12] = float(double(d.world[12]) - origin.x);
        m[13] = float(double(d.world[13]) - origin.y);
        m[14] = float(double(d.world[14]) - origin.z);
        if (!std::isfinite(m[12] + m[13] + m[14])) continue;
        if (movers && (std::fabs(m[12]) > kSize || std::fabs(m[14]) > kSize)) continue;
        // (what glides hangs a little over the ground as wheels do, on wheels nobody sees: pressed as they are)
        if (const int now = kind == Movers::rolls || (sorted && ways_[i].glides); movers && rolling != now) glUniform1i(rolls, rolling = now);
        if (const int now = sorted && ways_[i].scrapes ? 1 + ways_[i].works : 0; movers && scraping != now) glUniform1i(scrapes, scraping = now);
        if (vertices != d.vertices) {
            vertices = d.vertices;
            glBindBuffer(ARRAY_BUFFER, vertices);
            glVertexAttribPointer(0, 3, FLOAT_TYPE, 0, 28, nullptr);
        }
        if (indices != d.indices) glBindBuffer(ELEMENT_ARRAY_BUFFER, indices = d.indices);
        // What is fast is drawn all along its way since the last frame: no gaps in its track.
        // (what scrapes turns as well: the ends of a blade go far as a car spins round, its middle hardly)
        int steps = 1;
        double turns = 0;
        if (sweep && sorted) {
            if (ways_[i].scrapes) turns = len(ways_[i].turned);
            if (turns < 0.002 || turns > 1.0) turns = 0;
            // (a blade tipped forward touches with its edge alone, a few centimetres of it)
            const bool finely = ways_[i].scrapes && extra > 400;
            steps = std::clamp(int(std::ceil((len(ways_[i].moved) + turns * 5) / (!finely ? 0.10 : ways_[i].thin ? 0.022 : 0.045))), 1, finely ? 28 : 16);
        }
        if (steps > 1 && (extra -= steps) < 0) steps = 1;
        const float end[3] = {m[12], m[13], m[14]};
        float held[12];
        std::memcpy(held, m, sizeof held);
        const V3 moved = steps > 1 ? ways_[i].moved : V3{};
        // (a sheet has its edges drawn after it, all along its way as well)
        const int times = movers && sorted && ways_[i].thin ? 2 * steps : steps;
        for (int n = times - 1; n >= 0; --n) {
            if (times > steps && (n == times - 1 || n == steps - 1)) glPolygonMode(0x0408 /* FRONT_AND_BACK */, n < steps ? 0x1B01 /* LINE */ : 0x1B02 /* FILL */);
            const int s = n % steps;
            const float back = float(s) / float(steps);
            m[12] = end[0] - float(moved.x) * back;
            m[13] = end[1] - float(moved.y) * back;
            m[14] = end[2] - float(moved.z) * back;
            if (turns > 0 && steps > 1) {
                const V3 axis = ways_[i].turned * (1 / turns);
                const double c = std::cos(turns * back), n = -std::sin(turns * back);
                for (int k = 0; k < 3; ++k) {
                    const V3 v = {held[k * 4], held[k * 4 + 1], held[k * 4 + 2]}, on = axis * (dot(axis, v) * (1 - c)),
                             across = {axis.y * v.z - axis.z * v.y, axis.z * v.x - axis.x * v.z, axis.x * v.y - axis.y * v.x};
                    m[k * 4] = float(v.x * c + across.x * n + on.x), m[k * 4 + 1] = float(v.y * c + across.y * n + on.y), m[k * 4 + 2] = float(v.z * c + across.z * n + on.z);
                }
            }
            glUniformMatrix4fv(world, 1, 0, m);
            glDrawElements(TRIANGLES, d.count, UNSIGNED_SHORT, reinterpret_cast<const void*>(uintptr_t(uint32_t(d.first)) * 2));
        }
        if (times > steps) glPolygonMode(0x0408, 0x1B02);
    }
    glBindBuffer(ELEMENT_ARRAY_BUFFER, 0); // (kept by our own vertex array: the game may delete its buffer)
}

void GroundMap::far_complete()
{
    ++far_made;
    std::swap(far_, next_far_);
    far_base_ = next_far_base_, far_cx_ = next_far_cx_, far_cz_ = next_far_cz_;
    far_age_ = 0, far_valid_ = true;
}

void GroundMap::glass(const std::vector<MeshDraw>& glass, V3 offset)
{
    const int part = far_parts_.glass();
    if (part >= 0 && !glass.empty() && init_ && !off_) {
        glBindFramebuffer(DRAW_FRAMEBUFFER, fb_);
        glDisable(CULL_FACE);
        glDisable(SCISSOR_TEST);
        glDisable(STENCIL_TEST);
        glEnable(DEPTH_CLAMP);
        if (target(0, next_far_)) {
            glViewport(0, 0, kFarCells, kFarCells);
            glEnable(DEPTH_TEST);
            glDepthFunc(LESS);
            glDepthMask(1);
            glDisable(BLEND);
            far_drawing_ = part;
            glass_offered += int(glass.size());
            for (const MeshDraw& d : glass) glass_drawn += part_of(d) == part;
            draw_meshes(glass, false, offset, next_far_cx_, next_far_cz_, next_far_base_, kGroundRange, kFarSize * 0.5);
            far_drawing_ = -1;
            glDisable(DEPTH_TEST);
            glDepthMask(0);
        }
    }
    if (far_parts_.glass_done()) far_complete();
}

// --- tracks shared through the server ------------------------------------------------------------------------------
// A shared tile x covers world sharp cells [x * 256, x * 256 + 256) (as z); the sharp tracks texture holds world cell c at
// texel (c + kSharpCells / 2) mod kSharpCells, the wide one wide cell w at (w + kTrackCells / 2) mod kTrackCells.
namespace {
constexpr long long kShareCells = share::kTile;
static_assert(kShareCells * GroundMap::kCell / GroundMap::kWideCell > 79.999 && kShareCells * GroundMap::kCell / GroundMap::kWideCell < 80.001);
uint64_t share_key(long long x, long long z) { return share::tile_key(int32_t(x), int32_t(z)); }
using share::floor_div;
struct Span {
    long long a0, a1, b0, b1; // [a0, a1) x [b0, b1)
    bool empty() const { return a0 >= a1 || b0 >= b1; }
};
Span cut(const Span& a, const Span& b) { return {std::max(a.a0, b.a0), std::min(a.a1, b.a1), std::max(a.b0, b.b0), std::min(a.b1, b.b1)}; }
bool inside(const Span& a, const Span& b) { return a.a0 >= b.a0 && a.a1 <= b.a1 && a.b0 >= b.b0 && a.b1 <= b.b1; }
} // namespace

void GroundMap::mark_pressed(const double (&lo)[2], const double (&hi)[2])
{
    const long long corner_x = cx_ - kSharpCells / 2, corner_z = cz_ - kSharpCells / 2;
    const long long x0 = share::tile_of(corner_x + (long long)std::floor(lo[0] / kCell)),
                    x1 = share::tile_of(corner_x + (long long)std::floor(hi[0] / kCell)),
                    z0 = share::tile_of(corner_z + (long long)std::floor(lo[1] / kCell)),
                    z1 = share::tile_of(corner_z + (long long)std::floor(hi[1] / kCell));
    for (long long z = z0; z <= z1; ++z)
        for (long long x = x0; x <= x1; ++x)
            if (share::tile_in_reach(int32_t(x), int32_t(z))) dirty_.emplace(share_key(x, z), share_clock_);
}

void GroundMap::with_own(bool own_only)
{
    glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT1, TEXTURE_2D, own_, 0);
    own_attached_ = true;
    const GLenum buffers[2] = {own_only ? NONE : COLOR_ATTACHMENT0, COLOR_ATTACHMENT1};
    glDrawBuffers(2, buffers);
}

void GroundMap::read_pressed(long long wx, long long wz, bool leaving)
{
    if (!own_) return;
    const Span window{wx - kSharpCells / 2, wx + kSharpCells / 2, wz - kSharpCells / 2, wz + kSharpCells / 2};
    const Span now{cx_ - kSharpCells / 2, cx_ + kSharpCells / 2, cz_ - kSharpCells / 2, cz_ + kSharpCells / 2};
    GLint row = 0, align = 4, skip_rows = 0, skip_pixels = 0, pack = 0, read_fb = 0;
    bool saved = false;
    int started = 0;
    for (auto it = dirty_.begin(); it != dirty_.end();) {
        const long long x = int32_t(uint32_t(it->first >> 32)), z = int32_t(uint32_t(it->first));
        const Span tile{x * kShareCells, x * kShareCells + kShareCells, z * kShareCells, z * kShareCells + kShareCells};
        const Span part = cut(tile, window);
        if (part.empty()) { // out of the map: its cells are gone (a tile that left before it was read: see `leaving`)
            it = dirty_.erase(it);
            continue;
        }
        if (leaving) {
            if (inside(part, now)) { ++it; continue; } // (all of it stays: read as usual)
        } else {
            const auto due = read_at_.find(it->first);
            // (one a frame, each tile three times a second at most, every 2 s while reads find nothing new there: someone standing
            // about presses again every frame)
            if (started >= 1 || reads_.size() >= 8 || (due != read_at_.end() && share_clock_ < due->second)) { ++it; continue; }
        }
        if (!saved) {
            saved = true;
            glGetIntegerv(PACK_ROW_LENGTH, &row);
            glGetIntegerv(PACK_ALIGNMENT, &align);
            glGetIntegerv(PACK_SKIP_ROWS, &skip_rows);
            glGetIntegerv(PACK_SKIP_PIXELS, &skip_pixels);
            glGetIntegerv(PIXEL_PACK_BUFFER_BINDING, &pack);
            glGetIntegerv(READ_FRAMEBUFFER_BINDING, &read_fb);
            glPixelStorei(PACK_ROW_LENGTH, share::kTile);
            glPixelStorei(PACK_ALIGNMENT, 1);
            glPixelStorei(PACK_SKIP_ROWS, 0);
            glPixelStorei(PACK_SKIP_PIXELS, 0);
            glBindFramebuffer(READ_FRAMEBUFFER, fb_);
            glFramebufferTexture2D(READ_FRAMEBUFFER, COLOR_ATTACHMENT1, TEXTURE_2D, 0, 0);
            own_attached_ = false;
            glFramebufferTexture2D(READ_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, own_, 0);
            glReadBuffer(COLOR_ATTACHMENT0);
        }
        GLuint buffer = 0;
        if (!free_reads_.empty()) {
            buffer = free_reads_.back(), free_reads_.pop_back();
            glBindBuffer(PIXEL_PACK_BUFFER, buffer);
        } else {
            glGenBuffers(1, &buffer);
            glBindBuffer(PIXEL_PACK_BUFFER, buffer);
            glBufferData(PIXEL_PACK_BUFFER, intptr_t(share::kBytes), nullptr, STREAM_READ);
        }
        // The part in the map, at its place in the tile's cells (the tile's texels never wrap: its corner is a multiple of 256).
        const int tx = int((part.a0 + kSharpCells / 2) & (kSharpCells - 1)), tz = int((part.b0 + kSharpCells / 2) & (kSharpCells - 1));
        const int ox = int(part.a0 - tile.a0), oz = int(part.b0 - tile.b0), w = int(part.a1 - part.a0), h = int(part.b1 - part.b0);
        glReadPixels(tx, tz, w, h, RG, UNSIGNED_BYTE, reinterpret_cast<void*>(intptr_t(2 * (size_t(oz) * share::kTile + size_t(ox)))));
        reads_.push_back({int32_t(x), int32_t(z), ox, oz, w, h, buffer, glFenceSync(SYNC_GPU_COMMANDS_COMPLETE, 0)});
        read_at_[it->first] = share_clock_ + 0.3;
        it = dirty_.erase(it);
        ++started;
    }
    if (saved) {
        glBindFramebuffer(READ_FRAMEBUFFER, fb_);
        glFramebufferTexture2D(READ_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, 0, 0);
        glBindFramebuffer(READ_FRAMEBUFFER, GLuint(read_fb));
        glBindBuffer(PIXEL_PACK_BUFFER, GLuint(pack));
        glPixelStorei(PACK_ROW_LENGTH, row);
        glPixelStorei(PACK_ALIGNMENT, align);
        glPixelStorei(PACK_SKIP_ROWS, skip_rows);
        glPixelStorei(PACK_SKIP_PIXELS, skip_pixels);
    }
    if (read_at_.size() > 4096) read_at_.clear(); // (only a pace: forgetting it costs a read)
}

void GroundMap::take_pressed(std::vector<PressedTile>& out)
{
    out.clear();
    if (all_look_ || !all_.empty()) tell_more(out);
    if (reads_.empty()) return;
    GLint pack = 0;
    glGetIntegerv(PIXEL_PACK_BUFFER_BINDING, &pack);
    for (auto it = reads_.begin(); it != reads_.end();) {
        const GLenum state = glClientWaitSync(it->fence, 0, 0);
        if (state != ALREADY_SIGNALED && state != CONDITION_SATISFIED) {
            ++it;
            continue;
        }
        glBindBuffer(PIXEL_PACK_BUFFER, it->buffer);
        if (const void* data = glMapBufferRange(PIXEL_PACK_BUFFER, 0, intptr_t(share::kBytes), MAP_READ_BIT)) {
            PressedTile t;
            t.x = it->x, t.z = it->z;
            t.cells.assign(share::kBytes, 0); // (only the part read is known: the rest of the buffer is whatever it was)
            const uint8_t* from = static_cast<const uint8_t*>(data);
            for (int r = 0; r < it->h; ++r) {
                const size_t at = 2 * (size_t(it->oz + r) * share::kTile + size_t(it->ox));
                memcpy(t.cells.data() + at, from + at, size_t(2 * it->w));
            }
            glUnmapBuffer(PIXEL_PACK_BUFFER);
            const uint64_t key = share_key(t.x, t.z);
            LastRead& last = last_read_[key];
            if (last.cells == t.cells) {
                read_at_[key] = share_clock_ + 2; // (nothing new there: a while before the next look)
            } else {
                last.cells = t.cells;
                out.push_back(std::move(t));
            }
            last.at = share_clock_;
            while (last_read_.size() > 32) { // (the longest unread go)
                auto oldest = last_read_.begin();
                for (auto l = last_read_.begin(); l != last_read_.end(); ++l)
                    if (l->second.at < oldest->second.at) oldest = l;
                last_read_.erase(oldest);
            }
        }
        glDeleteSync(it->fence);
        if (free_reads_.size() < 8) free_reads_.push_back(it->buffer);
        else glDeleteBuffers(1, &it->buffer);
        it = reads_.erase(it);
    }
    glBindBuffer(PIXEL_PACK_BUFFER, GLuint(pack));
}

void GroundMap::share_all()
{
    if (own_) glDeleteTextures(1, &own_);
    own_ = 0;                                                  // (made anew, from the tracks as they are)
    forget_shared();
    all_.clear(), all_look_ = false, all_due_ = true;
}

void GroundMap::share_anew()
{
    ++share_epoch_, ++distant_epoch_;
    sharp_put_.clear(), wide_put_.clear(), form_put_.clear(), distant_put_.clear();
}

// share_all(), the part farther away: a tile now and then, made from the wide tracks' cells.
void GroundMap::tell_more(std::vector<PressedTile>& out)
{
    if (all_look_) {
        if (!kept_.empty()) return;                            // (not all of it is here yet)
        all_look_ = false;
        std::unordered_set<uint64_t> tiles;
        store_.each([&](int x, int z) {
            const long long a = x * (long long)TrackStore::kTile, b = z * (long long)TrackStore::kTile;
            for (long long j = floor_div(b, kShareWide); j <= floor_div(b + TrackStore::kTile - 1, kShareWide); ++j)
                for (long long i = floor_div(a, kShareWide); i <= floor_div(a + TrackStore::kTile - 1, kShareWide); ++i)
                    if (share::tile_in_reach(int32_t(i), int32_t(j))) tiles.insert(share_key(i, j));
        });
        for (uint64_t key : tiles) all_.push_back({int32_t(uint32_t(key >> 32)), int32_t(uint32_t(key))});
        const long long cx = share::tile_of(cx_), cz = share::tile_of(cz_);
        const auto away = [&](const std::pair<int32_t, int32_t>& t) { return std::max(std::llabs(t.first - cx), std::llabs(t.second - cz)); };
        std::sort(all_.begin(), all_.end(), [&](const auto& a, const auto& b) { return away(a) > away(b); });
        constexpr size_t kMost = 16384;
        if (all_.size() > kMost) all_.erase(all_.begin(), all_.end() - ptrdiff_t(kMost));
    }
    if (share_clock_ < all_at_) return;
    static thread_local std::vector<uint8_t> from(TrackStore::kCells);
    for (int most = 4; most > 0 && !all_.empty(); --most) {
        const auto [x, z] = all_.back();
        all_.pop_back();
        const long long a0 = x * (long long)kShareWide, b0 = z * (long long)kShareWide;
        uint8_t wide[share::kWideBytes] = {};
        bool any = false;
        for (long long tz = floor_div(b0, TrackStore::kTile); tz <= floor_div(b0 + kShareWide - 1, TrackStore::kTile); ++tz)
            for (long long tx = floor_div(a0, TrackStore::kTile); tx <= floor_div(a0 + kShareWide - 1, TrackStore::kTile); ++tx) {
                if (!store_.peek(int(tx), int(tz), from.data(), filled_)) continue;
                const Span part = cut({a0, a0 + kShareWide, b0, b0 + kShareWide}, {tx * TrackStore::kTile, (tx + 1) * TrackStore::kTile, tz * TrackStore::kTile, (tz + 1) * TrackStore::kTile});
                for (long long b = part.b0; b < part.b1; ++b)
                    for (long long a = part.a0; a < part.a1; ++a) {
                        const uint8_t v = from[size_t((b - tz * TrackStore::kTile) * TrackStore::kTile + a - tx * TrackStore::kTile)];
                        wide[size_t((b - b0) * kShareWide + a - a0)] = v, any = any || v;
                    }
            }
        if (!any) continue;
        PressedTile t;
        t.x = x, t.z = z, t.cells.assign(share::kBytes, 0);
        const long long left = all_x_ - kSharpCells / 2, top = all_z_ - kSharpCells / 2;
        any = false;
        for (int j = 0; j < share::kTile; ++j)
            for (int i = 0; i < share::kTile; ++i) {
                const long long wx = x * kShareCells + i - left, wz = z * kShareCells + j - top;
                if (wx >= 0 && wz >= 0 && wx < kSharpCells && wz < kSharpCells) continue; // (these go as they are)
                const float u = std::clamp((i + 0.5f) / 3.2f - 0.5f, 0.0f, float(kShareWide - 1)), v = std::clamp((j + 0.5f) / 3.2f - 0.5f, 0.0f, float(kShareWide - 1));
                const int iu = std::min(int(u), kShareWide - 2), iv = std::min(int(v), kShareWide - 2);
                const uint8_t* w = wide + iv * kShareWide + iu;
                const float fu = u - float(iu), fv = v - float(iv);
                const uint8_t c = uint8_t((w[0] * (1 - fu) + w[1] * fu) * (1 - fv) + (w[kShareWide] * (1 - fu) + w[kShareWide + 1] * fu) * fv + 0.5f);
                t.cells[2 * (size_t(j) * share::kTile + size_t(i))] = c, any = any || c;
            }
        if (!any) continue;
        out.push_back(std::move(t));
        all_at_ = share_clock_ + 0.1;
        return;
    }
}

bool GroundMap::wants_shared(int32_t x, int32_t z, uint32_t version) const
{
    if (!init_ || off_ || !valid_) return false;
    const uint64_t key = share_key(x, z);
    const Span tile{x * kShareCells, x * kShareCells + kShareCells, z * kShareCells, z * kShareCells + kShareCells};
    const Span sharp{cx_ - kSharpCells / 2, cx_ + kSharpCells / 2, cz_ - kSharpCells / 2, cz_ + kSharpCells / 2};
    if (!cut(tile, sharp).empty()) {
        const auto it = sharp_put_.find(key);
        if (it == sharp_put_.end() || it->second != version) return true;
    }
    if (tiles_valid_) {
        const Span wide{(tile_x_ - kTiles / 2) * TrackStore::kTile, (tile_x_ + kTiles / 2) * TrackStore::kTile,
                        (tile_z_ - kTiles / 2) * TrackStore::kTile, (tile_z_ + kTiles / 2) * TrackStore::kTile};
        const Span spans{x * (long long)kShareWide, x * (long long)kShareWide + kShareWide, z * (long long)kShareWide, z * (long long)kShareWide + kShareWide};
        if (!cut(spans, wide).empty()) {
            const auto it = wide_put_.find(key);
            if (it == wide_put_.end() || it->second != version) return true;
        }
    }
    return false;
}

bool GroundMap::wants_wide(int32_t x, int32_t z, uint32_t version) const
{
    if (!init_ || off_ || !valid_ || !tiles_valid_) return false;
    const Span wide{(tile_x_ - kTiles / 2) * TrackStore::kTile, (tile_x_ + kTiles / 2) * TrackStore::kTile,
                    (tile_z_ - kTiles / 2) * TrackStore::kTile, (tile_z_ + kTiles / 2) * TrackStore::kTile};
    const Span spans{x * (long long)kShareWide, x * (long long)kShareWide + kShareWide, z * (long long)kShareWide, z * (long long)kShareWide + kShareWide};
    if (cut(spans, wide).empty()) return false;
    const auto it = form_put_.find(share_key(x, z));
    return it == form_put_.end() || it->second != version;
}

void GroundMap::shared_is(int32_t x, int32_t z, uint32_t before, uint32_t after)
{
    const uint64_t key = share_key(x, z);
    for (auto* put : {&sharp_put_, &wide_put_}) {
        const auto it = put->find(key);
        if ((it == put->end() ? 0u : it->second) == before) (*put)[key] = after;
    }
}

void GroundMap::put_shared(int32_t x, int32_t z, const uint8_t* cells, const uint8_t* far_form, uint32_t version)
{
    if (!init_ || off_ || !valid_) return;
    const uint64_t key = share_key(x, z);
    const Span tile{x * kShareCells, x * kShareCells + kShareCells, z * kShareCells, z * kShareCells + kShareCells};
    const Span sharp{cx_ - kSharpCells / 2, cx_ + kSharpCells / 2, cz_ - kSharpCells / 2, cz_ + kSharpCells / 2};
    const Span in_sharp = cut(tile, sharp);
    const auto sp = sharp_put_.find(key);
    const bool to_sharp = cells && !in_sharp.empty() && (sp == sharp_put_.end() || sp->second != version);
    Span in_wide{0, 0, 0, 0};
    const Span spans{x * (long long)kShareWide, x * (long long)kShareWide + kShareWide, z * (long long)kShareWide, z * (long long)kShareWide + kShareWide};
    if (tiles_valid_)
        in_wide = cut(spans, Span{(tile_x_ - kTiles / 2) * TrackStore::kTile, (tile_x_ + kTiles / 2) * TrackStore::kTile,
                                  (tile_z_ - kTiles / 2) * TrackStore::kTile, (tile_z_ + kTiles / 2) * TrackStore::kTile});
    auto& wide_has = cells ? wide_put_ : form_put_;
    const auto wp = wide_has.find(key);
    const bool to_wide = !in_wide.empty() && (wp == wide_has.end() || wp->second != version);
    if (!to_sharp && !to_wide) return;

    static constexpr GLenum kState[5] = {PIXEL_UNPACK_BUFFER_BINDING, UNPACK_ALIGNMENT, UNPACK_ROW_LENGTH, UNPACK_SKIP_ROWS, UNPACK_SKIP_PIXELS};
    GLint state[5] = {};
    for (int i = 0; i < 5; ++i) glGetIntegerv(kState[i], &state[i]);
    glBindBuffer(PIXEL_UNPACK_BUFFER, 0);
    for (int i = 1; i < 5; ++i) glPixelStorei(kState[i], i == 1 ? 1 : 0);
    glBindFramebuffer(DRAW_FRAMEBUFFER, fb_);
    glDisable(DEPTH_TEST);
    glDisable(CULL_FACE);
    glDisable(SCISSOR_TEST);
    glDisable(STENCIL_TEST);
    glDepthMask(0);
    glColorMask(1, 1, 1, 1);
    glEnable(BLEND);
    glBlendEquationSeparate(MAX_OP, MAX_OP);
    glBindVertexArray(empty_vao_);
    glUseProgram(share_put_);
    glActiveTexture(TEXTURE0);
    glUniform1i(u(share_put_, "cells"), 0);
    auto draw = [&](GLuint into, int size, long long origin_a, long long origin_b, const Span& rect, long long from_a, long long from_b) {
        if (!target(into, 0)) return false;
        glViewport(0, 0, size, size);
        glUniform2f(u(share_put_, "origin"), float((origin_a % size + size) % size), float((origin_b % size + size) % size));
        glUniform2f(u(share_put_, "extent"), float(rect.a1 - rect.a0), float(rect.b1 - rect.b0));
        glUniform1f(u(share_put_, "size"), float(size));
        glUniform2i(u(share_put_, "from"), int(from_a), int(from_b));
        glDrawArraysInstanced(TRIANGLES, 0, 6, 4);
        return true;
    };
    bool ok = true;
    if (to_sharp) {
        glBindTexture(TEXTURE_2D, share_tile_);
        glTexSubImage2D(TEXTURE_2D, 0, 0, 0, share::kTile, share::kTile, RG, UNSIGNED_BYTE, cells);
        ok = draw(tracks_, kSharpCells, in_sharp.a0 + kSharpCells / 2, in_sharp.b0 + kSharpCells / 2, in_sharp, in_sharp.a0 - tile.a0, in_sharp.b0 - tile.b0);
        if (ok) sharp_put_[key] = version, tracks_changed_ = true;
    }
    if (ok && to_wide) {
        uint8_t wide[share::kWideBytes];
        if (cells) share::wide_of(cells, wide);
        glBindTexture(TEXTURE_2D, share_wide_);
        glTexSubImage2D(TEXTURE_2D, 0, 0, 0, kShareWide, kShareWide, RED, UNSIGNED_BYTE, cells ? wide : far_form);
        ok = draw(wide_tracks_, kTrackCells, in_wide.a0 + kTrackCells / 2, in_wide.b0 + kTrackCells / 2, in_wide, in_wide.a0 - spans.a0, in_wide.b0 - spans.b0);
        if (ok) wide_has[key] = version, tracks_changed_ = true;
    }
    glBindTexture(TEXTURE_2D, 0);
    for (int i = 1; i < 5; ++i) glPixelStorei(kState[i], state[i]);
    glBindBuffer(PIXEL_UNPACK_BUFFER, GLuint(state[0]));
    target(0, 0);
    if (!ok) fail("the shared tracks can't be drawn");
}

void GroundMap::forget_sharp(long long old_cx, long long old_cz, bool all)
{
    ++share_epoch_;
    if (all) return sharp_put_.clear();
    const Span now{cx_ - kSharpCells / 2, cx_ + kSharpCells / 2, cz_ - kSharpCells / 2, cz_ + kSharpCells / 2};
    const Span before{old_cx - kSharpCells / 2, old_cx + kSharpCells / 2, old_cz - kSharpCells / 2, old_cz + kSharpCells / 2};
    for (auto it = sharp_put_.begin(); it != sharp_put_.end();) {
        const long long x = int32_t(uint32_t(it->first >> 32)), z = int32_t(uint32_t(it->first));
        const Span here = cut(Span{x * kShareCells, x * kShareCells + kShareCells, z * kShareCells, z * kShareCells + kShareCells}, now);
        // Only the part of the tile that was in the map before kept its cells; anything that came in is the wide map's now.
        if (here.empty() || !inside(here, before)) it = sharp_put_.erase(it);
        else ++it;
    }
}

void GroundMap::forget_wide(long long x, long long z)
{
    ++share_epoch_;
    // The shared tiles over wide tile (x, z): its wide cells [x * 256, x * 256 + 256) are under shared tiles of 80 of them.
    const long long x0 = floor_div(x * TrackStore::kTile, kShareWide), x1 = floor_div(x * TrackStore::kTile + TrackStore::kTile - 1, kShareWide);
    const long long z0 = floor_div(z * TrackStore::kTile, kShareWide), z1 = floor_div(z * TrackStore::kTile + TrackStore::kTile - 1, kShareWide);
    for (long long b = z0; b <= z1; ++b)
        for (long long a = x0; a <= x1; ++a) wide_put_.erase(share_key(a, b)), form_put_.erase(share_key(a, b));
}

void GroundMap::forget_shared()
{
    ++share_epoch_;
    sharp_put_.clear(), wide_put_.clear(), form_put_.clear(), dirty_.clear(), read_at_.clear();
    for (const SharedRead& r : reads_) glDeleteSync(r.fence), glDeleteBuffers(1, &r.buffer);
    reads_.clear();
    last_read_.clear();
}

// Cells into the distant tracks, the higher value of each. (GL state: any; left with its own target, program and blending.)
void GroundMap::add_distant(const uint8_t* cells, int n, long long a, long long b)
{
    if (!target(distant_, 0)) return;
    static constexpr GLenum kState[5] = {PIXEL_UNPACK_BUFFER_BINDING, UNPACK_ALIGNMENT, UNPACK_ROW_LENGTH, UNPACK_SKIP_ROWS, UNPACK_SKIP_PIXELS};
    GLint state[5] = {};
    for (int i = 0; i < 5; ++i) glGetIntegerv(kState[i], &state[i]);
    glBindBuffer(PIXEL_UNPACK_BUFFER, 0);
    for (int i = 1; i < 5; ++i) glPixelStorei(kState[i], i == 1 ? 1 : 0);
    glActiveTexture(TEXTURE0);
    glBindTexture(TEXTURE_2D, distant_part_);
    glTexSubImage2D(TEXTURE_2D, 0, 0, 0, n, n, RED, UNSIGNED_BYTE, cells);
    for (int i = 1; i < 5; ++i) glPixelStorei(kState[i], state[i]);
    glBindBuffer(PIXEL_UNPACK_BUFFER, GLuint(state[0]));
    glEnable(BLEND);
    glBlendEquationSeparate(MAX_OP, MAX_OP);
    glBindVertexArray(empty_vao_);
    glViewport(0, 0, kDistantCells, kDistantCells);
    glUseProgram(share_put_);
    glUniform1i(u(share_put_, "cells"), 0);
    glUniform2f(u(share_put_, "origin"), float(((a + kDistantCells / 2) % kDistantCells + kDistantCells) % kDistantCells), float(((b + kDistantCells / 2) % kDistantCells + kDistantCells) % kDistantCells));
    glUniform2f(u(share_put_, "extent"), float(n), float(n));
    glUniform1f(u(share_put_, "size"), float(kDistantCells));
    glUniform2i(u(share_put_, "from"), 0, 0);
    glDrawArraysInstanced(TRIANGLES, 0, 6, 4);
    glBindTexture(TEXTURE_2D, 0);
}

// The distant tracks around the camera: tiles that come into reach are emptied, and get what the store has of them, a few a frame.
void GroundMap::follow_distant(V3 eye)
{
    if (!distant_ || !distant_part_) return;
    const long long tx = std::llround(eye.x / kTileSize), tz = std::llround(eye.z / kTileSize), half = kDistantTiles / 2;
    const bool whole = !distant_valid_ || std::llabs(tx - distant_x_) >= kDistantTiles || std::llabs(tz - distant_z_) >= kDistantTiles;
    if (whole || tx != distant_x_ || tz != distant_z_) {
        if (!target(distant_, 0)) return;
        ++distant_epoch_;
        const auto was_in = [&](long long x, long long z) { return !whole && x >= distant_x_ - half && x < distant_x_ + half && z >= distant_z_ - half && z < distant_z_ + half; };
        glDisable(BLEND);
        glUseProgram(clear_);
        glUniform1f(u(clear_, "value"), 0);
        glBindVertexArray(empty_vao_);
        if (whole) {
            glViewport(0, 0, kDistantCells, kDistantCells);
            glDrawArrays(TRIANGLES, 0, 3);
            distant_put_.clear(), distant_due_.clear();
        }
        std::vector<std::pair<long long, long long>> due;
        for (long long z = tz - half; z < tz + half; ++z)
            for (long long x = tx - half; x < tx + half; ++x) {
                if (was_in(x, z)) continue;
                if (!whole) {
                    glViewport(int(((x + half) % kDistantTiles + kDistantTiles) % kDistantTiles) * kDistantTile, int(((z + half) % kDistantTiles + kDistantTiles) % kDistantTiles) * kDistantTile, kDistantTile, kDistantTile);
                    glDrawArrays(TRIANGLES, 0, 3);
                }
                if (store_.has(int(x), int(z))) due.push_back({x, z});
            }
        if (!whole)                                           // (shared tiles over what was emptied, and those out of reach)
            std::erase_if(distant_put_, [&](const auto& p) {
                const long long x = int32_t(uint32_t(p.first >> 32)), z = int32_t(uint32_t(p.first));
                const long long x0 = floor_div(x * kShareWide, TrackStore::kTile), x1 = floor_div(x * kShareWide + kShareWide - 1, TrackStore::kTile);
                const long long z0 = floor_div(z * kShareWide, TrackStore::kTile), z1 = floor_div(z * kShareWide + kShareWide - 1, TrackStore::kTile);
                for (long long b = z0; b <= z1; ++b)
                    for (long long a = x0; a <= x1; ++a)
                        if (!was_in(a, b) || a < tx - half || a >= tx + half || b < tz - half || b >= tz + half) return true;
                return false;
            });
        distant_x_ = tx, distant_z_ = tz, distant_valid_ = true;
        const auto away = [&](const std::pair<long long, long long>& t) { return std::max(std::llabs(t.first - tx), std::llabs(t.second - tz)); };
        std::sort(due.begin(), due.end(), [&](const auto& a, const auto& b) { return away(a) > away(b); });
        distant_due_.insert(distant_due_.begin(), due.begin(), due.end());
    }
    static thread_local std::vector<uint8_t> cells(TrackStore::kCells), small_(size_t(kDistantTile) * kDistantTile);
    for (int most = 2; most > 0 && !distant_due_.empty(); --most) {
        const auto [x, z] = distant_due_.back();
        distant_due_.pop_back();
        if (x < tx - half || x >= tx + half || z < tz - half || z >= tz + half || !store_.peek(int(x), int(z), cells.data(), filled_)) continue;
        distant_of(cells.data(), TrackStore::kTile, small_.data());
        add_distant(small_.data(), kDistantTile, x * kDistantTile, z * kDistantTile);
        tracks_changed_ = true;
    }
}

bool GroundMap::wants_distant(int32_t x, int32_t z, uint32_t version) const
{
    if (!init_ || off_ || !valid_ || !distant_valid_) return false;
    // (all of it in reach; not under the middle of the wide ones, which show it better: there it is wanted when they move on)
    const long long x0 = floor_div(x * (long long)kShareWide, TrackStore::kTile), x1 = floor_div(x * (long long)kShareWide + kShareWide - 1, TrackStore::kTile);
    const long long z0 = floor_div(z * (long long)kShareWide, TrackStore::kTile), z1 = floor_div(z * (long long)kShareWide + kShareWide - 1, TrackStore::kTile);
    constexpr long long half = kDistantTiles / 2, kNear = 5;
    if (x0 < distant_x_ - half || x1 >= distant_x_ + half || z0 < distant_z_ - half || z1 >= distant_z_ + half) return false;
    if (std::max(std::llabs(x0 - distant_x_), std::llabs(x1 - distant_x_)) < kNear && std::max(std::llabs(z0 - distant_z_), std::llabs(z1 - distant_z_)) < kNear) return false;
    const auto it = distant_put_.find(share_key(x, z));
    return it == distant_put_.end() || it->second != version;
}

void GroundMap::put_distant(int32_t x, int32_t z, const uint8_t* wide, uint32_t version)
{
    if (!wants_distant(x, z, version)) return;
    constexpr int n = kShareWide / kDistantOf;
    static_assert(n * kDistantOf == kShareWide && n <= kDistantTile);
    uint8_t cells[size_t(n) * n];
    distant_of(wide, kShareWide, cells);
    glBindFramebuffer(DRAW_FRAMEBUFFER, fb_);
    glDisable(DEPTH_TEST);
    glDisable(CULL_FACE);
    glDisable(SCISSOR_TEST);
    glDisable(STENCIL_TEST);
    glDepthMask(0);
    glColorMask(1, 1, 1, 1);
    add_distant(cells, n, x * (long long)n, z * (long long)n);
    distant_put_[share_key(x, z)] = version;
    target(0, 0);
}

void GroundMap::tiles_near(V3 eye, double radius, std::vector<std::pair<int32_t, int32_t>>& out, bool square)
{
    out.clear();
    const double size = share::kTileMetres;
    const long long cx = (long long)std::floor(eye.x / size), cz = (long long)std::floor(eye.z / size);
    const long long r = (long long)std::ceil(radius / size) + 1;
    std::vector<std::pair<double, std::pair<int32_t, int32_t>>> found;
    for (long long z = cz - r; z <= cz + r; ++z)
        for (long long x = cx - r; x <= cx + r; ++x) {
            const double dx = std::max({double(x) * size - eye.x, 0.0, eye.x - double(x + 1) * size});
            const double dz = std::max({double(z) * size - eye.z, 0.0, eye.z - double(z + 1) * size});
            const double d = std::sqrt(dx * dx + dz * dz);
            if ((square ? std::max(dx, dz) : d) <= radius && share::tile_in_reach(int32_t(x), int32_t(z))) found.push_back({d, {int32_t(x), int32_t(z)}});
        }
    std::sort(found.begin(), found.end());
    for (const auto& f : found) out.push_back(f.second);
}

void GroundMap::new_world()
{
    movers_ = Movers{};
    melt();
}

void GroundMap::melt()
{
    valid_ = far_valid_ = tiles_valid_ = distant_valid_ = false;
    distant_due_.clear();
    next_step_ = -1;
    far_parts_.restart();
    known_ground_ = false;
    store_.clear();
    {
        std::lock_guard guard(lock_);
        coarse_tracks_.clear();
    }
    tracks_changed_ = true, press_due_ = true;
    for (const Kept& k : kept_) // (several share a buffer and a fence: the last one of them has it)
        if (k.fence) glDeleteSync(k.fence), glDeleteBuffers(1, &k.buffer);
    kept_.clear();
    forget_shared();
    all_.clear(), all_look_ = false;
    water_left_ = 0, poured.clear(), far_heat_.clear();
    held_feet_.clear(), held_poured_.clear(), held_dt_ = tracks_dt_ = 0, stepped_ = to_press_.due = false;
}

bool GroundMap::target(unsigned color, unsigned depth)
{
    if (own_attached_) { // (with_own()'s: never left on, its size differs)
        glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT1, TEXTURE_2D, 0, 0);
        own_attached_ = false;
    }
    glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, color, 0);
    glFramebufferTexture2D(DRAW_FRAMEBUFFER, DEPTH_ATTACHMENT, TEXTURE_2D, depth, 0);
    const GLenum buffers[1] = {color ? COLOR_ATTACHMENT0 : NONE};
    glDrawBuffers(1, buffers);
    return glCheckFramebufferStatus(DRAW_FRAMEBUFFER) == FRAMEBUFFER_COMPLETE;
}

bool GroundMap::redraw(const std::vector<MeshDraw>& draws, V3 eye, V3 offset)
{
    next_cx_ = std::llround(eye.x / (kCell * kSnap)) * kSnap, next_cz_ = std::llround(eye.z / (kCell * kSnap)) * kSnap;
    next_base_ = std::floor(eye.y) + kGroundAbove;
    if (!target(0, next_ground_)) return false;
    glViewport(0, 0, kCells, kCells);
    glEnable(DEPTH_TEST);
    glDepthFunc(LESS);
    glDepthMask(1);
    glDisable(BLEND);
    const GLfloat far_away[1] = {1};
    glClearBufferfv(DEPTH, 0, far_away);
    draw_meshes(draws, false, offset, next_cx_, next_cz_, next_base_, kGroundRange, kSize * 0.5);
    glDisable(DEPTH_TEST);
    glDepthMask(0);
    return true;
}

bool GroundMap::bake(unsigned noise, int from, int rows)
{
    if (!target(next_lay_, 0)) return false;
    glDisable(BLEND);
    glDisable(DEPTH_TEST);
    glViewport(0, from, kLayCells, rows);
    glUseProgram(bake_);
    const GLuint in[4] = {next_ground_, ground_, lay_, tracks_};
    const char* const names[4] = {"ground", "old_ground", "old_lay", "old_tracks"};
    for (int i = 0; i < 4; ++i) {
        glActiveTexture(TEXTURE0 + i);
        glBindTexture(TEXTURE_2D, in[i]);
        glUniform1i(u(bake_, names[i]), i);
    }
    glUniform1i(u(bake_, "have_old"), valid_ ? 1 : 0);
    glUniform4f(u(bake_, "old_at"), float(double(next_cx_ - cx_) / kCells), float(double(next_cz_ - cz_) / kCells), float(wrap(double(cx_), kCells) / kCells),
                float(wrap(double(cz_), kCells) / kCells));
    glUniform1f(u(bake_, "old_top"), float(ground_base_ - next_base_));
    MapView v;
    lay_start(next_cx_, next_cz_, v.lay_at);
    set_depth(bake_, v, noise, 4);
    glBindVertexArray(empty_vao_);
    glDrawArrays(TRIANGLES, 0, 3);
    return true;
}

// What was pressed in a tile out of reach, once the graphics card has handed it over.
void GroundMap::collect_tiles(bool wait)
{
    size_t done = 0;
    while (done < kept_.size()) {
        size_t last = done; // of this buffer
        while (last + 1 < kept_.size() && !kept_[last].fence) ++last;
        const Kept group = kept_[last];
        const GLenum state = glClientWaitSync(group.fence, wait ? 1 : 0, wait ? 1000000000ull : 0);
        if (state != ALREADY_SIGNALED && state != CONDITION_SATISFIED && !wait) break;
        glBindBuffer(PIXEL_PACK_BUFFER, group.buffer);
        if (const auto* data = static_cast<const uint8_t*>(glMapBufferRange(PIXEL_PACK_BUFFER, 0, intptr_t((last - done + 1) * TrackStore::kCells), MAP_READ_BIT))) {
            for (size_t i = done; i <= last; ++i) store_.put(int(kept_[i].x), int(kept_[i].z), data + kept_[i].at, kept_[i].filled), distant_due_.push_back({kept_[i].x, kept_[i].z});
            glUnmapBuffer(PIXEL_PACK_BUFFER);
        }
        glBindBuffer(PIXEL_PACK_BUFFER, 0);
        glDeleteBuffers(1, &group.buffer);
        glDeleteSync(group.fence);
        done = last + 1;
    }
    kept_.erase(kept_.begin(), kept_.begin() + intptr_t(done));
}

void GroundMap::keep_slots(const std::vector<FromSlot>& tiles)
{
    if (tiles.empty()) return;
    GLint row = 0, align = 4;
    glGetIntegerv(PACK_ROW_LENGTH, &row);
    glGetIntegerv(PACK_ALIGNMENT, &align);
    glPixelStorei(PACK_ROW_LENGTH, 0);
    glPixelStorei(PACK_ALIGNMENT, 1);
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(PIXEL_PACK_BUFFER, buffer);
    glBufferData(PIXEL_PACK_BUFFER, intptr_t(tiles.size() * TrackStore::kCells), nullptr, STREAM_READ);
    target(wide_tracks_, 0);
    glBindFramebuffer(READ_FRAMEBUFFER, fb_);
    glReadBuffer(COLOR_ATTACHMENT0);
    size_t at = 0;
    for (const FromSlot& t : tiles) {
        glReadPixels(t.at[0], t.at[1], TrackStore::kTile, TrackStore::kTile, RED, UNSIGNED_BYTE, reinterpret_cast<void*>(at));
        kept_.push_back({t.x, t.z, at, buffer, nullptr, filled_});
        at += TrackStore::kCells;
    }
    kept_.back().fence = glFenceSync(SYNC_GPU_COMMANDS_COMPLETE, 0);
    glBindBuffer(PIXEL_PACK_BUFFER, 0);
    glPixelStorei(PACK_ROW_LENGTH, row);
    glPixelStorei(PACK_ALIGNMENT, align);
}

// The wide tracks' tiles around the camera: those out of reach go into the store, those in reach again come out of it.
void GroundMap::follow_tiles(V3 eye)
{
    if (!kept_.empty()) collect_tiles(false);
    const long long tx = std::llround(eye.x / kTileSize), tz = std::llround(eye.z / kTileSize);
    if (tiles_valid_ && tx == tile_x_ && tz == tile_z_) return;
    struct Change {
        Slot* slot;
        long long x, z;
        int at[2];
    };
    std::vector<Change> changes;
    std::vector<FromSlot> leaving;
    for (long long z = tz - kTiles / 2; z < tz + kTiles / 2; ++z)
        for (long long x = tx - kTiles / 2; x < tx + kTiles / 2; ++x) {
            // (the texture's start is half a map away from the world's)
            const int sx = int(((x + kTiles / 2) % kTiles + kTiles) % kTiles), sz = int(((z + kTiles / 2) % kTiles + kTiles) % kTiles);
            Slot& slot = slots_[sz][sx];
            if (!tiles_valid_) slot = {};
            if (slot.used && slot.x == x && slot.z == z) continue;
            changes.push_back({&slot, x, z, {sx * TrackStore::kTile, sz * TrackStore::kTile}});
            forget_wide(x, z); // (shared tiles over it: put again)
            if (slot.used && slot.pressed) leaving.push_back({slot.x, slot.z, {sx * TrackStore::kTile, sz * TrackStore::kTile}});
        }
    tile_x_ = tx, tile_z_ = tz, tiles_valid_ = true;
    keep_slots(leaving);
    target(wide_tracks_, 0);
    glDisable(BLEND);
    glUseProgram(clear_);
    glUniform1f(u(clear_, "value"), 0);
    glBindVertexArray(empty_vao_);
    if (changes.size() == size_t(kTiles) * kTiles) {
        glViewport(0, 0, kTrackCells, kTrackCells);
        glDrawArrays(TRIANGLES, 0, 3);
    }
    std::vector<uint8_t> cells;
    for (const Change& c : changes) {
        for (const Kept& k : kept_)
            if (k.x == c.x && k.z == c.z) { // (straight back: it hasn't even arrived)
                collect_tiles(true);
                break;
            }
        cells.resize(TrackStore::kCells);
        // (share_all() isn't done with what the store holds: it stays there as well)
        const bool stays = all_look_ || !all_.empty();
        const bool pressed = store_.count() && (stays ? store_.peek(int(c.x), int(c.z), cells.data(), filled_) : store_.take(int(c.x), int(c.z), cells.data(), filled_));
        *c.slot = {c.x, c.z, true, pressed};
        if (!pressed) {
            if (changes.size() == size_t(kTiles) * kTiles) continue;
            glViewport(c.at[0], c.at[1], TrackStore::kTile, TrackStore::kTile);
            glDrawArrays(TRIANGLES, 0, 3);
            continue;
        }
        static constexpr GLenum kState[5] = {PIXEL_UNPACK_BUFFER_BINDING, UNPACK_ALIGNMENT, UNPACK_ROW_LENGTH, UNPACK_SKIP_ROWS, UNPACK_SKIP_PIXELS};
        GLint state[5] = {};
        for (int i = 0; i < 5; ++i) glGetIntegerv(kState[i], &state[i]);
        glBindBuffer(PIXEL_UNPACK_BUFFER, 0);
        for (int i = 1; i < 5; ++i) glPixelStorei(kState[i], i == 1 ? 1 : 0);
        glActiveTexture(TEXTURE0);
        glBindTexture(TEXTURE_2D, wide_tracks_);
        glTexSubImage2D(TEXTURE_2D, 0, c.at[0], c.at[1], TrackStore::kTile, TrackStore::kTile, RED, UNSIGNED_BYTE, cells.data());
        glBindTexture(TEXTURE_2D, 0);
        for (int i = 1; i < 5; ++i) glPixelStorei(kState[i], state[i]);
        glBindBuffer(PIXEL_UNPACK_BUFFER, state[0]);
    }
}

bool GroundMap::frame(const std::vector<MeshDraw>& draws, const std::vector<MeshDraw>& wide, V3 eye, V3 offset, unsigned noise, double lying, double dt, double refill, const std::vector<Footprint>& feet,
               bool press)
{
    if (!init()) return false;
    // At high frame rates the work is shared out over two frames: what moves is looked at in one (a step), its tracks are
    // pressed and what stands is drawn in the next. As if the frame rate were half of it, at about half the cost, and never
    // all of it at once.
    held_dt_ += dt, tracks_dt_ += dt;
    held_feet_.insert(held_feet_.end(), feet.begin(), feet.end());
    // (what is hot is there again in every frame, at the same place until the game's next tick)
    for (const MeltSpot& m : poured) {
        const auto same = m.water > 0 ? held_poured_.end() : std::find_if(held_poured_.begin(), held_poured_.end(), [&](const MeltSpot& h) {
            return h.water <= 0 && h.radius == m.radius && h.at.x == m.at.x && h.at.y == m.at.y && h.at.z == m.at.z;
        });
        if (same != held_poured_.end()) same->heat += m.heat;
        else held_poured_.push_back(m);
    }
    poured.clear();
    turns_ = dt > 0 && dt < kQuickFrame;
    if (turns_ && valid_ && stepped_ && noise && !out_of_map(eye)) {
        stepped_ = false;
        return between(draws, wide, eye, offset, noise, lying, dt, refill, press);
    }
    stepped_ = true;
    const double since = std::min(held_dt_, 0.25);
    held_dt_ = 0;
    return step(draws, wide, eye, offset, noise, lying, since, refill, press);
}

bool GroundMap::out_of_map(V3 eye) const
{
    return std::max(std::fabs(eye.x - double(cx_) * kCell), std::fabs(eye.z - double(cz_) * kCell)) > kSize * 0.4 || std::fabs(ground_base_ - kGroundAbove - eye.y) > 60;
}

void GroundMap::drawing_state()
{
    glBindFramebuffer(DRAW_FRAMEBUFFER, fb_);
    glDisable(CULL_FACE);
    glDisable(SCISSOR_TEST);
    glDisable(STENCIL_TEST);
    glEnable(DEPTH_CLAMP);
    glColorMask(1, 1, 1, 1);
}

// The frame between two steps: the tracks of what the last one drew, a part of what stands, and what moves fast enough for its
// last place to show.
bool GroundMap::between(const std::vector<MeshDraw>& draws, const std::vector<MeshDraw>& wide, V3 eye, V3 offset, unsigned noise, double lying, double dt, double refill, bool press)
{
    take_heights();
    sorted_ = nullptr; // (mover_ and ways_ belong to the last step's draws)
    movers_.later(dt);
    drawing_state();
    bool ok = !to_press_.due || tracks(eye, noise, lying, refill, press);
    std::optional<SnowClock::Span> timed;
    timed.emplace(clock_or_off(clock), SnowClock::stands);
    ok = ok && standing(draws, eye, offset, noise) && far_away(draws, wide, eye, offset, true);
    glDisable(DEPTH_TEST);
    glDepthMask(0);
    timed.reset();
    timed.emplace(clock_or_off(clock), SnowClock::movers);
    if (ok && have_movers_ && fastest_ * dt > 0.10) {
        movers_base_ = std::floor(eye.y);
        ok = draw_movers(draws, offset, false);
    }
    timed.reset();
    target(0, 0);
    if (!ok) fail("the snow map can't be drawn to");
    return ok;
}

// What stands, made beside the old map, a little at a time: drawn again when the camera went some way, when something turns out
// to be a mover, and now and then; then how the snow lies on it.
bool GroundMap::standing(const std::vector<MeshDraw>& draws, V3 eye, V3 offset, unsigned noise)
{
    if (next_step_ >= kBakeSteps) return true;
    if (next_step_ >= 0) {
        const int at = next_step_++;
        return bake(noise, at * (kLayCells / kBakeSteps), kLayCells / kBakeSteps);
    }
    // (never from nothing while the old one still serves)
    const double off = std::max(std::fabs(eye.x - double(cx_) * kCell), std::fabs(eye.z - double(cz_) * kCell));
    if (draws.empty() || !(again_ || off > kSnap * 2 * kCell || ground_age_ > 2.0)) return true;
    again_ = false, next_step_ = 0;
    return redraw(draws, eye, offset);
}

// The roofs further away, from the game's shadow maps: a part of the meshes every time (and the main view's glass of that part,
// after the surfaces: glass()).
bool GroundMap::far_away(const std::vector<MeshDraw>& draws, const std::vector<MeshDraw>& wide, V3 eye, V3 offset, bool ok)
{
    if (far_parts_.frame()) far_complete(); // (no glass came last frame)
    if (const int part = far_parts_.draw(ok && !wide.empty()); part >= 0) {
        if (part == 0) next_far_cx_ = cx_, next_far_cz_ = cz_, next_far_base_ = ground_base_;
        ok = target(0, next_far_);
        if (ok) {
            glViewport(0, 0, kFarCells, kFarCells);
            glEnable(DEPTH_TEST);
            glDepthFunc(LESS);
            glDepthMask(1);
            glDisable(BLEND);
            if (part == 0) {
                const GLfloat nothing[1] = {1};
                glClearBufferfv(DEPTH, 0, nothing);
                draw_meshes(draws, false, offset, next_far_cx_, next_far_cz_, next_far_base_, kGroundRange, kFarSize * 0.5);
            }
            far_drawing_ = part;
            draw_meshes(wide, false, offset, next_far_cx_, next_far_cz_, next_far_base_, kGroundRange, kFarSize * 0.5);
            far_drawing_ = -1;
        }
    }
    if (!far_parts_.making() && (far_age_ > 4 || std::max(std::fabs(eye.x - double(far_cx_) * kCell), std::fabs(eye.z - double(far_cz_) * kCell)) > 25))
        far_parts_.start();
    return ok;
}

// What moves: its top and its underside. sweep: all along its way since the last step.
bool GroundMap::draw_movers(const std::vector<MeshDraw>& draws, V3 offset, bool sweep)
{
    if (!target(movers_tex_, 0)) return false;
    glViewport(0, 0, kCells, kCells);
    glDisable(BLEND);
    const GLfloat nothing[4] = {-1000, -1000, -1000, -1000};
    glClearBufferfv(COLOR, 0, nothing);
    glEnable(BLEND);
    glBlendEquationSeparate(MAX_OP, MAX_OP);
    draw_meshes(draws, true, offset, cx_, cz_, movers_base_ + 100, 200, kSize * 0.5, sweep);
    return true;
}

bool GroundMap::step(const std::vector<MeshDraw>& draws, const std::vector<MeshDraw>& wide, V3 eye, V3 offset, unsigned noise, double lying, double dt, double refill, bool press)
{
    take_heights();
    if ((draws.empty() && !valid_) || !noise) { // (none from high up: the far map and the wide tracks go on)
        held_feet_.clear(), held_poured_.clear(), tracks_dt_ = 0;
        return valid_;
    }
    drawing_state();
    bool ok = !to_press_.due || tracks(eye, noise, lying, refill, press); // (no frame came between)
    const bool grew = movers_.sort(draws, offset, dt, mover_, &ways_);
    sorted_ = &draws;
    const long long old_x = cx_, old_z = cz_;
    ground_age_ += dt, far_age_ += dt, share_clock_ += dt;
    if (len(eye - last_eye_) > 80) known_ground_ = false;
    last_eye_ = eye;
    if (double y = 0; height(eye, y) && y < eye.y + 1) known_ground_ = true, ground_y_ = y;
    movers_base_ = std::floor(eye.y);

    bool shifted = false;
    std::optional<SnowClock::Span> timed;
    timed.emplace(clock_or_off(clock), SnowClock::stands);

    // 1. What stands (in the frames between when they take turns).
    const bool lost = !valid_ || out_of_map(eye); // elsewhere all at once
    again_ = again_ || grew;
    ++frames_, jumps_ += lost && valid_, gaps_drawn_ = false;
    if (lost) {
        ok = ok && redraw(draws, eye, offset) && bake(noise, 0, kLayCells);
        next_step_ = kBakeSteps;
        again_ = false;
    } else if (!turns_) {
        ok = ok && standing(draws, eye, offset, noise);
    }
    if (ok && next_step_ == kBakeSteps) {
        next_step_ = -1, ground_age_ = 0, ++redraws_;
        std::swap(ground_, next_ground_);
        std::swap(lay_, next_lay_);
        shifted = !valid_ || next_cx_ != cx_ || next_cz_ != cz_;
        cx_ = next_cx_, cz_ = next_cz_, ground_base_ = next_base_;
        read_back();
    }
    if (!turns_) ok = far_away(draws, wide, eye, offset, ok);
    glDisable(DEPTH_TEST);
    glDepthMask(0);

    // 2. What moves: its top and its underside.
    timed.reset();
    timed.emplace(clock_or_off(clock), SnowClock::movers);
    have_movers_ = false;
    for (const char m : mover_) have_movers_ = have_movers_ || m;
    double most = 0;
    bool scrapers = false;
    for (const Movers::Way& w : ways_) most = std::max(most, len(w.moved)), scrapers = scrapers || w.scrapes;
    fastest_ = dt > 1e-4 ? most / dt : 0;
    const bool fast = most > (scrapers ? 0.03 : 0.10); // (what scrapes leaves gaps sooner)
    if (have_movers_) ok = ok && draw_movers(draws, offset, fast);
    if (ok && have_movers_ && press && target(small_gaps_, 0)) {
        glViewport(0, 0, kSmall, kSmall);
        glDisable(BLEND);
        const GLfloat none[4] = {99, 99, 99, 0};
        glClearBufferfv(COLOR, 0, none);
        // Only around what rolls and slides.
        double from[2] = {1e9, 1e9}, to[2] = {-1e9, -1e9};
        for (size_t i = 0; i < draws.size(); ++i) {
            if (!mover_[i]) continue;
            const double at[2] = {double(draws[i].world[12]) - offset.x - double(cx_) * kCell + kSize * 0.5, double(draws[i].world[14]) - offset.z - double(cz_) * kCell + kSize * 0.5};
            if (at[0] < -14 || at[1] < -14 || at[0] > kSize + 14 || at[1] > kSize + 14) continue;
            for (int k = 0; k < 2; ++k) from[k] = std::min(from[k], at[k] - 14), to[k] = std::max(to[k], at[k] + 14);
        }
        auto cell = [](double metres) { return std::clamp(int(metres / kSize * kSmall), 0, kSmall); };
        const int x0 = cell(from[0]), z0 = cell(from[1]), x1 = cell(to[0]), z1 = cell(to[1]);
        glEnable(SCISSOR_TEST);
        glScissor(x0, z0, std::max(x1 - x0, 0), std::max(z1 - z0, 0));
        glUseProgram(gaps_);
        glActiveTexture(TEXTURE0);
        glBindTexture(TEXTURE_2D, ground_);
        glActiveTexture(TEXTURE0 + 1);
        glBindTexture(TEXTURE_2D, movers_tex_);
        glUniform1i(u(gaps_, "ground"), 0);
        glUniform1i(u(gaps_, "movers"), 1);
        glUniform1f(u(gaps_, "ground_top"), float(ground_base_ - movers_base_));
        glBindVertexArray(empty_vao_);
        glDrawArrays(TRIANGLES, 0, 3);
        glDisable(SCISSOR_TEST);
        gaps_drawn_ = true;
    }

    // 3. Tracks: in the next frame when they take turns, unless the map has moved (its new edge is empty until then).
    timed.reset();
    to_press_ = {};
    to_press_.due = true, to_press_.shifted = shifted, to_press_.scrapers = scrapers;
    to_press_.old_x = old_x, to_press_.old_z = old_z;
    auto mix = [&key = to_press_.key](const void* p, size_t size) {
        for (size_t k = 0; k < size; ++k) key = (key ^ static_cast<const uint8_t*>(p)[k]) * 1099511628211ull;
    };
    mix(&offset, sizeof offset), mix(&scrapers, sizeof scrapers), mix(&have_movers_, sizeof have_movers_);
    for (size_t i = 0; i < draws.size(); ++i) {
        if (!mover_[i]) continue;
        const MeshDraw& d = draws[i];
        const char scrapes = i < ways_.size() ? char(ways_[i].scrapes + ways_[i].works) : char(0);
        const bool glides = i < ways_.size() && ways_[i].glides;
        mix(&mover_[i], 1), mix(&scrapes, 1), mix(&glides, 1), mix(&d.vertices, sizeof d.vertices), mix(&d.first, sizeof d.first), mix(&d.count, sizeof d.count),
            mix(d.world, sizeof d.world);
        to_press_.include(double(d.world[12]) - offset.x - corner_of(cx_), double(d.world[14]) - offset.z - corner_of(cz_), 14);
    }
    if (ok && (!turns_ || shifted)) ok = tracks(eye, noise, lying, refill, press);
    // For the picture: only where they are now. (Not yet when the tracks are still to be pressed from it.)
    if (ok && have_movers_ && !to_press_.due && most > (turns_ ? 0.20 : 0.10)) ok = draw_movers(draws, offset, false);
    target(0, 0);
    if (!ok) {
        fail("the snow map can't be drawn to");
        return false;
    }
    valid_ = true;
    if (!logged_ && movers_.count()) {
        logged_ = true;
        char text[160];
        snprintf(text, sizeof text, "snow: the snow map works: %zu meshes around, %zu of them can move", draws.size(), movers_.count());
        log_(text);
    }
    return true;
}

// Presses the tracks of what the last step drew (to_press_) and of the feet since, snows them in, and lets water melt them.
bool GroundMap::tracks(V3 eye, unsigned noise, double lying, double refill, bool press)
{
    const SnowClock::Span timed(clock_or_off(clock), SnowClock::tracks);
    ToPress in = to_press_;
    to_press_.due = false;
    const bool shifted = in.shifted, scrapers = in.scrapers;
    const long long old_x = in.old_x, old_z = in.old_z;
    const double dt = std::min(tracks_dt_, 0.25);
    const std::vector<Footprint> feet = std::exchange(held_feet_, {});
    tracks_dt_ = 0;
    poured = std::exchange(held_poured_, {});
    const float torus[2] = {float(wrap(double(cx_), kCells) / kCells), float(wrap(double(cz_), kCells) / kCells)};
    const float wide_torus[2] = {float(wrap(double(cx_) * kCell, kWideSize) / kWideSize), float(wrap(double(cz_) * kCell, kWideSize) / kWideSize)};
    double (&lo)[2] = in.lo, (&hi)[2] = in.hi;
    auto unit = [](double metres) { return float(std::clamp(metres / kSize, 0.0, 1.0)); };
    bool filled = false;
    double fill = 0, moved_x = 0, moved_z = 0;
    bool moved_whole = false;
    follow_tiles(eye);
    bool ok = target(wide_tracks_, 0);
    if (ok) {
        glViewport(0, 0, kTrackCells, kTrackCells);
        glBindVertexArray(empty_vao_);
        glUseProgram(fill_);
        auto patch = [&](float x0, float z0, float x1, float z1) {
            glUniform4f(u(fill_, "rect"), x0, z0, x1, z1);
            glUniform2fv(u(fill_, "torus"), 1, wide_torus);
            glDrawArraysInstanced(TRIANGLES, 0, 6, 4);
        };
        fill_due_ += dt * std::max(refill, 0.0) * 255;
        if (fill_due_ >= 1) {
            fill = std::min(std::floor(fill_due_), 64.0);
            fill_due_ -= fill;
            filled_ += uint64_t(fill);
            filled = true;
            glEnable(BLEND);
            glUniform1f(u(fill_, "value"), float(fill / 255));
            glBlendEquationSeparate(FUNC_REVERSE_SUBTRACT, FUNC_REVERSE_SUBTRACT);
            glBlendFuncSeparate(ONE, ONE, ONE, ONE);
            patch(0, 0, 1, 1);
            if (distant_valid_ && target(distant_, 0)) {       // (the distant ones as well)
                static constexpr float none[2] = {0, 0};
                glViewport(0, 0, kDistantCells, kDistantCells);
                glUniform4f(u(fill_, "rect"), 0, 0, 1, 1);
                glUniform2fv(u(fill_, "torus"), 1, none);
                glDrawArraysInstanced(TRIANGLES, 0, 6, 4);
            }
        }
        follow_distant(eye);
    }
    // From one map into the other: `rect` of the target.
    auto copy = [&](GLuint from, bool to_wide, const float* to_torus, const float* from_torus, float x0, float z0, float x1, float z1) {
        const GLuint p = widen_;
        glUseProgram(p);
        glActiveTexture(TEXTURE0);
        glBindTexture(TEXTURE_2D, from);
        glUniform1i(u(p, "from"), 0);
        const float part = float(kSize / kWideSize), at = 0.5f - part * 0.5f;
        if (to_wide) glUniform4f(u(p, "place"), -at / part, -at / part, 1 / part, 1 / part);
        else glUniform4f(u(p, "place"), at, at, part, part);
        glUniform1f(u(p, "spread"), to_wide ? float(kWideCell * 0.25 / kSize) : 0.0f);
        glUniform2fv(u(p, "from_torus"), 1, from_torus);
        glUniform4f(u(p, "rect"), x0, z0, x1, z1);
        glUniform2fv(u(p, "torus"), 1, to_torus);
        glDrawArraysInstanced(TRIANGLES, 0, 6, 4);
    };
    // Shared tracks: what was pressed here into own_ as well (made when sharing starts; what leaves the map is sent first).
    bool own_new = false;
    if (!sharing && own_) { // (no longer shared: started afresh when it is again)
        glDeleteTextures(1, &own_);
        own_ = 0;
        forget_shared();
    }
    if (ok && sharing && !own_) {
        own_ = make_texture(RG8, kSharpCells, RG, UNSIGNED_BYTE, NEAREST, CLAMP_TO_EDGE);
        own_new = own_ != 0;
        if (!own_) log_("snow: the tracks pressed here can't be kept: none are shared");
    }
    if (ok && own_ && shifted && !own_new) read_pressed(old_x, old_z, true);
    ok = ok && target(tracks_, 0);
    if (ok) {
        glViewport(0, 0, kSharpCells, kSharpCells);
        glBindVertexArray(empty_vao_);
        auto patch = [&](GLuint p, float x0, float z0, float x1, float z1) {
            glUniform4f(u(p, "rect"), x0, z0, x1, z1);
            glUniform2fv(u(p, "torus"), 1, torus);
            glDrawArraysInstanced(TRIANGLES, 0, 6, 4);
        };
        if (shifted) {
            // New ground comes in as the wide map remembers it.
            glDisable(BLEND);
            auto patch_in = [&](float x0, float z0, float x1, float z1) { copy(wide_tracks_, false, torus, wide_torus, x0, z0, x1, z1); };
            const double dx = double(cx_ - old_x) / kCells, dz = double(cz_ - old_z) / kCells;
            const bool whole = !valid_ || std::fabs(dx) >= 1 || std::fabs(dz) >= 1;
            if (whole) patch_in(0, 0, 1, 1);
            else {
                if (dx > 0) patch_in(float(1 - dx), 0, 1, 1);
                if (dx < 0) patch_in(0, 0, float(-dx), 1);
                if (dz > 0) patch_in(0, float(1 - dz), 1, 1);
                if (dz < 0) patch_in(0, 0, 1, float(-dz));
            }
            forget_sharp(old_x, old_z, whole); // (shared tiles where the wide map's cells came in: put again)
            moved_x = dx, moved_z = dz, moved_whole = whole;
            if (own_ && !own_new) { // what left the map: nothing pressed here (it was sent above)
                with_own(true);
                glUseProgram(fill_);
                glUniform1f(u(fill_, "value"), 0);
                auto empty = [&](float x0, float z0, float x1, float z1) { patch(fill_, x0, z0, x1, z1); };
                if (whole) empty(0, 0, 1, 1);
                else {
                    if (dx > 0) empty(float(1 - dx), 0, 1, 1);
                    if (dx < 0) empty(0, 0, float(-dx), 1);
                    if (dz > 0) empty(0, float(1 - dz), 1, 1);
                    if (dz < 0) empty(0, 0, 1, float(-dz));
                }
            }
        }
        if (own_new) {
            glDisable(SCISSOR_TEST);
            with_own(true);
            const float none[4] = {0, 0, 0, 0};
            glClearBufferfv(COLOR, 1, none);
            if (all_due_) {                                    // (all of it so far was pressed here)
                GLint read_fb = 0;
                glGetIntegerv(READ_FRAMEBUFFER_BINDING, &read_fb);
                target(tracks_, 0);
                glBindFramebuffer(READ_FRAMEBUFFER, fb_);
                glReadBuffer(COLOR_ATTACHMENT0);
                glActiveTexture(TEXTURE0);
                glBindTexture(TEXTURE_2D, own_);
                glCopyTexSubImage2D(TEXTURE_2D, 0, 0, 0, 0, 0, kSharpCells, kSharpCells);
                glBindTexture(TEXTURE_2D, 0);
                mark_pressed({0, 0}, {kSize - kCell, kSize - kCell});
                std::vector<FromSlot> pressed;
                for (int sz = 0; sz < kTiles; ++sz)
                    for (int sx = 0; sx < kTiles; ++sx)
                        if (const Slot& t = slots_[sz][sx]; t.used && t.pressed) pressed.push_back({t.x, t.z, {sx * TrackStore::kTile, sz * TrackStore::kTile}});
                keep_slots(pressed);
                glBindFramebuffer(READ_FRAMEBUFFER, GLuint(read_fb));
                all_due_ = false, all_look_ = true, all_x_ = cx_, all_z_ = cz_;
                target(tracks_, 0);
                glViewport(0, 0, kSharpCells, kSharpCells);
                glBindVertexArray(empty_vao_);
            }
        }
        if (own_) with_own(false);
        glEnable(BLEND);
        tracks_changed_ = tracks_changed_ || filled || shifted;
        if (filled) {
            glUseProgram(fill_);
            glUniform1f(u(fill_, "value"), float(fill / 255));
            glBlendEquationSeparate(FUNC_REVERSE_SUBTRACT, FUNC_REVERSE_SUBTRACT);
            glBlendFuncSeparate(ONE, ONE, ONE, ONE);
            patch(fill_, 0, 0, 1, 1);
        }
        // Only around what moves and the feet.
        const double corner[2] = {double(cx_) * kCell - kSize * 0.5, double(cz_) * kCell - kSize * 0.5};
        const int n = int(std::min<size_t>(feet.size(), 16));
        float foot[16 * 4] = {}, shape[16 * 4] = {};
        for (int i = 0; i < n; ++i) {
            in.include(feet[i].at.x - corner[0], feet[i].at.z - corner[1], 0.4);
            foot[i * 4] = float(feet[i].at.x - corner[0]), foot[i * 4 + 1] = float(feet[i].at.z - corner[1]);
            foot[i * 4 + 2] = feet[i].forward[0], foot[i * 4 + 3] = feet[i].forward[1];
            shape[i * 4] = feet[i].side, shape[i * 4 + 1] = feet[i].apart;
            shape[i * 4 + 2] = feet[i].width / 0.112f, shape[i * 4 + 3] = feet[i].length / 0.30f;
        }
        // Pressed again only when something it is pressed from changed: what moves (to the last bit of where it is), feet,
        // the ground and its snow (redrawn, shifted, filled in), or the depth of the snow by more than 0.2 %.
        const uint64_t key = in.key;
        const bool again = n > 0 || shifted || filled || press_due_ || redraws_ != press_redraws_ || key != press_key_ ||
                           std::fabs(float(lying) - press_lying_) > 0.002f;
        if (press && hi[0] > lo[0] && (have_movers_ || n) && again) {
            press_key_ = key, press_redraws_ = redraws_, press_lying_ = float(lying), press_due_ = false;
            tracks_changed_ = true, ++presses_;
            const GLuint p = press_;
            glUseProgram(p);
            glActiveTexture(TEXTURE0);
            glBindTexture(TEXTURE_2D, ground_);
            glActiveTexture(TEXTURE0 + 1);
            glBindTexture(TEXTURE_2D, movers_tex_);
            glUniform1i(u(p, "ground"), 0);
            glUniform1i(u(p, "movers"), 1);
            glUniform1f(u(p, "ground_top"), float(ground_base_ - movers_base_));
            glUniform1f(u(p, "sea"), float(-movers_base_));
            glActiveTexture(TEXTURE0 + 2);
            glBindTexture(TEXTURE_2D, lay_);
            glUniform1i(u(p, "lay"), 2);
            glActiveTexture(TEXTURE0 + 3);
            glBindTexture(TEXTURE_2D, small_gaps_);
            glUniform1i(u(p, "gaps"), 3);
            glUniform1f(u(p, "lying"), float(lying));
            glUniform1i(u(p, "use_movers"), have_movers_ ? 1 : 0);
            glUniform1i(u(p, "use_scrapers"), scrapers ? 1 : 0);
            glUniform1i(u(p, "feet"), n);
            if (n) {
                glUniform4fv(u(p, "foot"), n, foot);
                glUniform4fv(u(p, "shape"), n, shape);
            }
            glBlendEquationSeparate(MAX_OP, MAX_OP);
            const float rect[4] = {unit(lo[0]), unit(lo[1]), unit(hi[0]), unit(hi[1])};
            const int wide = std::max(int(std::ceil(rect[2] * 64)) - int(std::floor(rect[0] * 64)), 1), deep = std::max(int(std::ceil(rect[3] * 64)) - int(std::floor(rect[1] * 64)), 1);
            glUniform4fv(u(p, "rect"), 1, rect), glUniform2fv(u(p, "torus"), 1, torus);
            glDrawArraysInstanced(TRIANGLES, 0, 6, wide * deep * 4);
            if (own_) mark_pressed(lo, hi);
            ok = target(wide_tracks_, 0);
            if (ok) {
                glViewport(0, 0, kTrackCells, kTrackCells); // (the wide map's size, not the sharp one's)
                auto wide_unit = [&](double metres) { return float(0.5 + (std::clamp(metres, 0.0, kSize) - kSize * 0.5) / kWideSize); };
                copy(tracks_, true, wide_torus, torus, wide_unit(lo[0]), wide_unit(lo[1]), wide_unit(hi[0]), wide_unit(hi[1]));
                mark_slots(corner[0] + lo[0], corner[1] + lo[1], corner[0] + hi[0], corner[1] + hi[1]);
            }
        }
    }
    if (ok && shifted) water_moved(moved_x, moved_z, moved_whole, torus);
    if (ok && (!poured.empty() || water_left_ > 0 || !far_heat_.empty())) {
        std::vector<MeltSpot> beyond;
        const double corner[2] = {double(cx_) * kCell - kSize * 0.5, double(cz_) * kCell - kSize * 0.5};
        std::erase_if(poured, [&](const MeltSpot& m) {
            const double x = m.at.x - corner[0], z = m.at.z - corner[1];
            if (x > 0.5 && z > 0.5 && x < kSize - 0.5 && z < kSize - 0.5) return false;
            if (m.far_too) beyond.push_back(m);
            return true;
        });
        double from[2], to[2]; // of the map
        if (pour(dt, lying, fill / 255, noise, torus, from, to)) {
            // The wide tracks, other players and the kept tiles hear of it a few times a second.
            water_told_ += dt;
            tracks_changed_ = true;
            if (water_told_ > 0.25) {
                water_told_ = 0;
                if (own_) mark_pressed(from, to);
                ok = target(wide_tracks_, 0);
                if (ok) {
                    glViewport(0, 0, kTrackCells, kTrackCells);
                    glEnable(BLEND);
                    glBlendEquationSeparate(MAX_OP, MAX_OP);
                    auto wide_unit = [&](double metres) { return float(0.5 + (std::clamp(metres, 0.0, kSize) - kSize * 0.5) / kWideSize); };
                    copy(tracks_, true, wide_torus, torus, wide_unit(from[0]), wide_unit(from[1]), wide_unit(to[0]), wide_unit(to[1]));
                    mark_slots(corner[0] + from[0], corner[1] + from[1], corner[0] + to[0], corner[1] + to[1]);
                }
            }
        }
        if (ok) pour_far(beyond, wide_torus);
    }
    poured.clear();
    if (ok) read_tracks(dt);
    if (ok && own_) read_pressed(cx_, cz_, false);
    return ok;
}

// Tiles of the wide tracks with something new between two places (world metres): kept when they go out of reach.
void GroundMap::mark_slots(double x0, double z0, double x1, double z1)
{
    for (auto& row : slots_)
        for (Slot& t : row)
            t.pressed = t.pressed || (t.used && double(t.x + 1) * kTileSize > x0 && double(t.x) * kTileSize < x1 && double(t.z + 1) * kTileSize > z0 &&
                                      double(t.z) * kTileSize < z1);
}

bool GroundMap::clear_water()
{
    const GLfloat none[4] = {0, 0, 0, 0};
    for (GLuint t : water_) {
        if (!target(t, 0)) return false;
        glViewport(0, 0, kWaterCells, kWaterCells);
        glClearBufferfv(COLOR, 0, none);
    }
    return true;
}

// The map moved on: what came into it has no water (as own_).
void GroundMap::water_moved(double dx, double dz, bool whole, const float (&torus)[2])
{
    if (!water_[0] || water_left_ <= 0) return;
    if (whole) {
        water_left_ = 0;
        clear_water();
        return;
    }
    for (GLuint t : water_) {
        if (!target(t, 0)) return;
        glViewport(0, 0, kWaterCells, kWaterCells);
        glDisable(BLEND);
        glBindVertexArray(empty_vao_);
        glUseProgram(fill_);
        glUniform1f(u(fill_, "value"), 0);
        glUniform2fv(u(fill_, "torus"), 1, torus);
        auto empty = [&](float x0, float z0, float x1, float z1) {
            glUniform4f(u(fill_, "rect"), x0, z0, x1, z1);
            glDrawArraysInstanced(TRIANGLES, 0, 6, 4);
        };
        if (dx > 0) empty(float(1 - dx), 0, 1, 1);
        if (dx < 0) empty(0, 0, float(-dx), 1);
        if (dz > 0) empty(0, float(1 - dz), 1, 1);
        if (dz < 0) empty(0, 0, 1, float(-dz));
    }
}

// lo, hi: the part of the map with water in it, metres. False: there is none (or no more).
bool GroundMap::pour(double dt, double lying, double snowed, unsigned noise, const float (&torus)[2], double (&lo)[2], double (&hi)[2])
{
    if (poured.empty() && water_left_ <= 0) return false;
    if (!pour_ || !run_ || !melted_) return false;
    const double corner[2] = {double(cx_) * kCell - kSize * 0.5, double(cz_) * kCell - kSize * 0.5};
    if (!water_[0]) {
        for (GLuint& t : water_) t = make_texture(RGBA16F, kWaterCells, RGBA, FLOAT_TYPE, LINEAR, REPEAT);
        water_left_ = 0;
    }
    if (water_left_ <= 0 && !clear_water()) return false;
    // The part it is let run in: around what was poured, as far as water comes.
    // (heat alone stays where it is; what it melts runs a little)
    for (const MeltSpot& m : poured) {
        const double at[2] = {m.at.x, m.at.z}, kReach = m.water > 0 ? 14 : m.radius + 2;
        for (int k = 0; k < 2; ++k) {
            const bool first = water_left_ <= 0;
            water_lo_[k] = first ? at[k] - kReach : std::min(water_lo_[k], at[k] - kReach);
            water_hi_[k] = first ? at[k] + kReach : std::max(water_hi_[k], at[k] + kReach);
        }
        water_left_ = kWaterStays;
    }
    if (poured.empty()) water_left_ -= std::min(dt, 0.25);
    if (water_left_ <= 0) return false;
    constexpr double kWaterCell = kSize / kWaterCells;
    int part[4];
    for (int k = 0; k < 2; ++k) {
        part[k] = std::clamp(int(std::floor((water_lo_[k] - corner[k]) / kWaterCell)), 0, kWaterCells);
        part[2 + k] = std::clamp(int(std::ceil((water_hi_[k] - corner[k]) / kWaterCell)), 0, kWaterCells);
        lo[k] = part[k] * kWaterCell, hi[k] = part[2 + k] * kWaterCell;
    }
    if (part[0] >= part[2] || part[1] >= part[3]) return false; // (left behind)
    auto patch = [&](GLuint p, double x0, double z0, double x1, double z1) {
        glUniform4f(u(p, "rect"), float(std::clamp(x0 / kSize, 0.0, 1.0)), float(std::clamp(z0 / kSize, 0.0, 1.0)), float(std::clamp(x1 / kSize, 0.0, 1.0)), float(std::clamp(z1 / kSize, 0.0, 1.0)));
        glUniform2fv(u(p, "torus"), 1, torus);
        glDrawArraysInstanced(TRIANGLES, 0, 6, 4);
    };
    auto put = [&](GLuint p, int unit, const char* name, GLuint texture) {
        glActiveTexture(TEXTURE0 + unit);
        glBindTexture(TEXTURE_2D, texture);
        glUniform1i(u(p, name), unit);
    };
    glBindVertexArray(empty_vao_);
    if (!poured.empty()) {
        if (!target(water_[water_now_], 0)) return false;
        glViewport(0, 0, kWaterCells, kWaterCells);
        glEnable(BLEND);
        glBlendEquationSeparate(FUNC_ADD, FUNC_ADD);
        glBlendFuncSeparate(ONE, ONE, ONE, ONE);
        glUseProgram(pour_);
        put(pour_, 0, "ground", ground_);
        put(pour_, 1, "noise", noise);
        for (const MeltSpot& m : poured) {
            const double x = m.at.x - corner[0], z = m.at.z - corner[1], r = m.radius;
            glUniform4f(u(pour_, "spot"), float(x), float(z), float(m.at.y - ground_base_), m.radius);
            glUniform3f(u(pour_, "what"), m.water, m.heat, m.high);
            patch(pour_, x - r, z - r, x + r, z + r);
        }
    }
    // Small steps: water goes a cell a step at most.
    const int steps = std::clamp(int(std::lround(dt * 120)), 1, 6);
    water_dry_ += std::min(dt, 0.25) / 70;
    const double dry = water_dry_ >= 0.002 ? water_dry_ : 0; // (in amounts the texture can hold)
    water_dry_ -= dry;
    glDisable(BLEND);
    glUseProgram(run_);
    put(run_, 1, "ground", ground_);
    put(run_, 2, "tracks", tracks_);
    put(run_, 3, "lay", lay_);
    glUniform2i(u(run_, "start"), int(std::lround(torus[0] * kWaterCells)), int(std::lround(torus[1] * kWaterCells)));
    glUniform4i(u(run_, "part"), part[0], part[1], part[2], part[3]);
    glUniform1f(u(run_, "dt"), float(std::min(dt, 0.1) / steps));
    glUniform1f(u(run_, "lying"), float(lying));
    for (int i = 0; i < steps; ++i) {
        const int next = 1 - water_now_;
        if (!target(water_[next], 0)) return false;
        glViewport(0, 0, kWaterCells, kWaterCells);
        glUniform1f(u(run_, "dry"), i ? 0.0f : float(dry));
        glUniform1f(u(run_, "snowed"), i ? 0.0f : float(snowed));
        put(run_, 0, "water", water_[water_now_]);
        patch(run_, lo[0], lo[1], hi[0], hi[1]);
        water_now_ = next;
    }
    if (!target(tracks_, 0)) return false;
    if (own_) with_own(false);
    glViewport(0, 0, kSharpCells, kSharpCells);
    glEnable(BLEND);
    glBlendEquationSeparate(MAX_OP, MAX_OP);
    glUseProgram(melted_);
    put(melted_, 0, "water", water_[water_now_]);
    put(melted_, 1, "noise", noise);
    patch(melted_, lo[0], lo[1], hi[0], hi[1]);
    return true;
}

void GroundMap::pour_far(const std::vector<MeltSpot>& beyond, const float (&wide_torus)[2])
{
    if (!far_melt_) return;
    // Warmth comes in amounts too small for the wide tracks: a quarter of a second of it at once.
    for (const MeltSpot& m : beyond) {
        MeltSpot* same = nullptr;
        for (MeltSpot& k : far_heat_)
            if (len(k.at - m.at) < 0.4) same = &k;
        if (same) same->heat += m.heat;
        else if (far_heat_.size() < 256) far_heat_.push_back(m);
    }
    far_heat_due_ += 1;
    if (far_heat_.empty() || far_heat_due_ < 15) return;
    far_heat_due_ = 0;
    if (target(wide_tracks_, 0)) {
        glViewport(0, 0, kTrackCells, kTrackCells);
        glBindVertexArray(empty_vao_);
        glEnable(BLEND);
        glBlendEquationSeparate(FUNC_ADD, FUNC_ADD);
        glBlendFuncSeparate(ONE, ONE, ONE, ONE);
        glUseProgram(far_melt_);
        glUniform2fv(u(far_melt_, "torus"), 1, wide_torus);
        const double middle[2] = {double(cx_) * kCell, double(cz_) * kCell};
        for (const MeltSpot& m : far_heat_) {
            const double x = (m.at.x - middle[0]) / kWideSize + 0.5, z = (m.at.z - middle[1]) / kWideSize + 0.5, r = std::max(double(m.radius), 0.4) / kWideSize;
            if (x < r || z < r || x > 1 - r || z > 1 - r) continue;
            glUniform3f(u(far_melt_, "spot"), float(x), float(z), float(r));
            glUniform1f(u(far_melt_, "much"), std::min(m.heat, 1.0f));
            glUniform4f(u(far_melt_, "rect"), float(x - r), float(z - r), float(x + r), float(z + r));
            glDrawArraysInstanced(TRIANGLES, 0, 6, 4);
            mark_slots(m.at.x - m.radius, m.at.z - m.radius, m.at.x + m.radius, m.at.z + m.radius);
        }
        tracks_changed_ = true;
    }
    far_heat_.clear();
}

// The ground's heights for the game's threads, a little late and never waited for.
void GroundMap::take_heights()
{
    if (fence_) {
        const GLenum state = glClientWaitSync(fence_, 0, 0);
        if (state != ALREADY_SIGNALED && state != CONDITION_SATISFIED) return; // still on its way
        glBindBuffer(PIXEL_PACK_BUFFER, pack_);
        if (const void* data = glMapBufferRange(PIXEL_PACK_BUFFER, 0, kSmall * kSmall * 4, MAP_READ_BIT)) {
            std::lock_guard guard(lock_);
            coarse_.resize(size_t(kSmall) * kSmall);
            std::memcpy(coarse_.data(), data, kSmall * kSmall * 4);
            size_t known = 0;
            for (float& d : coarse_) {
                known += d < 1;
                d = d >= 1 ? -1e6f : float(fence_base_ - double(d) * kGroundRange);
            }
            land_ = float(double(known) / double(coarse_.size()));
            coarse_cx_ = fence_cx_, coarse_cz_ = fence_cz_;
            glUnmapBuffer(PIXEL_PACK_BUFFER);
        }
        glBindBuffer(PIXEL_PACK_BUFFER, 0);
        glDeleteSync(fence_);
        fence_ = nullptr;
    }
}

void GroundMap::read_back()
{
    take_heights();
    if (fence_) return;
    glDisable(DEPTH_TEST);
    glDisable(BLEND);
    glFramebufferTexture2D(DRAW_FRAMEBUFFER, DEPTH_ATTACHMENT, TEXTURE_2D, 0, 0);
    glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, small_, 0);
    const GLenum buffers[1] = {COLOR_ATTACHMENT0};
    glDrawBuffers(1, buffers);
    glViewport(0, 0, kSmall, kSmall);
    glUseProgram(shrink_);
    glActiveTexture(TEXTURE0);
    glBindTexture(TEXTURE_2D, ground_);
    glUniform1i(u(shrink_, "ground"), 0);
    glBindVertexArray(empty_vao_);
    glDrawArrays(TRIANGLES, 0, 3);
    glBindFramebuffer(READ_FRAMEBUFFER, fb_);
    glReadBuffer(COLOR_ATTACHMENT0);
    glBindBuffer(PIXEL_PACK_BUFFER, pack_);
    glReadPixels(0, 0, kSmall, kSmall, RED, FLOAT_TYPE, nullptr);
    glBindBuffer(PIXEL_PACK_BUFFER, 0);
    fence_ = glFenceSync(SYNC_GPU_COMMANDS_COMPLETE, 0);
    fence_cx_ = cx_, fence_cz_ = cz_, fence_base_ = ground_base_;
}

// The patterns' starts at the map's corner, in double: the same place always gets the same snow.
void GroundMap::lay_start(long long cx, long long cz, float (&at)[3][2])
{
    static constexpr double kTurn[3][2] = {{0.9211, 0.3894}, {0.5403, -0.8415}, {-0.2272, -0.9738}}, kTile[3] = {131.0, 43.0, 13.7};
    const double x = double(cx) * kCell - kSize * 0.5, z = double(cz) * kCell - kSize * 0.5;
    for (int i = 0; i < 3; ++i) {
        at[i][0] = float(wrap((kTurn[i][0] * x - kTurn[i][1] * z) / kTile[i], 1));
        at[i][1] = float(wrap((kTurn[i][1] * x + kTurn[i][0] * z) / kTile[i], 1));
    }
}

MapView GroundMap::view(V3 eye) const
{
    MapView v;
    if (!valid_ || off_) return v;
    v.ground = ground_, v.tracks = tracks_, v.lay = lay_, v.movers = have_movers_ ? movers_tex_ : 0;
    v.eye[0] = float((eye.x - double(cx_) * kCell) / kSize + 0.5), v.eye[1] = float((eye.z - double(cz_) * kCell) / kSize + 0.5);
    v.torus[0] = float(wrap(double(cx_), kCells) / kCells), v.torus[1] = float(wrap(double(cz_), kCells) / kCells);
    v.far_ground = far_valid_ ? far_ : 0;
    v.wide_tracks = wide_tracks_;
    v.distant = distant_valid_ ? distant_ : 0;
    v.distant_eye[0] = float((eye.x - double(cx_) * kCell) / kDistantSize + 0.5), v.distant_eye[1] = float((eye.z - double(cz_) * kCell) / kDistantSize + 0.5);
    v.distant_torus[0] = float(wrap(double(cx_) * kCell, kDistantSize) / kDistantSize), v.distant_torus[1] = float(wrap(double(cz_) * kCell, kDistantSize) / kDistantSize);
    v.water = water_left_ > 0 ? water_[water_now_] : 0;
    v.wide_eye[0] = float((eye.x - double(cx_) * kCell) / kWideSize + 0.5), v.wide_eye[1] = float((eye.z - double(cz_) * kCell) / kWideSize + 0.5);
    v.wide_torus[0] = float(wrap(double(cx_) * kCell, kWideSize) / kWideSize), v.wide_torus[1] = float(wrap(double(cz_) * kCell, kWideSize) / kWideSize);
    v.far_eye[0] = float((eye.x - double(far_cx_) * kCell) / kFarSize + 0.5), v.far_eye[1] = float((eye.z - double(far_cz_) * kCell) / kFarSize + 0.5);
    v.far_top = float(far_base_ - eye.y);
    lay_start(cx_, cz_, v.lay_at);
    v.ground_top = float(ground_base_ - eye.y);
    v.movers_at = float(movers_base_ - eye.y);
    return v;
}

// Where the snow is gone, for the game's threads: some times a second, never waited for.
void GroundMap::read_tracks(double dt)
{
    tracks_age_ += dt;
    if (tracks_fence_) {
        const GLenum state = glClientWaitSync(tracks_fence_, 0, 0);
        if (state != ALREADY_SIGNALED && state != CONDITION_SATISFIED) return;
        glBindBuffer(PIXEL_PACK_BUFFER, pack_tracks_);
        if (const void* data = glMapBufferRange(PIXEL_PACK_BUFFER, 0, kSmall * kSmall, MAP_READ_BIT)) {
            std::lock_guard guard(lock_);
            coarse_tracks_.resize(size_t(kSmall) * kSmall);
            std::memcpy(coarse_tracks_.data(), data, kSmall * kSmall);
            coarse_tracks_cx_ = tracks_cx_, coarse_tracks_cz_ = tracks_cz_;
            glUnmapBuffer(PIXEL_PACK_BUFFER);
        }
        glBindBuffer(PIXEL_PACK_BUFFER, 0);
        glDeleteSync(tracks_fence_);
        tracks_fence_ = nullptr;
    }
    if (!tracks_changed_ || tracks_age_ < 0.15) return;
    tracks_changed_ = false, tracks_age_ = 0;
    if (!target(small_tracks_, 0)) return;
    GLint row = 0, align = 4;
    glGetIntegerv(PACK_ROW_LENGTH, &row);
    glGetIntegerv(PACK_ALIGNMENT, &align);
    glPixelStorei(PACK_ROW_LENGTH, 0);
    glPixelStorei(PACK_ALIGNMENT, 1);
    glDisable(BLEND);
    glViewport(0, 0, kSmall, kSmall);
    glUseProgram(shrink_tracks_);
    glActiveTexture(TEXTURE0);
    glBindTexture(TEXTURE_2D, tracks_);
    glUniform1i(u(shrink_tracks_, "tracks"), 0);
    glUniform2f(u(shrink_tracks_, "torus"), float(wrap(double(cx_), kCells) / kCells), float(wrap(double(cz_), kCells) / kCells));
    glBindVertexArray(empty_vao_);
    glDrawArrays(TRIANGLES, 0, 3);
    glBindFramebuffer(READ_FRAMEBUFFER, fb_);
    glReadBuffer(COLOR_ATTACHMENT0);
    glBindBuffer(PIXEL_PACK_BUFFER, pack_tracks_);
    glReadPixels(0, 0, kSmall, kSmall, RED, UNSIGNED_BYTE, nullptr);
    glBindBuffer(PIXEL_PACK_BUFFER, 0);
    glPixelStorei(PACK_ROW_LENGTH, row);
    glPixelStorei(PACK_ALIGNMENT, align);
    tracks_fence_ = glFenceSync(SYNC_GPU_COMMANDS_COMPLETE, 0);
    tracks_cx_ = cx_, tracks_cz_ = cz_;
}

void Movers::set_works(const MeshDraw& d, uint32_t part, bool works, bool thin)
{
    if (const auto it = meshes_.find(key(d)); it != meshes_.end())
        for (Pose& p : it->second.now) if (!part || p.part == part) p.works = works, p.thin = thin;
}

void Movers::set_link(const MeshDraw& d)
{
    if (const auto it = meshes_.find(key(d)); it != meshes_.end()) it->second.link = true;
}

void Movers::set_glides(const MeshDraw& d, uint32_t part, bool glides)
{
    if (const auto it = meshes_.find(key(d)); it != meshes_.end())
        for (Pose& p : it->second.now) if (!part || p.part == part) p.glides = glides;
}

Movers::State Movers::state(const MeshDraw& d, const V3* at) const
{
    State s;
    const auto it = meshes_.find(key(d));
    if (it == meshes_.end()) return s;
    const Mesh& m = it->second;
    s.speed = m.speed, s.spin = len(m.spin), s.rolled = len(m.rolled), s.mover = m.mover, s.roller = m.roller, s.rolling = m.rolling;
    s.turns = m.spin, s.whirl = m.whirl, s.drags = m.drags, s.came = m.came;
    if (!at) return s;
    // (two of one make, each going or turning its own way, are nothing on the average. Asked for in the order they are drawn, mostly: the
    // next one is looked at first)
    const Pose* mine = nullptr;
    double best = 2;
    const size_t n = m.now.size();
    for (size_t k = 0; k < n && best > 0.004; ++k) {
        const Pose& p = m.now[(m.asked + 1 + k) % n];
        const double away = std::max({std::fabs(p.at[0] + p.speed.x * since_ - at->x), std::fabs(p.at[1] + p.speed.y * since_ - at->y), std::fabs(p.at[2] + p.speed.z * since_ - at->z)});
        if (away < best) best = away, mine = &p;
    }
    if (mine) m.asked = size_t(mine - m.now.data()), s.speed = mine->speed, s.whirl = mine->whirl, s.drags = mine->drags, s.part = mine->part;
    return s;
}

const char* why_track(const TrackReport::Part& p)
{
    // (what is pressed right now is only known a moment later: just behind counts as much)
    const double left = std::max(p.track, p.behind);
    if (!p.mover) return "doesn't count as moving";
    if (!p.ground) return "no ground in the map here";
    if (p.gap > 90) return "not in the map";
    if (p.gap > (p.wheel ? 0.25 : 0.15)) return "too high over the ground";
    if (p.gap < -1.5) return "too deep in the ground";
    if (left >= (p.wheel ? 0.3 : 0.75)) return p.wheel ? "leaves a track" : "clears";
    if (p.speed < 0.08) return "stands still";
    if (!p.wheel && !p.scrapes) return p.rolling || p.roller ? "counts as turning, not sliding" : "doesn't count as sliding";
    return "touches the ground but leaves nothing";
}

void GroundMap::report(const std::vector<MeshDraw>& draws, V3 offset, V3 eye, TrackReport& r)
{
    r = {};
    r.frames = std::exchange(frames_, 0), r.redraws = std::exchange(redraws_, 0), r.jumps = std::exchange(jumps_, 0);
    r.presses = std::exchange(presses_, 0), r.shifts = movers_.take_shifts(), r.changes = movers_.take_changes();
    r.land = land_, r.map_off = std::hypot(eye.x - double(cx_) * kCell, eye.z - double(cz_) * kCell);
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (gaps_fence_) {
        const GLenum state = glClientWaitSync(gaps_fence_, 0, 0);
        if (state == ALREADY_SIGNALED || state == CONDITION_SATISFIED) {
            glBindBuffer(PIXEL_PACK_BUFFER, pack_gaps_);
            if (const void* data = glMapBufferRange(PIXEL_PACK_BUFFER, 0, kSmall * kSmall * 16, MAP_READ_BIT)) {
                coarse_gaps_.resize(size_t(kSmall) * kSmall * 4);
                std::memcpy(coarse_gaps_.data(), data, coarse_gaps_.size() * 4);
                coarse_gaps_cx_ = gaps_cx_, coarse_gaps_cz_ = gaps_cz_, coarse_gaps_at_ = gaps_at_;
                glUnmapBuffer(PIXEL_PACK_BUFFER);
                r.fresh = true;
            }
            glBindBuffer(PIXEL_PACK_BUFFER, 0);
            glDeleteSync(gaps_fence_);
            gaps_fence_ = nullptr;
        }
    }
    if (!gaps_fence_ && gaps_drawn_) {
        GLint read = 0, buffer = 0;
        glGetIntegerv(READ_FRAMEBUFFER_BINDING, &read);
        glGetIntegerv(PIXEL_PACK_BUFFER_BINDING, &buffer);
        glBindFramebuffer(READ_FRAMEBUFFER, fb_);
        glFramebufferTexture2D(READ_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, small_gaps_, 0);
        glReadBuffer(COLOR_ATTACHMENT0);
        glBindBuffer(PIXEL_PACK_BUFFER, pack_gaps_);
        glReadPixels(0, 0, kSmall, kSmall, RGBA, FLOAT_TYPE, nullptr);
        glFramebufferTexture2D(READ_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, 0, 0);
        glBindBuffer(PIXEL_PACK_BUFFER, GLuint(buffer));
        glBindFramebuffer(READ_FRAMEBUFFER, GLuint(read));
        gaps_fence_ = glFenceSync(SYNC_GPU_COMMANDS_COMPLETE, 0);
        gaps_cx_ = cx_, gaps_cz_ = cz_, gaps_at_ = now;
    }
    if (mover_.size() != draws.size() || ways_.size() != draws.size()) return;
    const double cell = kSize / kSmall;
    auto track_at = [&](V3 at) {
        std::lock_guard guard(lock_);
        const int x = int(std::floor((at.x - double(coarse_tracks_cx_) * kCell + kSize * 0.5) / cell)), z = int(std::floor((at.z - double(coarse_tracks_cz_) * kCell + kSize * 0.5) / cell));
        int most = 0; // (with the squares beside it: something narrow may lie between two)
        for (int dz = -1; dz <= 1 && !coarse_tracks_.empty(); ++dz)
            for (int dx = -1; dx <= 1; ++dx)
                if (x + dx >= 0 && z + dz >= 0 && x + dx < kSmall && z + dz < kSmall) most = std::max(most, int(coarse_tracks_[size_t(z + dz) * kSmall + size_t(x + dx)]));
        return most / 255.0;
    };
    // The lowest over the ground within `reach` cells.
    auto gap_at = [&](V3 at, int channel, int reach, V3* where = nullptr) {
        double low = 99;
        if (coarse_gaps_.empty()) return low;
        const int cx = int(std::floor((at.x - double(coarse_gaps_cx_) * kCell + kSize * 0.5) / cell)), cz = int(std::floor((at.z - double(coarse_gaps_cz_) * kCell + kSize * 0.5) / cell));
        for (int z = std::max(cz - reach, 0); z <= std::min(cz + reach, kSmall - 1); ++z)
            for (int x = std::max(cx - reach, 0); x <= std::min(cx + reach, kSmall - 1); ++x)
                if (const double g = coarse_gaps_[(size_t(z) * kSmall + x) * 4 + size_t(channel)]; g < low) {
                    low = g;
                    if (where) *where = {double(coarse_gaps_cx_) * kCell - kSize * 0.5 + (x + 0.5) * cell, at.y, double(coarse_gaps_cz_) * kCell - kSize * 0.5 + (z + 0.5) * cell};
                }
        return low;
    };
    struct Candidate { size_t draw; double y; };
    std::vector<Candidate> wheels, others;
    r.meshes = int(draws.size());
    for (size_t i = 0; i < draws.size(); ++i) {
        const Movers::State s = movers_.state(draws[i]);
        r.stand += mover_[i] == Movers::stands, r.move += mover_[i] != Movers::stands, r.wheels += mover_[i] == Movers::rolls, r.scrape += ways_[i].scrapes;
        if (mover_[i] == Movers::moves) r.slow += len(s.speed) <= 0.08, r.turning += s.rolling;
        const V3 at = V3{draws[i].world[12], draws[i].world[13], draws[i].world[14]} - offset;
        if (!mover_[i] || std::hypot(at.x - eye.x, at.z - eye.z) > 34) continue;
        (s.roller || s.rolling ? wheels : others).push_back({i, at.y});
    }
    auto add = [&](size_t draw, bool wheel, V3 at, double gap) {
        const Movers::State s = movers_.state(draws[draw]);
        TrackReport::Part p;
        p.wheel = wheel, p.mesh = draws[draw].vertices, p.at = at, p.gap = gap;
        p.speed = len(s.speed), p.spin = s.spin, p.rolled = s.rolled, p.mover = mover_[draw] != Movers::stands, p.roller = s.roller, p.rolling = s.rolling;
        p.scrapes = ways_[draw].scrapes;
        double y = 0;
        p.ground = height(at, y);
        // (a second behind, but never past the edge of the map)
        p.track = track_at(at), p.behind = track_at(at - s.speed * std::min(1.0, 12 / std::max(p.speed, 1e-3)));
        p.why = why_track(p);
        r.parts.push_back(p);
    };
    std::sort(wheels.begin(), wheels.end(), [](const Candidate& a, const Candidate& b) { return a.y < b.y; });
    for (size_t i = 0; i < wheels.size() && i < 8; ++i) {
        const MeshDraw& d = draws[wheels[i].draw];
        const V3 at = V3{d.world[12], d.world[13], d.world[14]} - offset;
        // (the map of the gaps is from a moment ago)
        add(wheels[i].draw, true, at, gap_at(at - movers_.state(d).speed * (now - coarse_gaps_at_), 0, 3));
    }
    // What doesn't roll: the three lowest places at least two metres apart, each with the part whose middle is nearest.
    std::vector<V3> places;
    for (int n = 0; n < 3 && !others.empty() && !coarse_gaps_.empty(); ++n) {
        double low = 99;
        V3 at;
        for (int z = 0; z < kSmall; ++z)
            for (int x = 0; x < kSmall; ++x) {
                const float* g = &coarse_gaps_[(size_t(z) * kSmall + x) * 4];
                if (g[2] >= low || g[0] < g[2] + 0.02f) continue; // (a wheel is what is lowest here)
                const V3 p = {double(coarse_gaps_cx_) * kCell - kSize * 0.5 + (x + 0.5) * cell, 0, double(coarse_gaps_cz_) * kCell - kSize * 0.5 + (z + 0.5) * cell};
                bool apart = true;
                for (const V3& q : places) apart = apart && std::hypot(p.x - q.x, p.z - q.z) > 2;
                if (apart) low = g[2], at = p;
            }
        if (low > 90) break;
        places.push_back(at);
        size_t best = others[0].draw;
        double nearest = 1e9;
        for (const Candidate& c : others) {
            const double d = std::hypot(double(draws[c.draw].world[12]) - offset.x - at.x, double(draws[c.draw].world[14]) - offset.z - at.z);
            if (d < nearest) nearest = d, best = c.draw;
        }
        double y = 0;
        at.y = height(at, y) ? y + low : eye.y;
        add(best, false, at, low);
    }
}

double GroundMap::pressed(V3 at) const
{
    std::lock_guard guard(lock_);
    if (coarse_tracks_.empty()) return 0;
    const double cell = kSize / kSmall;
    const int x = int(std::floor((at.x - double(coarse_tracks_cx_) * kCell + kSize * 0.5) / cell));
    const int z = int(std::floor((at.z - double(coarse_tracks_cz_) * kCell + kSize * 0.5) / cell));
    return x >= 0 && z >= 0 && x < kSmall && z < kSmall ? coarse_tracks_[size_t(z) * kSmall + size_t(x)] / 255.0 : 0;
}

bool GroundMap::cleared(V3 at) const
{
    std::lock_guard guard(lock_);
    if (coarse_tracks_.empty()) return false;
    const double cell = kSize / kSmall;
    const int x = int(std::floor((at.x - double(coarse_tracks_cx_) * kCell + kSize * 0.5) / cell));
    const int z = int(std::floor((at.z - double(coarse_tracks_cz_) * kCell + kSize * 0.5) / cell));
    // (wheels leave 0.6 at most, feet 0.42: that is packed snow, and sounds like it)
    return x >= 0 && z >= 0 && x < kSmall && z < kSmall && coarse_tracks_[size_t(z) * kSmall + x] > 0.74 * 255;
}

bool GroundMap::lane(V3 at) const
{
    std::lock_guard guard(lock_);
    if (coarse_tracks_.empty()) return false;
    const double cell = kSize / kSmall;
    const int x = int(std::floor((at.x - double(coarse_tracks_cx_) * kCell + kSize * 0.5) / cell));
    const int z = int(std::floor((at.z - double(coarse_tracks_cz_) * kCell + kSize * 0.5) / cell));
    return looks_clear(coarse_tracks_.data(), kSmall, x, z);
}

int GroundMap::snow_seen(V3 at) const
{
    {
        std::lock_guard guard(lock_);
        if (coarse_.empty()) return -1;
        const double cell = kSize / kSmall, x = (at.x - double(coarse_cx_) * kCell + kSize * 0.5) / cell, z = (at.z - double(coarse_cz_) * kCell + kSize * 0.5) / cell;
        if (!(x >= 0 && z >= 0 && x < kSmall && z < kSmall)) return -1;
    }
    double y = 0;
    if (at.y < 0.3 || !height(at, y)) return 0; // (the sea; nothing stands there)
    return at.y - y > -0.6 && at.y - y < 0.45 && !lane(at);
}

bool GroundMap::height(V3 at, double& y) const
{
    std::lock_guard guard(lock_);
    if (coarse_.empty()) return false;
    const double cell = kSize / kSmall;
    const int x = int(std::floor((at.x - double(coarse_cx_) * kCell + kSize * 0.5) / cell));
    const int z = int(std::floor((at.z - double(coarse_cz_) * kCell + kSize * 0.5) / cell));
    if (x < 0 || z < 0 || x >= kSmall || z >= kSmall) return false;
    y = coarse_[size_t(z) * kSmall + x];
    if (y < -1e5) return false;
    // Smoothly between the squares' middles where the ground goes on evenly.
    const double fx = (at.x - double(coarse_cx_) * kCell + kSize * 0.5) / cell - 0.5, fz = (at.z - double(coarse_cz_) * kCell + kSize * 0.5) / cell - 0.5;
    const int x0 = int(std::floor(fx)), z0 = int(std::floor(fz));
    if (x0 >= 0 && z0 >= 0 && x0 + 1 < kSmall && z0 + 1 < kSmall) {
        const double a = coarse_[size_t(z0) * kSmall + x0], b = coarse_[size_t(z0) * kSmall + x0 + 1], c = coarse_[size_t(z0 + 1) * kSmall + x0],
                     d = coarse_[size_t(z0 + 1) * kSmall + x0 + 1], u = fx - x0, v = fz - z0;
        // (a slope goes on as it does here, to one side at least; a wall or a step doesn't)
        const auto goes_on = [&](double rise, int dx, int dz) {
            const double much = std::fabs(rise);
            if (much < 0.4) return true;
            const auto next = [&](int k) {
                const int i = x0 + dx * k, j = z0 + dz * k;
                if (i < 0 || j < 0 || i + dx >= kSmall || j + dz >= kSmall) return false;
                return std::fabs(double(coarse_[size_t(j + dz) * kSmall + size_t(i + dx)]) - coarse_[size_t(j) * kSmall + size_t(i)] - rise) < 0.10 + 0.15 * much;
            };
            return much < 0.8 && (next(-1) || next(1));
        };
        const double most = std::max({a, b, c, d}) - std::min({a, b, c, d});
        if (most < 0.4 || (most < 1.1 && std::fabs(a + d - b - c) < 0.15 && goes_on(b - a, 1, 0) && goes_on(c - a, 0, 1))) y = (a * (1 - u) + b * u) * (1 - v) + (c * (1 - u) + d * u) * v;
    }
    return true;
}

bool GroundMap::open_ground(V3 at) const
{
    double y = 0;
    if (at.y < 0.3 || !height(at, y)) return false;
    return at.y - y > -0.6 && at.y - y < 1.5; // feet on it, or the body's middle above it
}

void set_depth(unsigned p, const MapView& v, unsigned noise, int unit)
{
    glActiveTexture(TEXTURE0 + unit);
    glBindTexture(TEXTURE_2D, noise);
    glUniform1i(u(p, "depth_noise"), unit);
    glUniform2fv(u(p, "lay_at"), 3, &v.lay_at[0][0]);
}

void set_water(unsigned p, const MapView& v, int unit)
{
    glActiveTexture(TEXTURE0 + unit);
    glBindTexture(TEXTURE_2D, v.water);
    glUniform1i(u(p, "map_water"), unit);
    glUniform1i(u(p, "use_water"), v.water ? 1 : 0);
}

void set_wide_tracks(unsigned p, const MapView& v, int unit)
{
    glActiveTexture(TEXTURE0 + unit);
    glBindTexture(TEXTURE_2D, v.wide_tracks);
    glUniform1i(u(p, "wide_tracks"), unit);
    glUniform4f(u(p, "wide_at"), v.wide_eye[0], v.wide_eye[1], v.wide_torus[0], v.wide_torus[1]);
}

void set_distant_tracks(unsigned p, const MapView& v, int unit)
{
    glActiveTexture(TEXTURE0 + unit);
    glBindTexture(TEXTURE_2D, v.distant);
    glUniform1i(u(p, "distant_tracks"), unit);
    glUniform1i(u(p, "use_distant"), v.distant ? 1 : 0);
    glUniform4f(u(p, "distant_at"), v.distant_eye[0], v.distant_eye[1], v.distant_torus[0], v.distant_torus[1]);
}

void set_map(unsigned p, const MapView& v, int first, int far_unit)
{
    glActiveTexture(TEXTURE0 + far_unit);
    glBindTexture(TEXTURE_2D, v.far_ground);
    glUniform1i(u(p, "map_far"), far_unit);
    glUniform1i(u(p, "use_far"), v.far_ground ? 1 : 0);
    glUniform3f(u(p, "map_far_eye"), v.far_eye[0], v.far_eye[1], v.far_top);
    const GLuint textures[3] = {v.ground, v.movers, v.tracks};
    const char* names[3] = {"map_ground", "map_movers", "map_tracks"};
    for (int i = 0; i < 3; ++i) {
        glActiveTexture(TEXTURE0 + first + i);
        glBindTexture(TEXTURE_2D, textures[i]);
        glUniform1i(u(p, names[i]), first + i);
    }
    glUniform1i(u(p, "use_map"), v.ground ? 1 : 0);
    glUniform1i(u(p, "use_movers"), v.movers ? 1 : 0);
    glUniform4f(u(p, "map_eye"), v.eye[0], v.eye[1], v.torus[0], v.torus[1]);
    glUniform2f(u(p, "map_heights"), v.ground_top, v.movers_at);
}

} // namespace xmas
