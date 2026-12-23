// Christmas Spirit: the shapes of clods and crumbs of snow, worked out once: broken lumps, blocks worn round (see XMAS_CLOD).
#pragma once
#include "snow_math.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace xmas {
constexpr int kClodShapes = 64, kClodFine = 144, kClodPlain = 36, kClodWidth = kClodFine + kClodPlain; // corners of each: in fine triangles, then in few

// RGBA, kClodWidth wide: a row of corners (about 0.7 from the middle) and a row of normals for each shape.
inline std::vector<float> clod_shapes()
{
    auto fract = [](double v) { return v - std::floor(v); };
    auto chance = [&](V3 p) {
        p = {fract(p.x * 0.1031), fract(p.y * 0.1030), fract(p.z * 0.0973)};
        const double d = p.x * (p.y + 33.33) + p.y * (p.z + 33.33) + p.z * (p.x + 33.33);
        p = p + V3{d, d, d};
        return fract((p.x + p.y) * p.z);
    };
    auto plus = [](V3 v, double by) { return v + V3{by, by, by}; };
    auto normal = [](V3 v) { return v * (1 / std::max(len(v), 1e-9)); };
    auto lump_at = [&](V3 k, V3 of) {       // k: on the sides of a cube, -1..1
        V3 q;
        for (int i = 0; i < 8; ++i) {
            const V3 c = {(i & 1) * 2.0 - 1, ((i >> 1) & 1) * 2.0 - 1, (i >> 2) * 2.0 - 1};
            const double w = (0.5 + 0.5 * c.x * k.x) * (0.5 + 0.5 * c.y * k.y) * (0.5 + 0.5 * c.z * k.z);
            const V3 r = {0.74 + 0.60 * (chance(of + c * 3.1) - 0.5), 0.50 + 0.60 * (chance(plus(of + c * 5.3, 7)) - 0.5), 0.62 + 0.60 * (chance(plus(of + c * 7.7, 13)) - 0.5)};
            q = q + V3{c.x * r.x, c.y * r.y, c.z * r.z} * w;
        }
        const V3 round = normal({k.x * 0.80, k.y * 0.60, k.z * 0.70}) * 0.62;
        return (q + (round - q) * 0.66) * (0.80 + 0.45 * chance(plus(of + k * 2.3, 31)));
    };
    auto side = [](int face, double x, double y) { return face < 2 ? V3{face * 2.0 - 1, x, y} : face < 4 ? V3{y, face * 2.0 - 5, x} : V3{x, y, face * 2.0 - 9}; };
    constexpr double corners[6][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};
    std::vector<float> all(size_t(kClodWidth) * kClodShapes * 2 * 4, 0.0f);
    for (int shape = 0; shape < kClodShapes; ++shape) {
        const V3 of = {shape * 7.0 + 3, shape * 3.0 + 11, shape * 5.0 + 1};
        for (int vertex = 0; vertex < kClodWidth; ++vertex) {
            const bool fine = vertex < kClodFine;
            const int v = fine ? vertex : vertex - kClodFine, squares = fine ? 4 : 1, square = v / 6, c = v % 6, t = c / 3 * 3, face = square / squares, part = square % squares;
            const double wide = fine ? 1 : 2, x = fine ? (part & 1) - 1.0 : -1.0, y = fine ? (part >> 1) - 1.0 : -1.0;
            V3 p[3];
            for (int i = 0; i < 3; ++i) p[i] = lump_at(side(face, x + corners[t + i][0] * wide, y + corners[t + i][1] * wide), of);
            const V3 me = p[c - t], a = p[1] - p[0], b = p[2] - p[0];
            V3 flat = {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
            if (dot(flat, me) < 0) flat = flat * -1.0;
            const V3 f = normal(flat), n = normal(f + (normal(me) - f) * 0.66);
            float* const at = &all[(size_t(shape) * 2 * kClodWidth + size_t(vertex)) * 4];
            float* const to = at + size_t(kClodWidth) * 4;
            at[0] = float(me.x), at[1] = float(me.y), at[2] = float(me.z), to[0] = float(n.x), to[1] = float(n.y), to[2] = float(n.z);
        }
    }
    return all;
}
} // namespace xmas
