// Christmas Spirit: the banks and heaps that lie, drawn (see snow_pile_view.h).
#include "snow_pile_view.h"

#include "snow_gl.h"
#include "snow_pile_shaders.h"
#include "snow_shaders.h"
#include "snow_spray.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>

namespace xmas {
using namespace gl;

namespace {
constexpr GLenum kRG32F = 0x8230;
constexpr int kBlocksRow = 256, kBlocksRows = 24, kMostBlocks = kBlocksRow * kBlocksRows, kMostSteps = 24;
constexpr size_t kRow = 12;            // numbers for a block
GLint u(GLuint p, const char* name) { return uniform_at(p, name); }

// The game's own way of handing pixels over, put back.
class Unpacking {
public:
    Unpacking()
    {
        glGetIntegerv(PIXEL_UNPACK_BUFFER_BINDING, &buffer_);
        for (int i = 0; i < 4; ++i) glGetIntegerv(kWhat[i], &was_[i]);
        if (buffer_) glBindBuffer(PIXEL_UNPACK_BUFFER, 0);
        for (int i = 0; i < 4; ++i) glPixelStorei(kWhat[i], i ? 0 : 4);
    }
    ~Unpacking()
    {
        for (int i = 0; i < 4; ++i) glPixelStorei(kWhat[i], was_[i]);
        if (buffer_) glBindBuffer(PIXEL_UNPACK_BUFFER, GLuint(buffer_));
    }
    Unpacking(const Unpacking&) = delete;
    Unpacking& operator=(const Unpacking&) = delete;

private:
    static constexpr GLenum kWhat[4] = {UNPACK_ALIGNMENT, UNPACK_ROW_LENGTH, UNPACK_SKIP_ROWS, UNPACK_SKIP_PIXELS};
    GLint buffer_ = 0, was_[4] = {};
};

// How much of a step is here: 1 in it, less than 0 on its rim. (middle of the sole from the eye, half its length; its way (x, z), half its width)
#define XMAS_STEPS R"(
uniform int steps;
uniform vec4 step_place[24], step_way[24];
float step_at(vec3 p) {
    float most = 0.0, rim = 0.0;
    for (int i = 0; i < steps; ++i) {
        vec2 d = p.xz - step_place[i].xz, w = step_way[i].xy, q = abs(vec2(dot(d, w) / step_place[i].w, (d.x * w.y - d.y * w.x) / step_way[i].z));
        float r = max(q.x, q.y) > 3.0 ? 3.0 : pow(q.x * q.x * q.x + q.y * q.y * q.y, 0.3333);
        most = max(most, 1.0 - smoothstep(0.92, 1.22, r));
        rim = max(rim, smoothstep(1.1, 1.5, r) * (1.0 - smoothstep(1.5, 2.3, r)));
    }
    return most > 0.0 ? most : -rim;
}
)"

// The heights, as the corners of what is drawn and as its shading see them. A block: 16 x 16 cells of a tile.
#define XMAS_HEIGHTS R"(
uniform sampler2D heights;           // snow over the ground, ground over the tile's level
uniform float metres, lies;          // a cell; how much of all snow lies
)"
constexpr const char* kPlaces = "#version 330 core\n" XMAS_MAP XMAS_LUMPS XMAS_STEPS XMAS_CORNER XMAS_HEIGHTS R"(
uniform vec4 c0;
uniform mat4 vp3;
uniform sampler2D blocks;
uniform int first;
uniform vec3 world;                  // the camera: x and z wrapped, y over the sea
out vec3 stuff, from_eye, normal;
out float hollow;
out vec2 light;                      // how much gets there past what lies around: of the sky's; of the sun's
flat out int stepped;
uniform vec4 sun;                    // the way to it (flat, one long), how it rises along that; how much stronger than the sky it is
vec4 slot;                           // how far the heights are this tile's
float much;                          // how much of them there is now
float high_at(vec2 t) { return textureLod(heights, clamp(t, slot.xy, slot.zw) / vec2(textureSize(heights, 0)), 0.0).r * much; }
vec2 light_at(vec2 at, float tall) {
    float closed = 0.0, past = 1.0;
    for (int i = 0; i < 12; ++i) {
        float a = float(i) * 0.5236 + 0.3, r = i % 3 == 0 ? 0.10 : i % 3 == 1 ? 0.24 : 0.52;
        closed += clamp((high_at(at + vec2(cos(a), sin(a)) * r / metres) - tall) / r, 0.0, 1.4);
    }
    for (float d = 0.06; d < 0.86; d *= 1.55) past = min(past, 1.0 - clamp((high_at(at + sun.xy * d / metres) - tall - d * sun.z) / (0.02 + d * 0.16), 0.0, 1.0));
    return vec2(1.0 / (1.0 + closed * 0.20), past);
}
vec2 smoothly(vec2 at) {             // a cubic spline through the cells, from four looks
    vec2 size = vec2(textureSize(heights, 0)), p = at - 0.5, f = fract(p), i = p - f, f2 = f * f, f3 = f2 * f;
    vec2 w0 = (1.0 - 3.0 * f + 3.0 * f2 - f3) / 6.0, w1 = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0, w3 = f3 / 6.0, w2 = 1.0 - w0 - w1 - w3;
    vec2 g0 = w0 + w1, g1 = w2 + w3, a = (i - 0.5 + w1 / g0) / size, b = (i + 1.5 + w3 / g1) / size;
    return (textureLod(heights, a, 0.0).rg * g0.x + textureLod(heights, vec2(b.x, a.y), 0.0).rg * g1.x) * g0.y +
           (textureLod(heights, vec2(a.x, b.y), 0.0).rg * g0.x + textureLod(heights, b, 0.0).rg * g1.x) * g1.y;
}
vec4 b0, b1, b2;                     // the block: its corner from the eye, whether somebody stepped in it; where it is in the texture; which it is
void block(int n) {
    ivec2 look = ivec2(n % 256 * 3, n / 256);
    b0 = texelFetch(blocks, look, 0), b1 = texelFetch(blocks, look + ivec2(1, 0), 0), b2 = texelFetch(blocks, look + ivec2(2, 0), 0);
    stepped = b0.w > 0.0 ? 1 : 0;
    slot = vec4(b1.zw + 0.5, b1.zw + b2.z - 0.5), much = lies * b2.w;
}
// The ground's height as the snow map has it, evenly between its places: a corner of ours lies just between four of them, and by which one is
// nearest it would be another every frame (on a slope that is centimetres: thin snow blinks). At an edge: the one that is nearest to y.
float height_in(sampler2D map, float top, float across, vec2 uv, float y) { // across: one of its places, metres
    vec2 t = floor((uv * vec2(textureSize(map, 0)) - 0.5) * 32.0 + 0.5) / 32.0, f = fract(t); // (corners lie just on its places' borders: the same side of them in every frame)
    ivec2 c = ivec2(floor(t));
    vec4 g = vec4(texelFetch(map, c, 0).r, texelFetch(map, c + ivec2(1, 0), 0).r, texelFetch(map, c + ivec2(0, 1), 0).r, texelFetch(map, c + ivec2(1, 1), 0).r);
    g = mix(top - g * MAP_RANGE, vec4(-1e5), greaterThanEqual(g, vec4(1.0)));
    if (max(max(g.x, g.y), max(g.z, g.w)) - min(min(g.x, g.y), min(g.z, g.w)) < 0.22) return mix(mix(g.x, g.y, f.x), mix(g.z, g.w, f.x), f.y);
    vec4 d = abs(g - y);
    float least = min(min(d.x, d.y), min(d.z, d.w));
    int k = d.x == least ? 0 : d.y == least ? 1 : d.z == least ? 2 : 3;
    // Half way up the face of a wall (steeper than 72 degrees, higher on one side and lower on the other): nothing lies there.
    c += ivec2(k & 1, k >> 1);
    vec4 round_ = top - MAP_RANGE * vec4(texelFetch(map, c + ivec2(1, 0), 0).r, texelFetch(map, c - ivec2(1, 0), 0).r, texelFetch(map, c + ivec2(0, 1), 0).r, texelFetch(map, c - ivec2(0, 1), 0).r) - g[k];
    vec2 steep = abs(round_.xz - round_.yw);
    if ((round_.x * round_.y < 0.0 && steep.x > 6.0 * across && min(abs(round_.x), abs(round_.y)) > across) || (round_.z * round_.w < 0.0 && steep.y > 6.0 * across && min(abs(round_.z), abs(round_.w)) > across)) return -1e6;
    return g[k];
}
float bottom;                        // the ground there, as it was found for the last point asked for
bool under;                          // ... what the map has there is well above it: a roof, or it is in the ground
bool held;                           // the last point asked for has ground under it (else it is beyond an edge: nothing lies there)
bool seen;                           // ... and lies on the ground as the map has it: else there is only what the tile noted (beyond the map, under a roof)
vec3 on_ground(vec2 cell, float over) { // over: the ground's height there, over the tile's level
    held = true, under = false, seen = false;
    vec3 p = vec3(b0.x + cell.x * metres, b0.y + over, b0.z + cell.y * metres);
    bottom = p.y;
    // On the ground as the snow map has it, where that is this ground (not a roof over it).
    vec2 uv = map_uv(p);
    if (use_map != 0 && all(greaterThan(uv, vec2(0.01))) && all(lessThan(uv, vec2(0.99)))) {
        float g = height_in(map_ground, map_heights.x, 0.035, uv, p.y);
        if (g < p.y + 0.35 && g > p.y - 0.5) p.y = bottom = g, seen = true;
        else held = p.y - g < 0.5, under = held;
    } else if (use_far != 0) {       // farther off: nothing hangs over the ground there either, by the coarse map (28 cm a place; as far as piles are drawn)
        uv = map_far_eye.xy + p.xz / 286.72;
        if (all(greaterThan(uv, vec2(0.004))) && all(lessThan(uv, vec2(0.996)))) {
            float g = height_in(map_far, map_far_eye.z, 0.28, uv, p.y);
            held = g > -9e5 && (g < -9e4 || p.y - g < 0.8); // (nothing known there: as noted)
        }
    }
    return p;
}
vec3 ground_point(vec2 cell, out float high) {
    vec2 v = smoothly(b1.xy + cell);
    high = max(v.x, 0.0) * much;
    return on_ground(cell, v.y);
}
// Whether the tile's own ground goes from the top of a wall to its foot there: no slope is as steep.
bool on_a_wall(vec2 cell) {
    vec2 size = vec2(textureSize(heights, 0)), at = b1.xy + cell;
    float x = textureLod(heights, (at + vec2(1.0, 0.0)) / size, 0.0).g - textureLod(heights, (at - vec2(1.0, 0.0)) / size, 0.0).g;
    float z = textureLod(heights, (at + vec2(0.0, 1.0)) / size, 0.0).g - textureLod(heights, (at - vec2(0.0, 1.0)) / size, 0.0).g;
    return max(abs(x), abs(z)) > metres * 5.0;
}
// Where the map doesn't tell: whether the noted ground jumps there. A hillside goes on as it does here, to one side at least; a wall doesn't, nor does the seam
// between two heights one tile noted.
float noted_at(vec2 t) { return textureLod(heights, clamp(t, slot.xy, slot.zw) / vec2(textureSize(heights, 0)), 0.0).g; }
bool jumps(vec2 cell) {
    vec2 at = b1.xy + cell;
    for (int k = 0; k < 2; ++k) {
        vec2 on = (k == 0 ? vec2(1.0, 0.0) : vec2(0.0, 1.0)) * (0.28 / metres);
        float a = noted_at(at - on), b = noted_at(at + on), rise = b - a;
        if (abs(rise) < 0.38) continue;                      // (over 56 cm)
        if (abs(rise) > 1.20) return true;
        float a2 = noted_at(at - on * 3.0), b2 = noted_at(at + on * 3.0), before = (a - a2) / rise, after = (b2 - b) / rise; // (a hillside: twice as far, to one side)
        if ((before < 0.55 || (a2 - noted_at(at - on * 5.0)) / rise < 0.45) && (after < 0.55 || (noted_at(at + on * 5.0) - b2) / rise < 0.45)) return true;
    }
    return false;
}
vec3 surface(vec2 cell, out float high) {
    vec3 p = ground_point(cell, high);
    p.y += high - 0.05 * (1.0 - smoothstep(0.0, 0.03, high));   // (where nothing lies: a little under the ground)
    if (high < 0.07) p.y -= (0.6 + 0.6 * lump((p + world).zxy * 4.0)) * 0.040 * (1.0 - smoothstep(0.02, 0.07, high)); // (a ragged foot)
    // Clods, and smaller ones on them.
    if (high > 0.02) p.y += (lump(p + world) * 0.30 + lump((p + world).zxy * 2.0) * 0.15) * min(high, 0.30) * smoothstep(0.02, 0.12, high);
    if (steps > 0 && b0.w > 0.0) {
        float in_ = step_at(p);
        p.y -= in_ > 0.0 ? in_ * min(max(high * 0.70 - 0.01, 0.0), 0.13) : in_ * min(high * 0.10, 0.02);
    }
    return p;
}
void done(vec3 p, vec2 less) {
    from_eye = p;
    gl_Position = corner(c0 + vp3 * vec4(p, 0.0), p, less);
}
vec2 corner_of(int across) { return vec2(gl_VertexID % (across + 1), gl_VertexID / (across + 1)) * (16.0 / float(across)); } // of a patch of squares
)";
constexpr const char* kVertex = R"(
uniform int across;
out float gl_ClipDistance[1];        // squares with nothing on them and beside them aren't drawn
const float kNowhere = -1e5;         // (nor anything of the way to a corner without ground under it)
// The next corner. Without ground under it: as high as this one (y). lip: the ground of one that has some; torn: how far its ground is from this one's height.
bool open = false;                   // one of them has none
float lowest;                        // this one's ground
float snows = 0.0;                   // how much lies on them
float least_ = 1e9, most_ = -1e9;     // ... and between which heights that of the corners around it lies
vec3 beside(vec2 cell, float y, out float high, inout float lip, inout float torn) {
    vec3 p = surface(cell, high);
    if (held && !under) lip = max(lip, p.y - high), snows = max(snows, high);
    if (held) torn = max(torn, abs(bottom - lowest)), least_ = min(least_, bottom), most_ = max(most_, bottom);
    else p.y = y, open = true;
    return p;
}
void main() {
    block(first + gl_InstanceID);
    vec2 cell = corner_of(across), at = b1.xy + cell;
    float around = max(max(high_at(at + vec2(1.5)), high_at(at - vec2(1.5))), max(high_at(at + vec2(1.5, -1.5)), high_at(at - vec2(1.5, -1.5))));
    gl_ClipDistance[0] = around > 0.0 ? 1.0 : -1.0;
    if (around <= 0.0) {             // (half of the square between it and one with snow is drawn: it goes into the ground, on a hill too)
        stuff = normal = vec3(0.0), hollow = 0.0, light = vec2(1.0);
        vec3 p = on_ground(cell, smoothly(at).y);           // (as the next corner sees it: at an edge the two agree which side it is on)
        if (!held || under || (!seen && jumps(cell))) gl_ClipDistance[0] = kNowhere; // (under: in a hill it would come out of its face)
        done(p - vec3(0.0, 0.1, 0.0), vec2(1.0, 0.0));
        return;
    }
    float h, hx0, hx1, hz0, hz1;
    vec3 p = surface(cell, h);
    bool here = held, roofed = under, noted = !seen;
    lowest = bottom;
    float e = across > 16 ? 0.5 : 1.0, lip = -1e9, torn = 0.0;
    vec3 x = beside(cell + vec2(e, 0.0), p.y, hx1, lip, torn) - beside(cell - vec2(e, 0.0), p.y, hx0, lip, torn);
    vec3 z = beside(cell + vec2(0.0, e), p.y, hz1, lip, torn) - beside(cell - vec2(0.0, e), p.y, hz0, lip, torn);
    if (!here) {                     // over the edge: down along it a hand's breadth, and no farther (none where the tile's own ground goes from one height to another)
        gl_ClipDistance[0] = snows > 0.015 && lip - p.y + h < 0.25 && lip - p.y + h > -0.06 && most_ - least_ < 0.10 + 4.0 * e * metres ? 1.0 : kNowhere; // (it hangs from what is above it, never from a step's foot)
        p.y = max(lip, p.y - h - 1.0) - 0.10;        // (none beside it: not to the middle of the earth, a sliver of the way there was seen)
    } else if (torn > 0.08 + 2.0 * e * metres || (roofed && (open || torn > 0.15))) gl_ClipDistance[0] = kNowhere; // (the next one lies at the foot of a wall or on top of it, or this one in it)
    if (noted && jumps(cell)) gl_ClipDistance[0] = kNowhere;
    normal = normalize(cross(z, x));
    hollow = 0.18 + lump(p + world) * 0.62 + lump((p + world).zxy * 2.0) * 0.20 - (hx0 + hx1 + hz0 + hz1 - 4.0 * h) * 6.0;
    stuff = p + world, light = light_at(at, h);
    done(p, vec2(1.0, 0.0));
}
)";
// Clods and crumbs on the banks and around their feet: so many places a block, each with its own luck, the same for everyone.
constexpr const char* kClodVertex = XMAS_CLOD R"(
uniform float pixel;                 // how big a pixel is a metre away
uniform int finer, each;             // a side of a block; few of them: clods, many: crumbs
void main() {
    int k = gl_InstanceID % (each * each), here = first + gl_InstanceID / (each * each);
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0), stuff = from_eye = normal = vec3(0.0), hollow = 0.0, light = vec2(1.0), stepped = 0;
    b2 = texelFetch(blocks, ivec2(here % 256 * 3 + 2, here / 256), 0);
    bool clods = each < 8;
    vec3 of = vec3(b2.xy * float(each) + vec2(k % each, k / each), clods ? 3.0 : 17.0);
    vec2 cell = (vec2(k % each, k / each) + vec2(chance_(of), chance_(of.yzx + 5.0))) * (16.0 / float(each));
    float drawn = chance_(of.yxz + 23.0);
    if (drawn > 0.66) return;
    block(here);
    float luck = chance_(of.zxy + 11.0), size = clods ? 0.020 + 0.040 * luck * luck * luck : 0.006 + 0.014 * luck, high, unused;
    float away = length(b0.xyz + vec3(cell.x, 0.0, cell.y) * metres);
    size *= smoothstep(1.1, 2.2, size / (away * pixel));
    if (size <= 0.0) return;
    // How much lies here and beside it: crumbs lie where something is that they came off.
    high = high_at(b1.xy + cell);
    float beside = 0.0;
    for (int i = 0; i < 8; ++i) {
        float a = float(i) * 0.785398 + luck * 6.0, r = (i & 1) == 0 ? 2.2 : 5.0;
        beside = max(beside, high_at(b1.xy + cell + vec2(cos(a), sin(a)) * r) * ((i & 1) == 0 ? 1.0 : 0.45));
    }
    float often = high > 0.03 ? (clods ? 0.50 : 0.36) : 0.66 * smoothstep(0.02, clods ? 0.22 : 0.15, beside);
    if (drawn > often) return;
    if (high <= 0.03) size *= mix(0.55, 1.0, smoothstep(0.04, 0.22, beside));
    size = min(size, 0.02 + max(high, beside) * 0.35);
    vec3 p = high > 0.03 ? surface(cell, unused) : ground_point(cell, unused), n, me = clod(of, gl_VertexID, finer != 0, turned_(of), n);
    if (!held || on_a_wall(cell) || (!seen && jumps(cell))) return;
    normal = n, stuff = me * size + of * 0.37, light = light_at(b1.xy + cell, high + size * (0.6 + me.y));
    hollow = 0.30 + me.y * 0.55;
    done(p + vec3(0.0, high > 0.03 ? 0.02 - size * 0.25 : size * 0.30, 0.0) + me * size * 1.35, vec2(1.0, 0.0));
}
)";
// What that makes of how white the snow is.
#define XMAS_SHADED R"(
in vec2 light;
uniform vec4 sun;
float shaded(float faces) { float direct = sun.w * faces; return light.x * (1.0 + direct * mix(0.25, 1.0, light.y)) / (1.0 + direct); }
)"
constexpr const char* kFragment = XMAS_PILE_IN XMAS_STEPS XMAS_SHADED R"(
flat in int stepped;
uniform vec3 to_sun;
void more(inout vec3 n, inout vec3 white) {
    white *= shaded(max(dot(n, to_sun), 0.0));
    if (steps == 0 || stepped == 0) return;                                   // the outline of a step, sharper than the corners are
    const float D = 0.008;
    float s0 = step_at(from_eye);
    vec2 falls = vec2(step_at(from_eye + vec3(D, 0, 0)), step_at(from_eye + vec3(0, 0, D))) - s0;
    n = normalize(n + vec3(falls.x, 0.0, falls.y) * 4.0);
    white *= mix(vec3(1.0), vec3(0.30, 0.34, 0.41), smoothstep(0.02, 0.55, s0));
}
)" XMAS_PILE_OUT;
// The ground beside a bank: darker by what the bank keeps away from it. (Multiplied; the normals by one.)
constexpr const char* kShadeVertex = R"(
out float gl_ClipDistance[1];
void main() {
    block(first + gl_InstanceID);
    vec2 cell = corner_of(16);
    float high;
    vec3 p = ground_point(cell, high);
    gl_ClipDistance[0] = held && !on_a_wall(cell) && (seen || !jumps(cell)) ? 1.0 : -1e5;
    stuff = normal = vec3(0.0), hollow = 0.0, light = held ? light_at(b1.xy + cell, 0.0) : vec2(1.0);
    done(p + vec3(0.0, 0.01, 0.0), vec2(0.997, 0.03));           // (just before the ground)
}
)";
constexpr const char* kShadeFragment = XMAS_SHADE_IN XMAS_SHADED "uniform vec3 to_sun;\nvoid main() { shade(shaded(max(to_sun.y, 0.0))); }\n";
} // namespace

bool PileView::init()
{
    if (init_) return ready_;
    init_ = true;
    const Unpacking unpacking;
    if (!glDrawArraysInstanced || !glDrawElementsInstanced || !glTexSubImage2D) return false;
    const std::string places = kPlaces;
    program_ = Renderer::link((places + kVertex).c_str(), kFragment, "piled snow", log_);
    clods_ = Renderer::link((places + kClodVertex).c_str(), kFragment, "clods of snow", log_);
    shade_ = Renderer::link((places + kShadeVertex).c_str(), kShadeFragment, "the shade of piled snow", log_);
    if (!program_ || !clods_ || !shade_) return false;
    std::vector<uint16_t> corners;                    // of the squares of a patch: each corner is worked out once
    for (const int n : {32, 16})
        for (int q = 0; q < n * n; ++q)
            for (const int c : {0, 1, n + 2, 0, n + 2, n + 1}) corners.push_back(uint16_t(q / n * (n + 1) + q % n + c));
    glGenVertexArrays(1, &vao_), glGenBuffers(1, &corners_);
    glBindVertexArray(vao_);
    glBindBuffer(ELEMENT_ARRAY_BUFFER, corners_);
    glBufferData(ELEMENT_ARRAY_BUFFER, ptrdiff_t(corners.size() * 2), corners.data(), STATIC_DRAW);
    glBindVertexArray(0);
    glActiveTexture(TEXTURE0);
    auto make = [](GLenum inner, int w, int h, GLenum format, GLenum filter) {
        GLuint t = 0;
        glGenTextures(1, &t);
        glBindTexture(TEXTURE_2D, t);
        glTexImage2D(TEXTURE_2D, 0, GLint(inner), w, h, 0, format, FLOAT_TYPE, nullptr);
        glTexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, GLint(filter));
        glTexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, GLint(filter));
        glTexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, CLAMP_TO_EDGE);
        glTexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, CLAMP_TO_EDGE);
        return t;
    };
    for (Level* l : {&near_, &far_}) {
        l->texture = make(kRG32F, l->side() * l->across, l->side() * (l == &near_ ? 8 : l->across), RG, LINEAR);
        l->slots.assign(size_t(l->across * (l == &near_ ? 8 : l->across)), {});
    }
    blocks_tex_ = make(RGBA32F, kBlocksRow * 3, kBlocksRows, RGBA, NEAREST);
    return ready_ = vao_ && near_.texture && far_.texture && blocks_tex_;
}

void PileView::forget()
{
    for (Level* l : {&near_, &far_}) for (Slot& s : l->slots) s = {};
    shown_.clear();
}

PileView::Slot* PileView::slot_for(Level& l, uint64_t key)
{
    Slot* oldest = nullptr;
    for (Slot& s : l.slots) {
        if (s.used && s.key == key) return &s;
        if (s.wanted == frame_) continue;
        if (!oldest || (!s.used && oldest->used) || (s.used == oldest->used && s.wanted < oldest->wanted)) oldest = &s;
    }
    if (oldest) *oldest = {}, oldest->key = key;
    return oldest;
}

// A slot's heights as they are now. all: not only what changed since the last time.
bool PileView::bring(Piles& piles, Level& l, Slot& s, uint64_t key, bool all)
{
    Piles::Box box;
    const bool close_by = &l == &near_;
    const bool some = piles.changes(key, close_by ? 0 : 1, box);
    if (!(s.scale > 1e-3)) all = true;
    if (all || !close_by) box = {0, 0, Piles::kWithApron, Piles::kWithApron};
    else if (!some) return true;
    if (!piles.read(key, box, texels_, s.level, s.blocks)) return false;
    piles.ground_of(key, s.middle, s.uneven);
    // (a part of it goes in as high as it would have been when the rest was read)
    const double now = piles.scale(key);
    if (all || !close_by) s.scale = now;
    else if (const float by = float(s.scale / std::max(now, 1e-6)); by != 1) for (size_t i = 0; i < texels_.size(); i += 2) texels_[i] *= by;
    const int at = int(&s - l.slots.data()), x = at % l.across * l.side(), y = at / l.across * l.side();
    glBindTexture(TEXTURE_2D, l.texture);
    if (close_by) {
        glTexSubImage2D(TEXTURE_2D, 0, x + box.x0, y + box.z0, box.x1 - box.x0, box.z1 - box.z0, RG, FLOAT_TYPE, texels_.data());
        return true;
    }
    // Two by two of them for one here.
    const int side = l.side();
    std::vector<float> half(size_t(side) * size_t(side) * 2);
    for (int j = 0; j < side; ++j)
        for (int i = 0; i < side; ++i)
            for (int c = 0; c < 2; ++c) {
                const float* t = &texels_[(size_t(j) * 2 * Piles::kWithApron + size_t(i) * 2) * 2 + size_t(c)];
                half[(size_t(j) * size_t(side) + size_t(i)) * 2 + size_t(c)] = (t[0] + t[2] + t[Piles::kWithApron * 2] + t[Piles::kWithApron * 2 + 2]) * 0.25f;
            }
    glTexSubImage2D(TEXTURE_2D, 0, x, y, side, side, RG, FLOAT_TYPE, half.data());
    return true;
}

void PileView::update(Piles& piles, V3 eye)
{
    ++frame_;
    shown_.clear();
    if (std::exchange(clears_, piles.clears()) != piles.clears()) forget(); // (another world, or all of it melted: nothing of that is kept)
    if (piles.empty() || !init()) return;
    clock_ = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    piles.around(eye, kFar, around_);
    auto away = [&](const Piles::Look& l) { return std::hypot((Piles::key_x(l.key) + 0.5) * Piles::kTileMetres - eye.x, (Piles::key_z(l.key) + 0.5) * Piles::kTileMetres - eye.z); };
    std::sort(around_.begin(), around_.end(), [&](const Piles::Look& a, const Piles::Look& b) { return away(a) < away(b); });
    const Unpacking unpacking;
    glActiveTexture(TEXTURE0);
    int fresh = 3, farther = 4, again = 1;             // whole tiles a frame (again: those that went under a good deal since they were read)
    for (const Piles::Look& l : around_) {
        Level& want = away(l) < kNear + 6.4 ? near_ : far_;
        auto has = [&](Level& v) -> Slot* { for (Slot& s : v.slots) if (s.used && s.key == l.key) return &s; return nullptr; };
        Slot* s = has(want);
        if (!s) {
            int& left = &want == &near_ ? fresh : farther;
            Slot* made = left > 0 ? slot_for(want, l.key) : nullptr;
            if (made && bring(piles, want, *made, l.key, true)) made->used = true, made->seen = l.version, made->since = clock_, --left, s = made;
            if (!s) {                               // (not its turn yet: as it is in the other size, if it is)
                Level& other = &want == &near_ ? far_ : near_;
                if ((s = has(other))) shown_.push_back({&other, int(s - other.slots.data())}), s->wanted = frame_, s->left = float(std::min(l.scale / s->scale, 1.0));
                continue;
            }
        } else if (const bool anew = l.scale > s->scale * 1.01; s->seen != l.version && (&want == &near_ || anew || clock_ - s->since > 0.25)) {
            const bool all = anew || s->scale > l.scale * 1.06; // (anew: it had all but gone, and is counted from the start again)
            if (bring(piles, want, *s, l.key, all)) s->seen = l.version, s->since = clock_;
        } else if (again && s->scale > l.scale * 1.06 && bring(piles, want, *s, l.key, true)) {
            --again;                                // (its neighbours' edges in it went under otherwise than it did)
        }
        s->wanted = frame_, s->steps = *l.steps, s->left = float(std::min(l.scale / s->scale, 1.0));
        shown_.push_back({&want, int(s - want.slots.data())});
    }
}

void PileView::draw(const Frame& f, V3 eye, const MapView& map, unsigned noise, float lying)
{
    drawn_ = 0;
    if (shown_.empty() || !ready_ || lying <= 0.01f) return;
    // The steps nearest the eye: only close by is a step more than a pixel or two.
    struct Near {
        double away;
        V3 at;
        const share::PileStep* step;
    };
    std::vector<Near> steps;
    std::vector<float> group[3];                    // by how fine: twice a cell, a cell, two cells
    const float* m = f.vp3;
    for (const Shown& t : shown_) {
        const Slot& s = t.level->slots[size_t(t.slot)];
        const double tx = Piles::key_x(s.key) * Piles::kTileMetres - eye.x, tz = Piles::key_z(s.key) * Piles::kTileMetres - eye.z, ty = s.level - eye.y;
        const bool close_by = t.level == &near_;
        if (close_by)
            for (const share::PileStep& p : s.steps) {
                const V3 at = {tx + p.x * Piles::kTileMetres / 65536, ty, tz + p.z * Piles::kTileMetres / 65536};
                if (const double d = std::hypot(at.x, at.z); d < 14) steps.push_back({d, at, &p});
            }
        const int n = close_by ? Piles::kBlocks : Piles::kBlocks / 2;
        const double size = Piles::kTileMetres / n;
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i) {
                const uint64_t bits = close_by ? 1ull << (j * 8 + i) : 0x303ull << (j * 16 + i * 2);
                if (!(s.blocks & bits)) continue;
                const double x = tx + i * size, z = tz + j * size, cx = x + size / 2, cz = z + size / 2;
                // (in the picture at all?)
                // (where its ground is: on a hill that is metres from the tile's level)
                double low = 1e9, top = -1e9;
                for (int k = 0; k < (close_by ? 1 : 4); ++k) {
                    const size_t b = close_by ? size_t(j * 8 + i) : size_t((j * 2 + k / 2) * 8 + i * 2 + k % 2);
                    low = std::min(low, double(s.middle[b] - s.uneven[b])), top = std::max(top, double(s.middle[b] + s.uneven[b]));
                }
                const double cy = ty + (low + top) / 2, r = size * 0.75 + 1.2 + (top - low) / 2, w = f.c0[3] + m[3] * cx + m[7] * cy + m[11] * cz;
                if (!(parts & 8)) {
                    if (w < -r) continue;
                    bool out = false;
                    for (int a = 0; a < 2 && !out; ++a) out = std::fabs(f.c0[a] + m[a] * cx + m[4 + a] * cy + m[8 + a] * cz) > std::max(w, 0.0) + r * (f.proj_scale[a] + 1);
                    if (out) continue;
                }
                const double d = std::hypot(cx, cz);
                std::vector<float>& g = group[close_by ? d < 11 ? 0 : 1 : 2];
                const int side = t.level->side(), sx = t.slot % t.level->across * side, sy = t.slot / t.level->across * side;
                const float row[kRow] = {float(x), float(ty), float(z), 0, float(sx + t.level->apron + i * 16), float(sy + t.level->apron + j * 16), float(sx), float(sy),
                                         float((Piles::key_x(s.key) & 127) * n + i), float((Piles::key_z(s.key) & 127) * n + j), float(side), s.left};
                g.insert(g.end(), row, row + kRow);
            }
    }
    std::sort(steps.begin(), steps.end(), [](const Near& a, const Near& b) { return a.away < b.away; });
    if (steps.size() > size_t(kMostSteps)) steps.resize(size_t(kMostSteps));
    for (size_t b = 0; b + kRow <= group[0].size(); b += kRow)
        for (const Near& p : steps) {
            const float size = float(Piles::kTileMetres / Piles::kBlocks);
            if (p.at.x > group[0][b] - 0.4f && p.at.x < group[0][b] + size + 0.4f && p.at.z > group[0][b + 2] - 0.4f && p.at.z < group[0][b + 2] + size + 0.4f) { group[0][b + 3] = 1; break; }
        }
    // The nearest first: they hide what is behind them.
    for (std::vector<float>& g : group) {
        using Row = std::array<float, kRow>;
        std::vector<Row> rows(g.size() / kRow);
        std::memcpy(rows.data(), g.data(), rows.size() * sizeof(Row));
        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a[0] * a[0] + a[2] * a[2] < b[0] * b[0] + b[2] * b[2]; });
        std::memcpy(g.data(), rows.data(), rows.size() * sizeof(Row));
    }
    std::vector<float> all;
    int first[3], count[3];
    for (int g = 0; g < 3; ++g) {
        first[g] = int(all.size() / kRow), count[g] = std::min(int(group[g].size() / kRow), kMostBlocks - first[g]);
        all.insert(all.end(), group[g].begin(), group[g].begin() + ptrdiff_t(count[g]) * ptrdiff_t(kRow));
    }
    if (all.empty()) return;
    drawn_ = all.size() / kRow;
    all.resize((drawn_ + kBlocksRow - 1) / kBlocksRow * kBlocksRow * kRow, 0.0f);

    const Unpacking unpacking;
    glActiveTexture(TEXTURE0 + 2);
    glBindTexture(TEXTURE_2D, blocks_tex_);
    glTexSubImage2D(TEXTURE_2D, 0, 0, 0, kBlocksRow * 3, GLsizei(all.size() / kRow / kBlocksRow), RGBA, FLOAT_TYPE, all.data());
    glActiveTexture(TEXTURE0 + 1);
    glBindTexture(TEXTURE_2D, noise);
    glActiveTexture(TEXTURE0 + 9);
    glBindTexture(TEXTURE_2D, clods_texture());
    float at[kMostSteps * 4], way[kMostSteps * 4];
    for (size_t i = 0; i < steps.size(); ++i) {
        const double turn = steps[i].step->turn / 256.0 * 6.283185307179586, length = steps[i].step->length / 100.0;
        const float a[4] = {float(steps[i].at.x), float(steps[i].at.y), float(steps[i].at.z), float(length * 0.5 + 0.01)}, w[4] = {float(std::sin(turn)), float(std::cos(turn)), float(length * 0.185 + 0.01), 0};
        std::copy_n(a, 4, at + i * 4), std::copy_n(w, 4, way + i * 4);
    }
    // The sun, or the moon: as bright as the surfaces will be lit by it, against the sky.
    auto bright = [](const float* c) { return 0.3f * c[0] + 0.6f * c[1] + 0.1f * c[2]; };
    const float flat = std::max(std::hypot(f.to_sun[0], f.to_sun[2]), 0.05f), over = f.to_sun[1] > 0.02f ? 1.0f : 0.0f;
    const float sun[4] = {f.to_sun[0] / flat, f.to_sun[2] / flat, std::max(f.to_sun[1], 0.02f) / flat, over * std::min((bright(f.sun) + bright(f.moon)) / std::max(bright(f.ambient), 1e-4f), 4.0f) * 0.8f};
    auto begin = [&](GLuint p) {
        glUseProgram(p);
        glUniform1i(u(p, "heights"), 0), glUniform1i(u(p, "noise_tex"), 1), glUniform1i(u(p, "blocks"), 2), glUniform1i(u(p, "clod_shapes"), 9);
        set_map(p, map, 3, 6);
        glUniform4fv(u(p, "c0"), 1, f.c0);
        glUniformMatrix4fv(u(p, "vp3"), 1, 0, f.vp3);
        glUniform3f(u(p, "world"), float(wrap(eye.x, 1000)), float(eye.y), float(wrap(eye.z, 1000)));
        glUniform1f(u(p, "lies"), std::min(lying * 1.6f, 1.0f));
        set_distance(p, f);
        glUniform4fv(u(p, "sun"), 1, sun), glUniform3fv(u(p, "to_sun"), 1, f.to_sun);
        glUniform1i(u(p, "steps"), int(steps.size()));
        if (!steps.empty()) glUniform4fv(u(p, "step_place"), GLsizei(steps.size()), at), glUniform4fv(u(p, "step_way"), GLsizei(steps.size()), way);
    };
    auto draw_groups = [&](GLuint p, int from, int to, auto&& each) {
        for (int g = from; g < to; ++g) {
            if (count[g] <= 0) continue;
            const Level& l = g < 2 ? near_ : far_;
            glActiveTexture(TEXTURE0);
            glBindTexture(TEXTURE_2D, l.texture);
            glUniform1i(u(p, "first"), first[g]), glUniform1f(u(p, "metres"), float(Piles::kTileMetres / l.cells));
            each(g);
        }
    };
    // A patch of 32 x 32 squares, or of 16 x 16.
    auto patch = [&](int which, int instances) { const int n = which ? 16 : 32; glDrawElementsInstanced(TRIANGLES, n * n * 6, UNSIGNED_SHORT, reinterpret_cast<const void*>(which ? size_t(32 * 32 * 6 * 2) : size_t(0)), instances); };
    glEnable(DEPTH_TEST);
    glDepthFunc(LESS);
    glEnable(BLEND);
    glBlendEquationSeparate(FUNC_ADD, FUNC_ADD);
    glDisable(CULL_FACE);
    glBindVertexArray(vao_);
    glEnable(CLIP_DISTANCE0);
    // The shade on the ground around them first,
    begin(shade_);
    glDepthMask(0);
    glBlendFuncSeparate(ZERO, SRC_COLOR, ZERO, ONE);
    if (parts & 1) draw_groups(shade_, 0, 3, [&](int g) { patch(1, count[g]); });
    // then they (written as they are, but the alphas stay: they are the game's, how it lights a place), and the clods on them.
    begin(program_);
    glDepthMask(1);
    glBlendFuncSeparate(ONE, ZERO, ZERO, ONE);
    if (parts & 2) draw_groups(program_, 0, 3, [&](int g) {
        glUniform1i(u(program_, "across"), g == 0 ? 32 : 16);
        patch(g == 0 ? 0 : 1, count[g]);
    });
    glDisable(CLIP_DISTANCE0);
    int fine = 0;                                   // blocks so near that a clod's shape is seen
    while (fine < count[0] && all[size_t(fine) * kRow] * all[size_t(fine) * kRow] + all[size_t(fine) * kRow + 2] * all[size_t(fine) * kRow + 2] < 36) ++fine;
    begin(clods_);
    glUniform1f(u(clods_, "pixel"), 2.0f / (std::max(f.proj_scale[1], 0.1f) * float(std::max(f.height, 1u))));
    if (parts & 4) draw_groups(clods_, 0, 2, [&](int g) {
        const int near_by = g ? 0 : fine;
        glUniform1i(u(clods_, "finer"), 1), glUniform1i(u(clods_, "each"), 5);
        if (near_by) glDrawArraysInstanced(TRIANGLES, 0, 144, near_by * 25);
        glUniform1i(u(clods_, "finer"), 0), glUniform1i(u(clods_, "first"), first[g] + near_by);
        if (count[g] > near_by) glDrawArraysInstanced(TRIANGLES, 0, 36, (count[g] - near_by) * 25);
        if (g) return;                              // (farther away a crumb is less than a pixel)
        glUniform1i(u(clods_, "first"), first[g]), glUniform1i(u(clods_, "each"), 13);
        glDrawArraysInstanced(TRIANGLES, 0, 36, count[g] * 169);
    });
    glDepthMask(0);
    glDisable(DEPTH_TEST);
    glBindVertexArray(0);
    glUseProgram(0);
}

} // namespace xmas
