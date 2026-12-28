// Christmas Spirit: what throws snow in the game, and how much: wheels, blades and rotors, from where they are and how they move.
// No GL and no game here: places in, events, tyres and heaps out (drawn by snow_spray.*).
#pragma once
#include "snow_math.h"
#include "snow_piles.h"
#include "snow_spray.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace xmas {

// A mesh's shape, read once: its box and places all over its surface, about 12 cm apart (its own metres).
struct MeshShape {
    bool known = false;
    V3 lo, hi;
    std::vector<V3> points;
    static constexpr size_t kMost = 24000;
    static constexpr size_t kMostLooks = 3000000; // places looked at, new or not (parts stretched by hand can be any size)
};
// vertices: 28 bytes each, position first, the first of them number `base`; indices: triangles. stretch: how many times as long its own
// axes are drawn (Placed::stretch): the places are so close to each other as it is seen.
inline MeshShape shape_of(const uint8_t* vertices, size_t vertex_count, const uint16_t* indices, size_t index_count, size_t base, V3 stretch = {1, 1, 1})
{
    MeshShape s;
    std::unordered_set<uint64_t> had;
    s.lo = {1e9, 1e9, 1e9}, s.hi = {-1e9, -1e9, -1e9};
    auto at = [&](uint16_t i, V3& p) {
        if (i < base || i - base >= vertex_count) return false;
        float f[3];
        std::memcpy(f, vertices + (i - base) * 28, sizeof f);
        p = {f[0], f[1], f[2]};
        return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && len(p) < 500;
    };
    constexpr double kCell = 0.125;
    size_t looks = 0;
    const auto full = [&] { return s.points.size() >= MeshShape::kMost || looks >= MeshShape::kMostLooks; };
    const auto drawn = [&](V3 v) { return V3{v.x * stretch.x, v.y * stretch.y, v.z * stretch.z}; };
    const auto look = [&](double top) { // the places no higher up in it than that
        for (size_t i = 0; i + 2 < index_count; i += 3) {
            V3 a, b, c;
            if (!at(indices[i], a) || !at(indices[i + 1], b) || !at(indices[i + 2], c)) continue;
            const double longest = std::max({len(drawn(b - a)), len(drawn(c - b)), len(drawn(a - c))});
            if (len(cross(drawn(b - a), drawn(c - a))) < 5e-4 * longest) continue; // (not half a millimetre wide: parts are hidden by squeezing them to a line)
            for (const V3& p : {a, b, c}) s.lo = {std::min(s.lo.x, p.x), std::min(s.lo.y, p.y), std::min(s.lo.z, p.z)}, s.hi = {std::max(s.hi.x, p.x), std::max(s.hi.y, p.y), std::max(s.hi.z, p.z)};
            s.known = true;
            if (full() || std::min({a.y, b.y, c.y}) * stretch.y > top) continue;
            const int n = std::clamp(int(std::ceil(longest / 0.11)), 1, 240);
            for (int j = 0; j <= n && !full(); ++j)
                for (int k = 0; k + j <= n && !full(); ++k, ++looks) {
                    const V3 p = a + (b - a) * (double(j) / n) + (c - a) * (double(k) / n);
                    const V3 q = drawn(p);
                    if (q.y > top) continue;
                    const auto cell = [](double v) { return uint64_t(int64_t(std::floor(v / kCell)) + (1 << 20)) & 0x1fffff; };
                    if (had.insert(cell(q.x) << 42 | cell(q.y) << 21 | cell(q.z)).second) s.points.push_back(p);
                }
        }
    };
    look(1e9);
    // A hull, or a big truck with its blade in one mesh with it, is more than is kept: then what is lowest comes first.
    if (full()) had.clear(), s.points.clear(), looks = 0, look(s.lo.y * stretch.y + 0.6), look(s.lo.y * stretch.y + 2), look(1e9);
    return s;
}

// A mesh's matrix as the game draws it (column by column), its place in the world instead of the graphics'.
struct Placed {
    float turn[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    V3 at;
    V3 way(V3 v) const { return {turn[0] * v.x + turn[3] * v.y + turn[6] * v.z, turn[1] * v.x + turn[4] * v.y + turn[7] * v.z, turn[2] * v.x + turn[5] * v.y + turn[8] * v.z}; }
    V3 point(V3 p) const { return way(p) + at; }
    V3 back(V3 v) const { return {turn[0] * v.x + turn[1] * v.y + turn[2] * v.z, turn[3] * v.x + turn[4] * v.y + turn[5] * v.z, turn[6] * v.x + turn[7] * v.y + turn[8] * v.z}; } // (of a rigid() one)
    // Parts edited by hand are stretched, sheared, mirrored, flat: how it stands without any of that, to keep places in that go along
    // with it (metres in both).
    Placed rigid() const
    {
        const Axes a = axes_of(turn);
        Placed p;
        const V3 c[3] = {a.x, a.y, a.z};
        for (int i = 0; i < 3; ++i) p.turn[i * 3] = float(c[i].x), p.turn[i * 3 + 1] = float(c[i].y), p.turn[i * 3 + 2] = float(c[i].z);
        p.at = at;
        return p;
    }
    bool seen() const { return axes_of(turn).flat == 3; } // (squeezed to a line or a point: hidden)
    double size(int axis) const { return len(V3{turn[axis * 3], turn[axis * 3 + 1], turn[axis * 3 + 2]}); }
    // How the world's direction lies to each of its own axes: the cosines.
    V3 along(V3 v) const
    {
        const double s[3] = {size(0), size(1), size(2)};
        const V3 d = back(v) * (1 / std::max(len(v), 1e-9));
        return {s[0] > 1e-6 ? d.x / s[0] : 0, s[1] > 1e-6 ? d.y / s[1] : 0, s[2] > 1e-6 ? d.z / s[2] : 0};
    }
    // How many times as long its axes are drawn, in powers of two (never less than 1).
    V3 stretch() const
    {
        const auto step = [](double s) { return s > 1.07 ? std::exp2(std::min(std::ceil(std::log2(s) - 0.1), 7.0)) : 1.0; };
        return {step(size(0)), step(size(1)), step(size(2))};
    }
};

// What a wheel is made like, from its mesh and the axis it turns about (its own). False: it isn't round.
struct WheelShape {
    V3 middle, axle;
    double radius = 0, half_width = 0;
};
inline bool wheel_shape(const MeshShape& s, V3 axis, WheelShape& w)
{
    if (!s.known || !(len(axis) > 0.5)) return false;
    const double size[3] = {std::fabs(axis.x), std::fabs(axis.y), std::fabs(axis.z)};
    const int k = size[0] > size[1] && size[0] > size[2] ? 0 : size[1] > size[2] ? 1 : 2;
    if (size[k] < 0.94) return false; // (wheels are made along their mesh's own axes)
    const double lo[3] = {s.lo.x, s.lo.y, s.lo.z}, hi[3] = {s.hi.x, s.hi.y, s.hi.z};
    const int a = (k + 1) % 3, b = (k + 2) % 3;
    const double wide = hi[a] - lo[a], tall = hi[b] - lo[b];
    if (!(wide > 0.15 && wide < 7) || std::min(wide, tall) < 0.88 * std::max(wide, tall)) return false;
    double mid[3] = {(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2}, axle[3] = {};
    axle[k] = 1;
    w.middle = {mid[0], mid[1], mid[2]}, w.axle = {axle[0], axle[1], axle[2]};
    w.radius = (wide + tall) / 4, w.half_width = std::max((hi[k] - lo[k]) / 2, 0.02);
    // (round, not square: next to nothing in the corners)
    for (const V3& p : s.points) {
        const V3 d = p - w.middle;
        const V3 q = d - w.axle * dot(d, w.axle);
        if (len(q) > w.radius * 1.12) return false;
    }
    return w.half_width < w.radius * 2.5;
}

// A link of a tank's track: the game has five, each of a size of its own (its own space: along the track, across it, inward).
inline bool track_link(const MeshShape& s)
{
    if (!s.known) return false;
    static constexpr double kLinks[5][6] = {{-0.180, 0.136, -0.125, 0.125, -0.039, 0.121}, {-0.180, 0.136, -0.250, 0.250, -0.039, 0.121}, {-0.301, 0.224, -0.250, 0.250, -0.065, 0.201},
                                            {-0.295, 0.229, -0.375, 0.375, -0.065, 0.201}, {-0.409, 0.322, -0.625, 0.625, -0.090, 0.281}};
    const double box[6] = {s.lo.x, s.hi.x, s.lo.y, s.hi.y, s.lo.z, s.hi.z};
    for (const auto& k : kLinks)
        if (std::equal(box, box + 6, k, [](double a, double b) { return std::fabs(a - b) < 0.004; })) return true;
    return false;
}
inline LinkPose link_as_drawn(const MeshShape& s, const Placed& p)
{
    LinkPose l;
    l.middle = p.point((s.lo + s.hi) * 0.5);
    const V3 size = (s.hi - s.lo) * 0.5;
    const double half[3] = {size.x, size.y, size.z};
    V3* const to[3] = {&l.x, &l.y, &l.z};
    for (int k = 0; k < 3; ++k) {
        const V3 a = p.way({k == 0 ? 1.0 : 0.0, k == 1 ? 1.0 : 0.0, k == 2 ? 1.0 : 0.0});
        const double n = len(a);
        *to[k] = a * (1 / std::max(n, 1e-9)), l.half[k] = float(half[k] * n);
    }
    l.packed = 0;
    return l;
}
// The snow on the links: as much as any wheel has that runs in the same track (some of them never touch the ground). Those without are left out.
inline void snow_on_links(std::vector<LinkPose>& links, const std::vector<WheelPose>& tyres)
{
    for (LinkPose& l : links) {
        l.packed = 0;
        for (const WheelPose& t : tyres)
            if (const V3 d = l.middle - t.at; len(d) < 9 && std::fabs(dot(d, t.axle)) < t.half_width + 0.15 && std::fabs(dot(l.y, t.axle)) > 0.9) l.packed = std::max(l.packed, t.packed);
    }
    std::erase_if(links, [](const LinkPose& l) { return l.packed < 0.02f; });
}

// The line a blade meets the ground on, seen the way it goes: places every kStep from its left to its right.
struct BladeLine {
    static constexpr double kStep = 0.125;
    struct Place {
        V3 foot;              // foremost place at the ground
        double top = 0;       // how high the blade is there
        double raised = 0;    // its edge over the ground
    };
    std::vector<Place> places;
    bool thin = false;        // a sheet: hardly anything of it is seen from above (blade_line)
};
// A wheel's size as it is drawn: parts edited by hand are stretched, bent or shrunk to nothing. False: no round wheel is seen there
// (nothing sticks to it and it throws nothing).
inline bool wheel_as_drawn(const WheelShape& s, const Placed& m, double& radius, double& half_width)
{
    const V3 side = std::fabs(s.axle.x) < 0.5 ? V3{1, 0, 0} : V3{0, 1, 0};
    const V3 other = cross(s.axle, side);
    const V3 a = m.way(s.axle), b = m.way(side), c = m.way(other);
    const double along = len(a), one = len(b), two = len(c);
    if (!std::isfinite(along + one + two) || along < 1e-4 || std::min(one, two) < 1e-4) return false;
    if (std::min(one, two) < 0.88 * std::max(one, two)) return false;                          // an egg
    if (std::max({std::fabs(dot(a, b)) / (along * one), std::fabs(dot(a, c)) / (along * two), std::fabs(dot(b, c)) / (one * two)}) > 0.12) return false; // leaning
    radius = s.radius * (one + two) / 2, half_width = s.half_width * along;
    return radius > 0.08 && radius < 5 && half_width > 0.01 && half_width < 5;
}

struct SnowGround {
    std::function<bool(V3, double&)> height;   // of what stands there
    std::function<double(V3)> pressed;         // 0 untouched snow .. 1 cleared
    double lying = 0;                          // how much snow there is, 0..1
};
// reach: how high over the ground it may be (one that is at work bounces, and stays at work).
// (kBladeCuts: up to there one at work takes the snow under it; kPlainReach: what can't be anything but a blade is at work from there on, as many
// are carried a hand's breadth over the ground: it must not depend on whether it has dipped; kBladeEnds: how high an end of one held askew may be)
constexpr double kBladeReach = 0.16, kBladeBounce = 0.38, kBladeCuts = 0.24, kPlainReach = 0.26, kBladeEnds = 0.60;
// A part of its own that can't be anything but a blade: wide across its way, thin along it, upright. (A car's body is longer than it is wide.)
inline bool plain_blade(const MeshShape& s, const Placed& m, V3 heading)
{
    const double flat = std::hypot(heading.x, heading.z);
    if (!s.known || flat < 1e-6) return false;
    const V3 side[3] = {m.way({s.hi.x - s.lo.x, 0, 0}), m.way({0, s.hi.y - s.lo.y, 0}), m.way({0, 0, s.hi.z - s.lo.z})};
    double high = 0, longest = 0;
    int k = 0;
    for (int i = 0; i < 3; ++i) {
        high += std::fabs(side[i].y);
        if (const double l = std::hypot(side[i].x, side[i].z); l > longest) longest = l, k = i;
    }
    if (longest < 1.2 || high < 0.25) return false;
    const V3 way = {side[k].x / longest, 0, side[k].z / longest};
    double deep = 0;                                                       // across its long way
    for (int i = 0; i < 3; ++i) if (i != k) deep += std::fabs(side[i].x * way.z - side[i].z * way.x);
    return deep < std::min(0.5 * longest, 1.8) && std::fabs(way.x * heading.x + way.z * heading.z) < 0.87 * flat;
}
// ends: beside what is at the ground, how high the rest of it may be (0: no higher than that).
inline BladeLine blade_line(const MeshShape& s, const Placed& m, V3 heading, const SnowGround& ground, double reach = kBladeReach, double ends = 0)
{
    BladeLine line;
    const double flat = std::hypot(heading.x, heading.z);
    if (!s.known || s.points.empty() || flat < 1e-6) return line;
    const V3 ahead = {heading.x / flat, 0, heading.z / flat}, right = {-ahead.z, 0, ahead.x};
    struct Bin {
        double front = -1e9, back = 1e9, y = 0, top = -1e9, raised = 0;
        double low = 1e9, low_front = 0, level = 0; // its lowest place; the ground there
        bool there = false;
    };
    constexpr int kBins = 160; // 20 m
    // (deeper than that it isn't sunk into the ground: it is under a roof, or in a tunnel)
    constexpr double kDeepest = 1.5;
    std::vector<Bin> bins(kBins);
    auto bin_of = [&](V3 p) { return int(std::floor(dot(p - m.at, right) / BladeLine::kStep)) + kBins / 2; };
    for (const V3& local : s.points) {
        const V3 p = m.point(local);
        const int i = bin_of(p);
        if (i < 0 || i >= kBins) continue;
        if (Bin& b = bins[size_t(i)]; p.y < b.low) b.low = p.y, b.low_front = dot(p - m.at, ahead);
    }
    // How far over the ground it is where it is lowest. What is stretched by hand has no more body than before: nothing holds it up, and
    // it goes through the ground, one end of it or all; there it meets the snow where it comes out of it.
    double lowest = 1e9;
    for (int i = 0; i < kBins; ++i) {
        Bin& b = bins[size_t(i)];
        if (b.low > 1e8) continue;
        const V3 p = m.at + right * ((i - kBins / 2 + 0.5) * BladeLine::kStep) + ahead * b.low_front + V3{0, b.low - m.at.y, 0};
        if (!ground.height(p, b.level) && !ground.height(p + ahead * 0.4, b.level)) continue;
        b.there = b.low - b.level > -kDeepest;
        if (b.there) lowest = std::min(lowest, b.low - b.level);
    }
    lowest = std::max(lowest, -0.06);
    for (const V3& local : s.points) {
        const V3 p = m.point(local);
        const int i = bin_of(p);
        if (i < 0 || i >= kBins) continue;
        Bin& b = bins[size_t(i)];
        if (!b.there || p.y - b.level > lowest + 0.20 || p.y - b.level < lowest) continue;
        const double front = dot(p - m.at, ahead);
        if (front > b.front) b.front = front, b.y = p.y;
        b.back = std::min(b.back, front);
    }
    auto place = [&](int i, double front, double y) { return m.at + right * ((i - kBins / 2 + 0.5) * BladeLine::kStep) + ahead * front + V3{0, y - m.at.y, 0}; };
    // On the ground there?
    std::vector<char> on(kBins, 0);
    for (int i = 0; i < kBins; ++i) {
        Bin& b = bins[size_t(i)];
        if (b.front < -1e8) continue;
        V3 p = place(i, b.front + 0.15, b.y);
        double y = 0;
        if (!ground.height(p, y) && !ground.height(p + ahead * 0.4, y)) continue;
        const double edge = std::min(b.low - b.level, b.y - y); // (its lowest place: one that leans forward is foremost farther up)
        on[size_t(i)] = edge < reach && edge > -kDeepest && y > 0.3;
        b.raised = std::max(edge, 0.0), b.y = y;
    }
    // The widest stretch without a gap of more than two.
    int best = 0, best_from = 0;
    for (int i = 0; i < kBins; ++i) {
        if (!on[size_t(i)]) continue;
        int last = i;
        for (int j = i + 1; j < kBins && j - last <= 3; ++j)
            if (on[size_t(j)]) last = j;
        if (last - i + 1 > best) best = last - i + 1, best_from = i;
        i = last;
    }
    if (best * BladeLine::kStep < 0.6) return line;
    // Held askew, one end of it is higher: that pushes too. (Else what slides there would come off in the middle of the lane.)
    if (ends > 0) {
        std::vector<Bin> more = bins;
        for (Bin& b : more) b.front = -1e9, b.back = 1e9;
        const auto low_at = [&](int i) {                                   // over the ground there (what is known of it are places 12 cm apart: with the ones beside it)
            double low = 1e9;
            for (int k = std::max(i - 1, 0); k <= std::min(i + 1, kBins - 1); ++k) if (bins[size_t(k)].there) low = std::min(low, bins[size_t(k)].low - bins[size_t(k)].level);
            return low;
        };
        for (const V3& local : s.points) {
            const V3 p = m.point(local);
            const int i = bin_of(p);
            if (i < 0 || i >= kBins || (i >= best_from && i < best_from + best)) continue;
            Bin& b = more[size_t(i)];
            if (!b.there || p.y > b.low + 0.20) continue;
            const double front = dot(p - m.at, ahead);
            b.front = std::max(b.front, front), b.back = std::min(b.back, front);
        }
        for (const int way : {-1, 1}) {
            std::vector<int> further;
            for (int i = way < 0 ? best_from - 1 : best_from + best, gap = 0; i >= 0 && i < kBins && gap < 3; i += way) {
                Bin& b = more[size_t(i)];
                const double up = low_at(i);
                if (b.front < -1e8 || up >= ends || b.level <= 0.3) { ++gap; continue; }
                b.raised = std::max(up, 0.0), b.y = b.level, further.push_back(i), gap = 0;
            }
            if (further.size() < 3) {
                // (the last places of one that is level: known by a corner farther back, or by nothing but what is higher up. Its edge goes on in line.)
                const int end = way < 0 ? best_from : best_from + best - 1, inside = end - way * std::min(4, best - 1);
                const double slope = inside != end ? (bins[size_t(end)].front - bins[size_t(inside)].front) / (end - inside) : 0;
                std::erase_if(further, [&](int i) {
                    Bin& b = more[size_t(i)];
                    const double line_ = bins[size_t(end)].front + slope * (i - end), off = b.front - line_;
                    b.front = line_, b.raised = std::min(b.raised, bins[size_t(end)].raised);
                    return std::fabs(off) > 0.45;
                });
                if (further.empty()) continue;
            }
            for (const int i : further) bins[size_t(i)] = more[size_t(i)], on[size_t(i)] = 1;
            if (way < 0) best += best_from - further.back(), best_from = further.back();
            else best = further.back() - best_from + 1;
        }
    }
    for (const V3& local : s.points) {
        const V3 p = m.point(local);
        const int i = bin_of(p);
        if (i < best_from || i >= best_from + best || !on[size_t(i)]) continue;
        const double front = dot(p - m.at, ahead);
        if (front > bins[size_t(i)].front - 0.45) bins[size_t(i)].top = std::max(bins[size_t(i)].top, p.y);
    }
    int before = best_from, sheet = 0;
    for (int i = best_from; i < best_from + best; ++i) {
        if (!on[size_t(i)]) continue;
        sheet += bins[size_t(i)].front - bins[size_t(i)].back < 0.10 ? 1 : -1;
        for (int g = before + 1; g < i; ++g) { // (a gap: straight across)
            const double k = double(g - before) / (i - before);
            const Bin &a = bins[size_t(before)], &b = bins[size_t(i)];
            line.places.push_back({place(g, a.front + (b.front - a.front) * k, a.y + (b.y - a.y) * k), std::max(0.0, std::min(a.top - a.y, b.top - b.y)), std::max(a.raised, b.raised)});
        }
        const Bin& b = bins[size_t(i)];
        line.places.push_back({place(i, b.front, b.y), std::max(0.0, b.top - b.y), b.raised});
        before = i;
    }
    line.thin = sheet > 0;
    return line;
}
// ... as far up as it counts: at_work: it had a line a moment ago; floor: the bottom of something on wheels, no blade unless it is in the snow.
constexpr double kFloorReach = 0.05; // (snow is some 7 cm deep)
inline BladeLine blade_now(const MeshShape& s, const Placed& m, V3 heading, const SnowGround& ground, bool at_work, bool floor = false)
{
    if (floor) return blade_line(s, m, heading, ground, kFloorReach);
    const bool plain = plain_blade(s, m, heading);
    return blade_line(s, m, heading, ground, at_work ? kBladeBounce : plain ? kPlainReach : kBladeReach, plain ? kBladeEnds : 0);
}

// The front of something that isn't on the ground, seen the way it goes: a bumper, a hull, the bottom of a car. Places every kStep
// from its left to its right, on the ground; `top`: how high over it its underside is there (nothing there: far up).
inline BladeLine body_line(const MeshShape& s, const Placed& m, V3 heading, const SnowGround& ground, double highest)
{
    BladeLine line;
    const double flat = std::hypot(heading.x, heading.z);
    if (!s.known || s.points.empty() || flat < 1e-6) return line;
    const V3 ahead = {heading.x / flat, 0, heading.z / flat}, right = {-ahead.z, 0, ahead.x};
    constexpr int kBins = 240; // 30 m
    constexpr double kNone = -1e9, kFarUp = 99;
    std::vector<double> front(kBins, kNone), under(kBins, 1e9);
    auto look = [&](auto&& each) {
        for (const V3& local : s.points) {
            const V3 p = m.point(local), d = p - m.at;
            const int i = int(std::floor(dot(d, right) / BladeLine::kStep)) + kBins / 2;
            if (i >= 0 && i < kBins) each(size_t(i), dot(d, ahead), p.y);
        }
    };
    double lowest = 1e9;
    look([&](size_t, double, double y) { lowest = std::min(lowest, y); });
    look([&](size_t i, double f, double y) { if (y < lowest + highest) front[i] = std::max(front[i], f); }); // (what is far over it all pushes nothing)
    int first = -1, last = -1;
    std::vector<double> level(kBins, 0.0);
    for (int i = 0; i < kBins; ++i) {
        if (front[size_t(i)] == kNone) continue;
        const V3 at = m.at + right * ((i - kBins / 2 + 0.5) * BladeLine::kStep) + ahead * (front[size_t(i)] + 0.05);
        double y = 0;
        if (!ground.height({at.x, lowest, at.z}, y) || lowest - y > highest || lowest - y < -1) { front[size_t(i)] = kNone; continue; }
        level[size_t(i)] = y, first = first < 0 ? i : first, last = i;
    }
    if (first < 0 || last - first < 1) return line;
    look([&](size_t i, double f, double y) { if (front[i] != kNone && f > front[i] - 2.5) under[i] = std::min(under[i], y); });
    double f = front[size_t(first)], y = level[size_t(first)];
    for (int i = first; i <= last; ++i) {
        const bool there = front[size_t(i)] != kNone;
        if (there) f = front[size_t(i)], y = level[size_t(i)];
        const V3 at = m.at + right * ((i - kBins / 2 + 0.5) * BladeLine::kStep) + ahead * f;
        line.places.push_back({{at.x, y, at.z}, there ? std::max(under[size_t(i)] - y, 0.0) : kFarUp, 0});
    }
    return line;
}

// What glides: boards, skis, sleds (often on wheels nobody sees). Every stretch of the underside that is on the snow, seen the way
// it goes. A blade is thin along its way; what glides is long, or wide and longer still (a shovel's flat bottom is neither).
struct Runner {
    V3 middle, axis;          // on the ground; unit vector the long way
    double length = 0, width = 0;
    double along = 0;         // how long it is the way it goes
    bool glides = false;      // by its shape and way now (a board across its way looks like a blade: see Gliding)
};
inline std::vector<Runner> runners(const MeshShape& s, const Placed& m, V3 heading, const SnowGround& ground)
{
    std::vector<Runner> out;
    const double flat = std::hypot(heading.x, heading.z);
    if (!s.known || s.points.empty() || flat < 1e-6) return out;
    const V3 ahead = {heading.x / flat, 0, heading.z / flat}, right = {-ahead.z, 0, ahead.x};
    double low = 1e9;
    for (const V3& p : s.points) low = std::min(low, m.point(p).y);
    constexpr int kBins = 160;
    struct Bin {
        double front = -1e9, back = 1e9;
    };
    std::vector<Bin> bins(kBins);
    std::vector<V3> under;
    auto bin_of = [&](V3 p) { return int(std::floor(dot(p - m.at, right) / BladeLine::kStep)) + kBins / 2; };
    for (const V3& local : s.points) {
        const V3 p = m.point(local);
        if (p.y > low + 0.10) continue;
        const int i = bin_of(p);
        if (i < 0 || i >= kBins) continue;
        under.push_back(p);
        const double along = dot(p - m.at, ahead);
        bins[size_t(i)].front = std::max(bins[size_t(i)].front, along), bins[size_t(i)].back = std::min(bins[size_t(i)].back, along);
    }
    for (int i = 0; i < kBins && out.size() < 8; ++i) {
        if (bins[size_t(i)].front < -1e8) continue;
        int last = i;
        double deep = 0;
        int n = 0;
        for (int j = i; j < kBins && j - last <= 1; ++j)
            if (bins[size_t(j)].front > -1e8) last = j, deep += bins[size_t(j)].front - bins[size_t(j)].back, ++n;
        // Its middle and its long way, from the places on the ground.
        V3 sum;
        size_t count = 0;
        for (const V3& p : under)
            if (const int b = bin_of(p); b >= i && b <= last) sum = sum + p, ++count;
        const V3 middle = sum * (1.0 / double(std::max<size_t>(count, 1)));
        double xx = 0, zz = 0, xz = 0;
        for (const V3& p : under)
            if (const int b = bin_of(p); b >= i && b <= last) {
                const V3 d = p - middle;
                xx += d.x * d.x, zz += d.z * d.z, xz += d.x * d.z;
            }
        const double turn = 0.5 * std::atan2(2 * xz, xx - zz);
        Runner r;
        r.middle = middle, r.axis = {std::cos(turn), 0, std::sin(turn)};
        const V3 cross_way = {-r.axis.z, 0, r.axis.x};
        double most = 0, wide = 0;
        for (const V3& p : under)
            if (const int b = bin_of(p); b >= i && b <= last) most = std::max(most, std::fabs(dot(p - middle, r.axis))), wide = std::max(wide, std::fabs(dot(p - middle, cross_way)));
        r.length = 2 * most, r.width = std::max(2 * wide, 0.05);
        const double across = (last - i + 1) * BladeLine::kStep, along = deep / std::max(n, 1);
        double y = 0;
        if (count && ground.height(middle, y) && y > 0.3 && low - y < 0.25 && low - y > -0.8) {
            r.middle.y = y, r.along = along;
            r.glides = along > 0.7 && (across <= 0.75 || (across < 2.2 && along > 1.2 * across));
            out.push_back(r);
        }
        i = last;
    }
    return out;
}
// Whether a part is one that glides, from how it has gone so far: it takes some looks to be sure, and a board thrown across its way to
// brake stays a board for some seconds.
struct Gliding {
    double sure = 0;
    bool look(const std::vector<Runner>& now)
    {
        if (!now.empty()) {
            const bool all = std::all_of(now.begin(), now.end(), [](const Runner& r) { return r.glides; });
            sure = std::clamp(sure + (all ? 1.0 : -0.1), 0.0, 40.0);
        }
        return sure >= 3;
    }
};

// The spray of a blade by its speed. The heap does the talking: a good part of the blade stays in
// sight, however fast it goes.
struct PlowSpray {
    SprayStyle style;
    double up = 0, side = 0;
    float force = 0;
};
inline PlowSpray plow_spray(double speed)
{
    static constexpr double kNone = 1.5, kFull = 8.0, kLess = 0.8;
    double t = std::clamp((speed - kNone) / (kFull - kNone), 0.0, 1.0);
    t = t * t * (3 - 2 * t);
    const double k = t * kLess; // 1 would be B
    auto mix = [k](double a, double b) { return float(a + (b - a) * k); };
    PlowSpray p;
    SprayStyle& s = p.style;
    s.powder = mix(0.02, 0.10), s.powder_size = mix(0.35, 0.50), s.powder_life = mix(0.5, 0.7), s.rise = 0.07f, s.drag = mix(2.6, 2.2), s.flat = 1;
    s.sheet = mix(0.6, 1.2), s.sheet_size = mix(0.09, 0.15), s.clumps = mix(0.35, 0.50), s.clump_size = mix(0.030, 0.040), s.grains = mix(0.4, 1.0), s.spread = mix(0.12, 0.14);
    p.up = mix(0.6, 2.5), p.side = mix(0.6, 2.8), p.force = float(std::min(t * 3, 1.0)) * mix(0.55, 0.90);
    return p;
}

// Everything that throws snow around the camera, from frame to frame.
class Thrower {
public:
    struct Wheel {            // where one is now
        uint64_t mesh = 0;
        V3 at, axle;          // unit vector
        double radius = 0, half_width = 0, turned = 0;
        double under = 0;     // what it runs on between it and the ground: a track's links
        V3 speed;             // metres a second: at first; from then on how it goes itself is seen here (what is told is of all of its
        double spin = 0;      // make together, a parked car's too); radians a second, the same
    };
    struct Blade {
        uint64_t mesh = 0;
        V3 at, speed;
        BladeLine line;       // empty: off the ground, or not looked at now
        bool here = false;    // the line is of now
        bool loose = false;   // only where it is: it has no line just now (it is up, or goes the way it is long)
        V3 heading;           // the way it goes or, standing, last went (flat); none: by its speed
        std::vector<std::pair<uint64_t, Placed>> parts; // the meshes it is made of, and where they are: what lies before it goes with one of them
    };
    // Something else that goes along low over the ground and that a pile is in the way of: a bumper, the bottom of a car or a hull.
    struct Body {
        BladeLine line;       // (its feet are on the ground; `top`: how high its underside is there)
        V3 speed;
    };
    struct Glider {
        V3 speed;
        std::vector<Runner> runners;
    };
    struct Rotor {
        V3 at;
        double radius = 0, spin = 0;
    };
    // From where it is looked at, and how far away what throws snow is still told of: a blade that is no longer in the lists there has
    // only gone out of sight, with the snow before it.
    V3 eye;
    bool looked = true;       // things were drawn this frame: what isn't among them isn't there
    double sees = 1e9;
    // One frame. The lists are all there is now.
    void step(double dt, const SnowGround& ground, Piles& piles, const std::vector<Wheel>& wheels, const std::vector<Blade>& blades, const std::vector<Rotor>& rotors, const std::vector<Glider>& gliders = {},
              const std::vector<Body>& bodies = {})
    {
        dt = std::clamp(dt, 0.0, 0.25);
        clock_ += dt;
        for (auto* list : {&wheel_events_, &blade_events_, &rotor_events_, &glide_events_}) {
            for (SprayEvent& e : *list) e.age += float(dt);
            const float most = list == &rotor_events_ ? 2.0f : 1.8f;
            std::erase_if(*list, [&](const SprayEvent& e) { return e.age > most; });
        }
        std::vector<Wheel> on = wheels;
        roll(dt, ground, on);
        for (const Wheel& w : on) flatten(ground, piles, w, dt);
        for (const Body& b : bodies) push_on(ground, piles, b.line, b.speed, dt);
        plow(dt, ground, piles, blades, on);
        piles.step(dt, ground.height);
        piles.look_over(eye, ground.height);
        glide(dt, ground, gliders);
        blow(dt, ground, rotors);
    }
    void clear() { *this = Thrower{}; }
    // Nothing was drawn for so many seconds (another window was in front; clock_ goes on by a tenth of one at most): what was rolling has
    // rolled on, as far as it can have come by itself. Called before the first step after it.
    void paused(double seconds)
    {
        for (Known& k : known_) k.reach = 1.5 + std::hypot(k.speed.x, k.speed.z) * std::min(seconds, 20.0), k.reach_until = clock_ + 3;
    }
    const std::vector<SprayEvent>& wheel_events() const { return wheel_events_; }
    const std::vector<SprayEvent>& blade_events() const { return blade_events_; }
    const std::vector<SprayEvent>& rotor_events() const { return rotor_events_; }
    const std::vector<SprayEvent>& glide_events() const { return glide_events_; }
    SprayStyle glide_style() const { return wheel_spray(glide_speed_).style; }
    SprayStyle wheel_style() const { return wheel_spray(wheel_speed_).style; }
    SprayStyle blade_style() const { return plow_spray(blade_speed_).style; }
    static SprayStyle rotor_style()
    {
        SprayStyle s;
        s.powder = 0.62f, s.powder_size = 1.25f, s.powder_life = 1.6f, s.rise = 0.30f, s.drag = 1.3f, s.flat = 0.55f, s.stretch = 2.0f, s.sheet = 0, s.clumps = 0, s.clump_size = 0.02f, s.grains = 1, s.spread = 0.17f;
        return s;
    }
    // Tyres with snow in them.
    const std::vector<WheelPose>& tyres() const { return tyres_; }
    // What blades have before them: each a line of rows.
    struct Heap {
        std::vector<PileRow> rows;
        float rolled = 0;     // how far it has rolled over itself, radians
    };
    const std::vector<Heap>& heaps() const { return heaps_; }
    // Cubic metres before all blades (for the checks and the log).
    double carried() const
    {
        double sum = 0;
        for (const Pushed& p : pushed_) sum += p.load() + p.off[0] + p.off[1];
        return sum;
    }
    double cut_so_far() const { return cut_volume_; } // cubic metres blades took off the ground
    // Snow on the ground as a blade gets it: how deep it is on average where most lies, and how much of that is left pushed together.
    static constexpr double kDeep = 0.07, kPacked = 0.6;
    bool idle() const { return wheel_events_.empty() && blade_events_.empty() && rotor_events_.empty() && glide_events_.empty() && tyres_.empty() && heaps_.empty(); }

private:
    static constexpr size_t kMostWheelEvents = 520, kMostBladeEvents = 420, kMostRotorEvents = 620, kMostGlideEvents = 320;
    static constexpr double kStep = BladeLine::kStep;
    static constexpr double kPlainSight = 26;      // metres from the eye: what is there is drawn from above, whoever looks where (it is out to some 38)
    static constexpr int kBins = 216, kMiddle = kBins / 2; // along a blade: 27 m
    static constexpr size_t kMostBlades = 16;
    struct Known {
        uint64_t mesh = 0;
        V3 at;
        TyreSnow snow;
        double seen = 0, due = 0, radius = 0, turned = 0, spin = 0;
        V3 speed;             // its own
        bool now = false;
        double reach = 0, reach_until = 0; // after a pause: how far off it may be, metres, and until when that holds
    };
    struct Bin {              // a step of a blade's width
        V3 foot;              // foremost place at the ground, in its mesh's own space
        double top = 0;       // how high the blade is there
        double raised = 0;    // its edge over the ground
        double load = 0;      // snow before it, square metres (cut through along the way)
        double age = 1e9;     // seconds since the blade was seen there
    };
    struct Pushed {           // a blade at work
        uint64_t mesh = 0;
        V3 at, speed;
        double seen = 0, due = 0;
        Placed pose, before;      // of its mesh, now and a frame ago
        V3 facing;                // the way it pushes (none: not known yet)
        double back = 0;          // metres it has gone the other way since
        bool backs = false;       // it goes toward the wheels of its vehicle: there is little room before it
        V3 wheels;                // where those are from it, as it is turned; none known yet: 0
        V3 inner;                 // the way to its end that meets another blade's, as it is turned; none: 0
        bool second = false;      // ... which is before it: what comes off that one lies against this end
        double gone = 0;          // metres since it began to go this way
        double ends = 0;          // how fast its ends go round its middle, m/s
        Placed on;                // where it was when it was last seen on the ground
        uint64_t part = 0;
        bool rests = false;       // it has begun to go the other way: its heap is where it was then
        Placed rested;
        bool framed = false;
        V3 axis, front;           // along it and before it, in its mesh's own space
        std::vector<Bin> bins;
        double fresh = 0;         // how much of what it goes over is snow it cuts, 0..1
        double rolled = 0;
        std::vector<PileRow> rows; // as it is drawn
        double off[2] = {}, clod[2] = {0.004, 0.006}; // on its way off each end; how much of it comes off at once
        bool holds() const { return std::any_of(bins.begin(), bins.end(), [](const Bin& b) { return b.load > 1e-4; }); }
        double load() const { double sum = 0; for (const Bin& b : bins) sum += b.load * kStep; return sum; }
    };
    // A blade's line in the world: bins lo..hi without a gap.
    struct Line {
        int lo = 0, hi = -1;
        std::vector<V3> foot, out, along; // by bin
        V3 at, axis;              // where bin kMiddle would be on the axis, and the axis: flat
        bool none() const { return hi - lo < 2; }
        // A place's share along the blade, in bins, and how far before the blade it is. False: beside it.
        bool look(double x, double z, double& bin, double& before, double beyond = 0.5) const
        {
            bin = ((x - at.x) * axis.x + (z - at.z) * axis.z) / kStep + kMiddle;
            if (!(bin >= lo - beyond && bin <= hi + beyond)) return false;
            const double b = std::clamp(bin, double(lo), double(hi));
            const int i = std::min(int(b), hi - 1);
            const double f = b - i;
            const V3 &p = foot[size_t(i)], &q = foot[size_t(i) + 1], &n = out[size_t(f < 0.5 ? i : i + 1)];
            before = (x - (p.x + (q.x - p.x) * f)) * n.x + (z - (p.z + (q.z - p.z) * f)) * n.z;
            return true;
        }
    };

    double chance() { state_ = state_ * 1664525u + 1013904223u; return double((state_ >> 8) & 0xffffff) / 16777216.0; }
    void add(std::vector<SprayEvent>& to, V3 at, V3 velocity, V3 across, double strength, double ground, double age = 0)
    {
        SprayEvent e;
        e.at = at, e.velocity = velocity, e.across = across, e.strength = float(strength), e.ground = float(ground), e.age = float(age), e.seed = ++seed_ * 7919u;
        to.push_back(e);
    }

    // Which of the wheels known so far each one is (null: a new one): the nearest pairs first, as far as each can have come since it was last
    // seen; then those whose mesh is another now (what broke is built anew, within a frame or two).
    // What was in plain sight and is gone is gone: something else of the same make that comes out of a workbench there has clean tyres.
    std::vector<Known*> who_is_who(const std::vector<Wheel>& wheels)
    {
        std::erase_if(known_, [&](const Known& k) {
            const double gone = clock_ - k.seen, limit = std::hypot(k.speed.x, k.speed.z) < 0.3 ? 0.2 : 1.0; // (one that is on its way: a moment longer)
            return looked && k.reach_until <= clock_ && gone > limit && std::hypot(k.at.x - eye.x, k.at.z - eye.z) < kPlainSight;
        });
        if (known_.size() + wheels.size() > 256) std::erase_if(known_, [&](const Known& k) { return clock_ - k.seen > 1; });
        known_.reserve(256 + 1);                                           // (they stay where they are while new ones come)
        std::vector<Known*> whose(wheels.size(), nullptr);
        struct Pair {
            double away;
            size_t wheel;
            Known* known;
        };
        std::vector<Pair> pairs;
        for (int round = 0; round < 2; ++round) {
            pairs.clear();
            for (size_t i = 0; i < wheels.size(); ++i) {
                if (whose[i]) continue;
                const Wheel& w = wheels[i];
                for (Known& k : known_) {
                    const double gone = clock_ - k.seen, fast = len(k.speed); // seconds
                    if (k.now || (round == 0 ? k.mesh != w.mesh : k.mesh == w.mesh || gone > 0.15 || std::fabs(k.radius - w.radius) > 0.1 * w.radius)) continue;
                    // (hit, it can be some 10 m/s faster or slower at once; put from its roof on its wheels it jumps by almost a metre; one that
                    // stood hasn't gone anywhere)
                    double most = std::max(0.35 + fast * std::min(gone, 2.0) + 10 * std::min(gone, fast < 0.3 ? 0.1 : 1.0), gone < 0.11 ? 1.0 : 0.0);
                    if (round == 0 && k.reach_until > clock_) most = std::max(most, k.reach);
                    if (round == 1) most = std::min(most, 0.6);
                    if (const double d = len(k.at + k.speed * std::min(gone, 0.5) - w.at); d < most) pairs.push_back({d, i, &k});
                }
            }
            std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return a.away < b.away; });
            for (const Pair& p : pairs)
                if (!whose[p.wheel] && !p.known->now) whose[p.wheel] = p.known, p.known->now = true, p.known->mesh = wheels[p.wheel].mesh;
        }
        return whose;
    }
    void roll(double dt, const SnowGround& ground, std::vector<Wheel>& wheels)
    {
        for (Known& k : known_) k.now = false;
        tyres_.clear();
        double fastest = 0;
        // (many wheels share what there may be of events)
        const double every = std::max(1.0 / 42, double(wheels.size()) * 3 * 1.0 / double(kMostWheelEvents));
        const std::vector<Known*> whose = who_is_who(wheels);
        for (size_t i = 0; i < wheels.size(); ++i) {
            Wheel& w = wheels[i];
            Known* mine = whose[i];
            if (!mine) {
                if (known_.size() >= 256) continue;
                mine = &known_.emplace_back();
                mine->mesh = w.mesh;                                    // (how fast others of its make go says nothing of it)
            } else if (mine->reach_until > 0) {                         // (how fast it went meanwhile isn't known: as it goes now)
                mine->speed = w.speed, mine->spin = w.spin, mine->reach_until = 0;
            } else if (const double gone = clock_ - mine->seen; gone > 1e-4) {
                const double soon = 1 - std::exp(-gone / 0.06);
                mine->speed = mine->speed + ((w.at - mine->at) * (1 / gone) - mine->speed) * soon;
                if (gone < 0.1) mine->spin += (std::remainder(w.turned - mine->turned, 6.283185307179586) / gone - mine->spin) * soon;
            }
            Known& k = *mine;
            k.turned = w.turned;
            w.speed = len(k.speed) > 0.25 ? k.speed : V3{}, w.spin = std::fabs(k.spin) > 0.3 ? k.spin : 0; // (places are only known to some millimetres)
            k.now = true, k.at = w.at, k.seen = clock_, k.radius = w.radius;
            const double flat = std::hypot(w.speed.x, w.speed.z), rim = std::fabs(w.spin) * w.radius;
            double y = 0;
            const bool known = ground.height(w.at, y), touches = known && y > 0.3 && w.at.y - w.radius - y < 0.15 + w.under && w.at.y - w.radius - y > -0.8;
            // Which way it goes; one that only spins throws the way its tread moves.
            V3 ahead = flat > 0.4 ? V3{w.speed.x / flat, 0, w.speed.z / flat} : V3{};
            const double pressed = touches ? ground.pressed(w.at + ahead * (w.radius + 0.5)) : 1;
            const bool bare = pressed > 0.74;
            const double snow = touches && !bare ? ground.lying * (1 - 0.6 * std::clamp(pressed / 0.6, 0.0, 1.0)) : 0;
            if (touches) k.snow.roll(flat * dt, snow);
            const float packed = k.snow.packed() * float(std::min(ground.lying * 4, 1.0));
            if (packed > 0.02f) {
                WheelPose p;
                p.at = w.at, p.axle = w.axle, p.radius = float(w.radius), p.half_width = float(w.half_width), p.turned = float(w.turned), p.packed = packed;
                tyres_.push_back(p);
            }
            const double speed = std::max(flat, std::min(rim, 12.0));
            const WheelSpray spray = wheel_spray(speed);
            if (snow < 0.05 || spray.force <= 0 || flat < 0.4) { k.due = 0; continue; }
            fastest = std::max(fastest, speed);
            const V3 aside = {-ahead.z, 0, ahead.x};
            const double v = std::min(flat, 15.0), size = std::clamp(w.radius / 0.48, 0.5, 2.2), strength = spray.force * std::min(1.0, 0.35 + snow);
            for (k.due += dt; k.due >= every; k.due -= every) {
                const double late = k.due - every;                         // (seconds ago)
                const V3 at = w.at - w.speed * late;
                const double turn = 1.5707963 * spray.fan * std::pow(chance(), 2.4), g = 0.7 + 0.6 * chance(), gust = 0.75 + 0.5 * chance();
                add(wheel_events_, V3{at.x, y + w.radius * (1 - 0.96 * std::cos(turn)), at.z} - ahead * (w.radius * 0.96 * std::sin(turn)),
                    ahead * (v * (1 - std::cos(turn)) + 0.6) + aside * (0.25 * (chance() - 0.5)) + V3{0, v * std::sin(turn) * 0.62 + 0.4 * gust, 0}, aside * (w.half_width * 0.85), strength * g, y, late);
                for (int o = -1; o <= 1; o += 2) {
                    const double h = 0.6 + 0.8 * chance();
                    add(wheel_events_, V3{at.x, y + 0.05, at.z} + ahead * (0.25 * w.radius) + aside * (o * w.half_width), aside * (o * spray.side * h * std::sqrt(size)) + ahead * (v * 0.22) + V3{0, spray.up * h * std::sqrt(size), 0},
                        ahead * 0.10, strength * h * 0.65, y, late);
                }
            }
        }
        if (wheel_events_.size() > kMostWheelEvents) wheel_events_.erase(wheel_events_.begin(), wheel_events_.end() - ptrdiff_t(kMostWheelEvents));
        std::erase_if(known_, [&](const Known& k) { return clock_ - k.seen > 60; });
        if (fastest > 0) wheel_speed_ += (fastest - wheel_speed_) * (1 - std::exp(-dt / 0.3));
    }

    // What stands of a pile is flattened by what drives over it.
    void flatten(const SnowGround& ground, Piles& piles, const Wheel& w, double dt)
    {
        const double way = std::hypot(w.speed.x, w.speed.z) * dt;
        if (piles.empty() || !piles.any(w.at.x - 1 - way, w.at.z - 1 - way, w.at.x + 1 + way, w.at.z + 1 + way)) return;
        double y = 0;
        if (!(piles.ground(w.at.x, w.at.z, y) || ground.height(w.at, y)) || std::fabs(w.at.y - w.radius - y) > 0.35) return;
        V3 side = {w.axle.x, 0, w.axle.z};
        side = side * (1 / std::max(len(side), 1e-6));
        const V3 ahead = {-side.z, 0, side.x};
        for (int i = 0, n = std::clamp(int(way / 0.25) + 1, 1, 12); i < n; ++i)
            piles.press(V3{w.at.x, y, w.at.z} - w.speed * (dt * i / n), ahead, side, std::min(0.45 * w.radius + 0.08, 0.6), w.half_width + 0.02, ground.height);
    }
    // A pile in the way of something that isn't a blade at work: what is higher than its underside goes on before it, on the ground.
    void push_on(const SnowGround& ground, Piles& piles, const BladeLine& line, V3 speed, double dt)
    {
        const double v = std::hypot(speed.x, speed.z);
        if (v < 0.05 || line.places.size() < 2 || piles.empty()) return;
        const V3 ahead = {speed.x / v, 0, speed.z / v}, right = {-ahead.z, 0, ahead.x};
        const double way = std::min(v * dt, 3.0), from = dot(line.places.front().foot, right);
        const int n = int(line.places.size());
        double x0 = 1e18, x1 = -1e18, z0 = 1e18, z1 = -1e18;
        for (const auto& q : line.places) x0 = std::min(x0, q.foot.x), x1 = std::max(x1, q.foot.x), z0 = std::min(z0, q.foot.z), z1 = std::max(z1, q.foot.z);
        const double behind = 0.6, more = way + behind + 0.15; // (what slides back under it is pushed out again)
        if (!piles.any(x0 - more, z0 - more, x1 + more, z1 + more)) return;
        moved_.assign(size_t(n), 0.0);
        for (long long z = Piles::cell_of(z0 - more); z <= Piles::cell_of(z1 + more); ++z)
            for (long long x = Piles::cell_of(x0 - more); x <= Piles::cell_of(x1 + more); ++x) {
                const V3 c = {Piles::middle_of(x), 0, Piles::middle_of(z)};
                const int i = int(std::lround((dot(c, right) - from) / kStep));
                if (i < 0 || i >= n) continue;
                const auto& q = line.places[size_t(i)];
                const double d = dot(c - q.foot, ahead);
                if (d > 0.07 || d < -way - behind) continue;
                const float h = piles.peek(x, z), stays = float(q.top);
                if (h <= std::max(stays, 0.012f)) continue;                // (a film nobody sees stays)
                piles.raise(x, z, stays - h, q.foot.y, ground.height);
                moved_[size_t(i)] += (h - stays) * Piles::kCell * Piles::kCell;
            }
        // (a lot of it reaches farther: it lies no higher than a bumper pushes it)
        for (int i = 0; i < n; ++i)
            if (const double much = moved_[size_t(i)]; much > 0)
                for (int k = 0, parts = std::clamp(int(std::ceil(much / (0.24 * kStep * 0.20))), 1, 8); k < parts; ++k)
                    piles.add(line.places[size_t(i)].foot + ahead * (0.17 + 0.20 * k), much / parts, 0.13, ground.height);
    }

    static uint32_t by_place(V3 at)
    {
        uint64_t h = Piles::key_of((long long)std::floor(at.x / 0.20), (long long)std::floor(at.z / 0.20));
        h ^= h >> 33, h *= 0xff51afd7ed558ccdull, h ^= h >> 33, h *= 0xc4ceb9fe1a85ec53ull;
        return uint32_t(h >> 32);
    }
    // How a load lies before the blade: its height and how far it reaches. (A slope from the blade down to the toe: at u of its way there
    // 1 - u^kFalls of its height; kFills of the box around it.)
    static constexpr double kFalls = 1.6, kFills = kFalls / (kFalls + 1), kReach = 1.35;
    static double falls(double u) { return u >= 1 ? 0 : 1 - std::pow(u, kFalls); }
    // (A little over the blade's top, never more: what else there is lies farther out, as far as there is room; the rest goes on
    // along the blade and off its ends. Nothing gets behind it.)
    static void room_of(double top, bool backs, double& high, double& deep)
    {
        high = backs ? std::clamp(0.8 * top, 0.10, 0.22) : std::clamp(top + 0.05, 0.24, 1.10);
        deep = backs ? 0.42 : 0.60 + 1.25 * high;
    }
    static void heap_of(double load, double top, bool backs, double& high, double& wide)
    {
        double deep = 0;
        room_of(top, backs, high, deep);
        high = std::min(std::sqrt(std::max(load, 0.0) / (kFills * kReach)), high);
        wide = high > 1e-6 ? load / (kFills * high) : 0;
    }
    static double most_of(double top, bool backs) { double high = 0, deep = 0; room_of(top, backs, high, deep); return kFills * high * deep; }

    // ... all along it, evened out: a blade is built of parts, one before the other and higher than the next, the snow before it is one heap.
    static void shape_of(const Pushed& p, const Line& l, std::vector<double>& high, std::vector<double>& wide)
    {
        high.assign(kBins, 0.0), wide.assign(kBins, 0.0);
        std::vector<double> h(kBins, 0.0), toe(kBins, 0.0), face(kBins, 0.0), full(kBins, 0.0);
        const V3 out = l.out[size_t((l.lo + l.hi) / 2)];
        auto load = [&](int k) { return k < l.lo || k > l.hi ? 0.0 : p.bins[size_t(k)].load; };
        for (int k = l.lo; k <= l.hi; ++k) {
            const double a = 0.25 * load(k - 1) + 0.5 * load(k) + 0.25 * load(k + 1);
            double w = 0;
            heap_of(a, p.bins[size_t(k)].top, p.backs, h[size_t(k)], w);
            face[size_t(k)] = dot(l.foot[size_t(k)] - l.at, out), toe[size_t(k)] = face[size_t(k)] + w, full[size_t(k)] = a > 0.0006;
        }
        constexpr int kEven = 5;                                           // places to each side
        for (int k = l.lo; k <= l.hi; ++k) {
            if (full[size_t(k)] <= 0) continue;
            double sum = 0, hs = 0, ts = 0;
            for (int o = std::max(k - kEven, l.lo); o <= std::min(k + kEven, l.hi); ++o)
                if (full[size_t(o)] > 0) { const double w = kEven + 1 - std::abs(o - k); sum += w, hs += w * h[size_t(o)], ts += w * toe[size_t(o)]; }
            high[size_t(k)] = hs / sum, wide[size_t(k)] = std::max(ts / sum - face[size_t(k)], 0.6 * high[size_t(k)]);
        }
    }

    static bool lay_out(const Pushed& p, const Placed& pose, Line& l)
    {
        l.lo = kBins, l.hi = -1;
        for (int k = 0; k < int(p.bins.size()); ++k)
            if (p.bins[size_t(k)].age < 0.3) l.lo = std::min(l.lo, k), l.hi = k;
        if (l.none()) return false;
        l.foot.assign(kBins, {}), l.out.assign(kBins, {}), l.along.assign(kBins, {});
        auto flat = [](V3 v) { v.y = 0; return v * (1 / std::max(len(v), 1e-9)); };
        l.axis = flat(pose.way(p.axis)), l.at = pose.at;
        const V3 front = flat(pose.way(p.front));
        int last = l.lo;
        for (int k = l.lo; k <= l.hi; ++k) {
            const Bin& b = p.bins[size_t(k)];
            if (b.age >= 0.3) continue;
            l.foot[size_t(k)] = pose.point(b.foot);
            for (int g = last + 1; g < k; ++g) l.foot[size_t(g)] = l.foot[size_t(last)] + (l.foot[size_t(k)] - l.foot[size_t(last)]) * (double(g - last) / (k - last));
            last = k;
        }
        for (int k = l.lo; k <= l.hi; ++k) {
            const V3 t = flat(l.foot[size_t(std::min(k + 4, l.hi))] - l.foot[size_t(std::max(k - 4, l.lo))]);
            V3 n = {-t.z, 0, t.x};
            if (dot(n, front) < 0) n = n * -1.0;
            l.along[size_t(k)] = t, l.out[size_t(k)] = n;
        }
        return true;
    }

    // From one of its parts to another, as they are now: everything stays where it is.
    static void hand_over(Pushed& p, const Placed& from, const Placed& to)
    {
        auto point = [&](V3 v, const Placed& a, const Placed& b) { return b.back(a.point(v) - b.at); };
        Placed before = to;                                                // (where the new one was a frame ago: as far back as the old one)
        before.at = to.at - (from.at - p.before.at);
        Placed rested = to;
        rested.at = to.at - (from.at - p.rested.at);
        for (Bin& b : p.bins) if (b.age < 1e8) b.foot = point(b.foot, from, to);
        p.axis = to.back(from.way(p.axis)), p.front = to.back(from.way(p.front)), p.wheels = to.back(from.way(p.wheels)), p.inner = to.back(from.way(p.inner));
        p.before = before, p.rested = rested;
    }

    // Whether it pushes the way it goes now. Going the other way, it leaves what it has where it is, once it is a hand's breadth from it,
    // and begins anew: with little room before it if it goes toward its vehicle's wheels.
    bool pushes(Pushed& p, const Blade& b, const SnowGround& ground, Piles& piles, const std::vector<Wheel>& wheels, V3 ahead, double way)
    {
        const bool known = len(p.facing) > 0.5;
        if (known && dot(p.facing, ahead) < 0.1) {
            // (one that spins round turns through its heap though its middle hardly moves: its ends count)
            if (p.holds() && (p.back += way) <= 0.10 && turned(p, p.rested, p.pose) <= 0.15) return false;
            drop(p, ground, piles), p.framed = false;
        } else if (p.back > 0 && p.holds() && (p.back -= way) > 0) {
            return false;                                                  // (back to the heap it has just gone away from)
        }
        // (kept: as it turns round, its wheels are told to go the old way for a moment, and look like another vehicle's)
        if (V3 own; own_wheels(b, wheels, ahead, own)) p.wheels = p.pose.back(own);
        if (!known || !p.framed) p.backs = dot(p.pose.way(p.wheels), ahead) > 0.8;
        p.facing = ahead, p.back = 0;
        return true;
    }

    // Where the wheels of its vehicle are from it. Not those of a truck a lane over or of a car it goes toward: from the nearest on, each no
    // farther from the last than an axle is from the next; those in its own lane, if there are any.
    static bool own_wheels(const Blade& b, const std::vector<Wheel>& wheels, V3 ahead, V3& mean)
    {
        struct Near {
            V3 d;
            double along, away;
        };
        std::vector<Near> near_;
        const V3 right = {-ahead.z, 0, ahead.x};
        double half = 1.0;
        for (const auto& q : b.line.places) half = std::max(half, std::fabs(dot(q.foot - b.at, right)));
        for (const Wheel& w : wheels)
            if (const V3 d = w.at - b.at; len(w.speed - b.speed) < 4 && len(d) < 14) near_.push_back({d, dot(d, ahead), len(d)});
        const auto beside = [&](const Near& n) { return std::fabs(dot(n.d, right)) > half + 0.6; };
        if (!std::all_of(near_.begin(), near_.end(), beside)) std::erase_if(near_, beside);
        if (near_.empty()) return false;
        std::sort(near_.begin(), near_.end(), [](const Near& a, const Near& c) { return a.away < c.away; });
        double lo = near_[0].along, hi = lo;
        for (bool more = true; more;) {
            more = false;
            for (const Near& n : near_)
                if ((n.along < lo && n.along > lo - 6.0) || (n.along > hi && n.along < hi + 6.0)) lo = std::min(lo, n.along), hi = std::max(hi, n.along), more = true;
        }
        mean = {};
        int count = 0;
        for (const Near& n : near_) if (n.along >= lo && n.along <= hi) mean = mean + n.d, ++count;
        mean = mean * (1.0 / count);
        if (lo < -0.5 && hi > 0.5) mean = mean - ahead * dot(mean, ahead); // (a grader's blade, between its axles: it pushes either way)
        return true;
    }

    // How far its ends went as it turned from one pose to another, metres.
    static double turned(const Pushed& p, const Placed& from, const Placed& to)
    {
        int lo = kBins, hi = -1;
        for (int k = 0; k < int(p.bins.size()); ++k) if (p.bins[size_t(k)].age < 0.3) lo = std::min(lo, k), hi = k;
        if (hi <= lo || len(p.axis) < 0.5) return 0;
        const V3 a = from.way(p.axis), b = to.way(p.axis);
        const double across = a.x * b.z - a.z * b.x, along = a.x * b.x + a.z * b.z;
        return std::fabs(std::atan2(across, along)) * std::max(std::abs(lo - kMiddle), std::abs(hi - kMiddle)) * kStep;
    }

    // Hardly anything that it dragged back with it: no line of it is seen behind it as it goes on.
    static bool crumbs(const Pushed& p, const Line& l) { return p.backs && p.load() < 0.015 * (l.hi - l.lo + 1) * kStep; }

    // The blade goes away from what it pushed: that stays where it is, as it was.
    void drop(Pushed& p, const SnowGround& ground, Piles& piles)
    {
        Line l;
        const bool some = p.holds();
        // (where the heap was last seen: the blade has gone on a little since)
        if ((some || p.off[0] > 0 || p.off[1] > 0) && lay_out(p, p.rests ? p.rested : p.on, l) && some) {
            // (a quick one is through it before it has sunk: there it would show behind the blade)
            if (std::vector<Heap> was; std::hypot(p.speed.x, p.speed.z) + p.ends < 2.0 && !crumbs(p, l)) {
                draw(p, l, was, ground);
                for (Heap& h : was) if (sinking_.size() < 16) sinking_.push_back({std::move(h), clock_});
            }
            if (p.backs) {                                                 // (what it dragged back with it goes to the lane's sides, no ridge stays across it)
                // (not to an end where the next blade begins: that is the middle of the lane)
                const double inner = dot(p.pose.way(p.inner), l.axis);
                const int middle = inner > 0.1 ? l.hi : inner < -0.1 ? l.lo - 1 : (l.lo + l.hi) / 2;
                if (inner > 0.1) p.off[0] += std::exchange(p.off[1], 0.0);
                else if (inner < -0.1) p.off[1] += std::exchange(p.off[0], 0.0);
                for (int side = 0; side < 2; ++side) {
                    double much = std::exchange(p.off[side], 0.0);
                    for (int k = side ? middle + 1 : l.lo; k <= (side ? l.hi : middle); ++k) much += p.bins[size_t(k)].load * kStep;
                    const size_t k = size_t(side ? l.hi : l.lo);
                    if (much > 0) lay_beside(ground, piles, l.foot[k], l.along[k] * (side ? 1.0 : -1.0), l.out[k], much, 0.6, 0);
                }
            } else {
                put_down(p, l, l.lo, l.hi, ground, piles);
            }
        }
        for (int side = 0; side < 2; ++side)                              // (and what was just coming off its ends)
            if (p.off[side] > 0 && !l.none() && !l.foot.empty()) {
                const size_t k = size_t(side ? l.hi : l.lo);
                piles.add(l.foot[k] + l.along[k] * (side ? 0.2 : -0.2), p.off[side], 0.12, ground.height), p.off[side] = 0;
            }
        for (Bin& b : p.bins) b.load = 0;
        p.rows.clear();
    }
    static void forget(Pushed& p)
    {
        for (Bin& b : p.bins) b.load = 0;
        p.off[0] = p.off[1] = 0, p.rows.clear();
    }
    // The load of these bins onto the ground, in the shape it is drawn in, lumps and all.
    void put_down(const Pushed& p, const Line& l, int lo, int hi, const SnowGround& ground, Piles& piles)
    {
        double x0 = 1e18, x1 = -1e18, z0 = 1e18, z1 = -1e18, widest = 0;
        std::vector<double> high, wide, sum(kBins, 0.0);
        shape_of(p, l, high, wide);
        for (int k = lo; k <= hi; ++k) {
            const V3 f = l.foot[size_t(k)];
            widest = std::max(widest, wide[size_t(k)]);
            x0 = std::min(x0, f.x), x1 = std::max(x1, f.x), z0 = std::min(z0, f.z), z1 = std::max(z1, f.z);
        }
        struct Put {
            long long x, z;
            int bin;
            float h;
        };
        std::vector<Put> puts;
        const double more = widest * 1.1 + 0.1;
        for (long long z = Piles::cell_of(z0 - more); z <= Piles::cell_of(z1 + more); ++z)
            for (long long x = Piles::cell_of(x0 - more); x <= Piles::cell_of(x1 + more); ++x) {
                double bin = 0, d = 0;
                if (!l.look(Piles::middle_of(x), Piles::middle_of(z), bin, d, 1.0)) continue;
                const int k = std::clamp(int(std::lround(bin)), lo, hi);
                const double w = std::max(wide[size_t(k)], 1e-3), h = high[size_t(k)];
                if (bin < lo - 1.0 || bin > hi + 1.0 || d < -0.035 || d > w * 1.05 || h <= 0) continue;
                const double u = std::clamp(d / (w * 1.05), 0.0, 1.0);
                double f = h * falls(u);
                const double angle = std::atan2(d, f) - p.rolled, r = std::hypot(d, f), t = std::clamp(h / 0.10, 0.0, 1.0);
                f = std::max(0.0, f + piles.lumps.at({(bin - kMiddle) * kStep, r * std::cos(angle), r * std::sin(angle)}) * std::min(h, w) * 0.26 * t * t * (3 - 2 * t));
                if (f <= 0) continue;
                puts.push_back({x, z, k, float(f)}), sum[size_t(k)] += f * Piles::kCell * Piles::kCell;
            }
        // As much as it was (a bin is not a whole number of cells: its neighbours make up for it).
        double all = 0, there = 0;
        for (int k = lo; k <= hi; ++k) all += p.bins[size_t(k)].load * kStep, there += sum[size_t(k)];
        if (!(there > 0)) {
            for (int k = lo; k <= hi; ++k) piles.add(l.foot[size_t(k)] + l.out[size_t(k)] * 0.05, p.bins[size_t(k)].load * kStep, 0.09, ground.height);
            return;
        }
        const float scale = float(all / there);
        for (const Put& q : puts) piles.raise(q.x, q.z, q.h * scale, l.foot[size_t(q.bin)].y, ground.height);
    }

    // Where the blade is now, in its mesh's own space: its places settle there, whatever its shape is seen as from frame to frame.
    void look_at(Pushed& p, const std::vector<BladeLine::Place>& line, V3 ahead, double dt, const SnowGround& ground, Piles& piles)
    {
        auto flat = [](V3 v) { v.y = 0; return v * (1 / std::max(len(v), 1e-9)); };
        const V3 along = flat(line.back().foot - line.front().foot);
        if (p.framed && std::fabs(dot(flat(p.pose.way(p.axis)), along)) < 0.97) drop(p, ground, piles), p.framed = false; // (it was turned)
        if (!p.framed) {
            V3 n = {-along.z, 0, along.x};
            if (dot(n, ahead) < 0) n = n * -1.0;
            p.axis = p.pose.back(along), p.front = p.pose.back(n), p.framed = true;
            p.bins.assign(kBins, {});
            p.before = p.pose, p.gone = 0;
        }
        for (Bin& b : p.bins) b.age += dt;
        const V3 axis = flat(p.pose.way(p.axis));
        const double soon = 1 - std::exp(-dt / 0.10);
        auto at = [&](const BladeLine::Place& q) { return ((q.foot.x - p.pose.at.x) * axis.x + (q.foot.z - p.pose.at.z) * axis.z) / kStep + kMiddle; };
        for (size_t i = 0; i + 1 < line.size(); ++i) {
            const BladeLine::Place *a = &line[i], *b = &line[i + 1];
            double s = at(*a), e = at(*b);
            if (s > e) std::swap(s, e), std::swap(a, b);
            if (e - s > 12) continue;                                      // (a gap of more than a metre and a half)
            for (int k = int(std::ceil(s)); k <= int(std::floor(e)); ++k) {
                if (k < 1 || k >= kBins - 1) continue;
                const double f = e - s > 1e-6 ? (k - s) / (e - s) : 0;
                const V3 local = p.pose.back(a->foot + (b->foot - a->foot) * f - p.pose.at);
                const double raised = a->raised + (b->raised - a->raised) * f, top = std::max(a->top + (b->top - a->top) * f - raised, 0.0); // (its own height: a bounce makes no more room)
                p.bins[size_t(k)].raised = raised;
                Bin& bin = p.bins[size_t(k)];
                if (bin.age > 0.3 + dt) bin.foot = local, bin.top = top;
                else bin.foot = bin.foot + (local - bin.foot) * soon, bin.top += (top - bin.top) * soon;
                bin.age = 0;
            }
        }
    }

    // What it goes over and into in this frame: the snow it cuts off the ground, and piles in its way.
    void cut(Pushed& p, const Line& was, const Line& now, const SnowGround& ground, Piles& piles, double way, double wide)
    {
        std::vector<double>& got = moved_;
        got.assign(kBins, 0.0);
        std::vector<double> reach(kBins, 0.0), thin(kBins, 0.0);
        double x0 = 1e18, x1 = -1e18, z0 = 1e18, z1 = -1e18, most = 0;
        // (as far as what lies before it now comes; and what is thin before its toe goes with it: no rag of an old heap's foot stays there)
        const auto reaches = [&](int k) {
            const Bin& b = p.bins[size_t(k)];
            double h = 0, w = 0, high = 0, deep = 0;
            heap_of(b.load + got[size_t(k)] / kStep, b.top, p.backs, h, w), room_of(b.top, p.backs, high, deep);
            thin[size_t(k)] = 0.42 * std::clamp((h - 0.10) / 0.12, 0.0, 1.0);
            reach[size_t(k)] = 0.85 * std::min(w, deep) + 0.05, most = std::max(most, 0.85 * deep + 0.05 + 0.42);
        };
        struct Lies {
            long long x, z;
            int bin;
            double before;
        };
        std::vector<Lies> lies;                                            // of piles, before it
        for (int k = now.lo; k <= now.hi; ++k) {
            reaches(k);
            const V3 f = now.foot[size_t(k)];
            x0 = std::min(x0, f.x), x1 = std::max(x1, f.x), z0 = std::min(z0, f.z), z1 = std::max(z1, f.z);
        }
        constexpr double kLooks = 1.1, kArea = Piles::kCell * Piles::kCell; // metres before it the ground is looked at
        const double more = std::max(kLooks, most) + 0.1 + std::min(way, 3.0);
        const bool heaps = piles.any(x0 - more, z0 - more, x1 + more, z1 + more);
        double fresh = 0;
        const double under_it = !p.backs && len(p.wheels) > 0.5 && p.gone < 0.6 ? 0.40 : 0;
        // (one that has bounced up passes over what is lower; what clears the ground leaves no foot of a pile there either)
        const auto under = [&](int k, long long x, long long z) { const double up = p.bins[size_t(k)].raised; return up <= kBladeCuts || piles.peek(x, z) > up; };
        for (long long z = Piles::cell_of(z0 - more); z <= Piles::cell_of(z1 + more); ++z)
            for (long long x = Piles::cell_of(x0 - more); x <= Piles::cell_of(x1 + more); ++x) {
                const double cx = Piles::middle_of(x), cz = Piles::middle_of(z);
                double bin = 0, d = 0;
                if (!now.look(cx, cz, bin, d) || d > std::max(kLooks, most) || d < -3) continue;
                const int k = std::clamp(int(std::lround(bin)), now.lo, now.hi);
                if (d >= 0) {
                    if (d > 0.10 && d < kLooks) share_at(x, z, &ground);   // (looked at before the blade is there: what is known of the ground is a moment old)
                    if (heaps && piles.peek(x, z) > 0 && under(k, x, z)) lies.push_back({x, z, k, d});
                    continue;
                }
                double then = 0, was_before = 0;
                if (!was.look(cx, cz, then, was_before) || was_before < 0) { // behind it already
                    // (the heap it comes back to has slid in under its edge meanwhile: that goes along, no line of it stays across the lane)
                    if (heaps && d > -under_it && under(k, x, z)) got[size_t(k)] += piles.take(x, z) * kArea;
                    continue;
                }
                if (heaps && under(k, x, z)) got[size_t(k)] += piles.take(x, z) * kArea;
                if (p.bins[size_t(k)].raised > kBladeCuts) continue;              // (it goes over the snow there)
                uint8_t& left = share_at(x, z, nullptr);
                const double share = left ? (left - 1) / 200.0 : snow_left(ground.pressed({cx, now.foot[size_t(k)].y, cz}));
                left = 1;
                const double snow = share * ground.lying * kDeep * kPacked * kArea;
                fresh += snow, got[size_t(k)] += snow;
            }
        // Once it touches a heap that is its own, all of it: with what it takes it reaches farther.
        for (int i = 0; i < 12 && !lies.empty(); ++i) {
            const size_t there = lies.size();
            std::erase_if(lies, [&](const Lies& c) {
                const double into = c.before - reach[size_t(c.bin)];
                if (!(into < 0 || (into < thin[size_t(c.bin)] && piles.peek(c.x, c.z) < 0.20 * (1 - into / 0.42)))) return false;
                got[size_t(c.bin)] += piles.take(c.x, c.z) * kArea;
                return true;
            });
            if (lies.size() == there) break;
            for (int k = now.lo; k <= now.hi; ++k) reaches(k);
        }
        cut_volume_ += fresh;
        for (int k = now.lo; k <= now.hi; ++k) p.bins[size_t(k)].load += got[size_t(k)] / kStep;
        if (way > 1e-4) p.fresh += (std::min(fresh / (way * wide * kDeep * kPacked), 1.0) - p.fresh) * std::min(1.0, way / 0.4);
    }
    // How much snow is left where so much is pressed (a wheel packs it, a blade takes it).
    static double snow_left(double pressed) { return pressed > 0.74 ? 0 : 1 - 0.8 * std::clamp(pressed, 0.0, 1.0); }
    // What is known of the snow on a cell of the ground: 0 nothing, else 1 + 200 x its share. (what a blade took is known here at once)
    uint8_t& share_at(long long x, long long z, const SnowGround* look)
    {
        const uint64_t key = Piles::key_of(share::floor_div(x, 128), share::floor_div(z, 128));
        if (key != cut_key_ || !cut_last_) {
            Cut& c = cut_[key];
            if (c.left.empty()) c.left.assign(128 * 128, 0);
            c.used = clock_, cut_key_ = key, cut_last_ = &c;
        }
        uint8_t& v = cut_last_->left[size_t(z & 127) * 128 + size_t(x & 127)];
        if (!v && look) v = uint8_t(1 + std::lround(200 * snow_left(look->pressed({Piles::middle_of(x), 0, Piles::middle_of(z)}))));
        return v;
    }

    // Snow off a blade's end: right beside the edge it cuts, some of it farther out: the bank's foot is loose, its lane side is cut. A lot
    // at once (it ran into a bank) is as many clods, over as much ground as it takes to lie there. end: outward; ahead: the way it goes;
    // along: metres of the way it is for.
    void lay_beside(const SnowGround& ground, Piles& piles, V3 at, V3 end, V3 ahead, double much, double along, double thrown)
    {
        uint32_t luck = by_place(at);                                      // (the place decides: every game that sees the blade makes about the same bank)
        auto chance = [&luck] { luck = luck * 1664525u + 1013904223u; return double((luck >> 8) & 0xffffff) / 16777216.0; };
        const int clods = std::clamp(int(std::ceil(much / 0.020)), 1, 40);
        const double size = std::clamp(0.125 * std::cbrt(much / clods / 0.010), 0.10, 0.24); // (0.115: a clod of ten litres)
        const double spread = clods > 1 ? 1.1 * std::sqrt(much / std::max(along, 0.10)) : 0;
        const Piles::Edge edge{at + end * (0.5 * kStep), end};
        for (int i = 0; i < clods; ++i) {
            const double c0 = chance(), out = 0.07 + 0.55 * size + 0.10 * c0 * c0 + spread * chance() + thrown * (0.6 + 0.8 * chance());
            piles.add(at + end * out + ahead * (0.08 + (0.16 + spread * 0.5) * (chance() - 0.5)), much / clods, size + thrown * 0.25, ground.height, &edge);
        }
    }
    // As it is pushed on, the snow before it rolls toward where there is less, slides along a blade that is held aslant, and off the ends.
    void flow(Pushed& p, const Line& was, const Line& now, const SnowGround& ground, Piles& piles, double way, double speed)
    {
        const int n = now.hi - now.lo + 1;
        const int steps = std::clamp(int(std::ceil(way / 0.006)), 1, 250);  // (coarser, what rolls to the side overshoots)
        const double by = way / steps;
        // (how high it would be were the blade as high as it likes: a full one pushes on just as a low heap does)
        constexpr double kRolls = 1.10, kSlides = 0.9, kEnd = 0.55;        // (kEnd: over how much of its way the heap falls off at an end)
        std::vector<double> high(static_cast<size_t>(n)), slides(static_cast<size_t>(n)), rolls(static_cast<size_t>(n)), off(static_cast<size_t>(n) + 1);
        for (int i = 0; i < n; ++i) {
            const size_t k = size_t(now.lo + i);
            const V3 went = k >= size_t(was.lo) && k <= size_t(was.hi) ? now.foot[k] - was.foot[k] : p.speed;
            const double l = std::hypot(went.x, went.z);
            const double aslant = l > 1e-6 ? -(went.x * now.along[k].x + went.z * now.along[k].z) / l : 0;
            slides[size_t(i)] = aslant * kSlides;
            rolls[size_t(i)] = kRolls * (1 - std::clamp(2.1 * std::fabs(aslant), 0.0, 0.95)); // (what streams along the blade doesn't roll back)
        }
        const double inner = p.second ? dot(p.pose.way(p.inner), now.axis) : 0; // (nothing comes off a wing's end that the front blade's snow lies against)
        double leaves[2] = {};
        const V3 end[2] = {now.along[size_t(now.lo)] * -1.0, now.along[size_t(now.hi)]};
        const double thrown = std::clamp(0.05 * (speed - 4), 0.0, 0.8);
        double travelled = 0;
        // It doesn't come off the end as sand does: in clods, some bigger, some smaller, not all to one place.
        auto put = [&](int side, double share, bool rest) {                // at where that end was then
            p.off[side] += std::exchange(leaves[side], 0.0);
            if (p.off[side] < p.clod[side] && !(rest && p.off[side] > 0 && p.load() < 0.002)) return;
            const size_t k = size_t(side ? now.hi : now.lo);
            const V3 then = k >= size_t(was.lo) && k <= size_t(was.hi) ? was.foot[k] : now.foot[k];
            lay_beside(ground, piles, then + (now.foot[k] - then) * share, end[side], now.out[k], p.off[side], std::min(way, 0.07), thrown);
            p.off[side] = 0;
            uint32_t luck = by_place(then);
            luck = luck * 1664525u + 1013904223u;
            const double c = double((luck >> 8) & 0xffffff) / 16777216.0;
            p.clod[side] = 0.002 + 0.016 * c * c * c;                      // (mostly small ones, a big one now and then)
        };
        for (int s = 0; s < steps; ++s) {
            for (int i = 0; i < n; ++i) high[size_t(i)] = std::sqrt(p.bins[size_t(now.lo + i)].load * 1.375);
            auto load = [&](int i) -> double& { return p.bins[size_t(now.lo + i)].load; };
            for (int i = 1; i < n; ++i) {
                const double fall = high[size_t(i - 1)] - high[size_t(i)], u = 0.5 * (slides[size_t(i - 1)] + slides[size_t(i)]);
                double q = (0.5 * (rolls[size_t(i - 1)] + rolls[size_t(i)]) * 0.5 * (high[size_t(i - 1)] + high[size_t(i)]) * fall / kStep + u * (u > 0 ? load(i - 1) : load(i))) * by;
                off[size_t(i)] = std::clamp(q, -0.35 * load(i) * kStep, 0.35 * load(i - 1) * kStep);
            }
            const double u0 = std::max(-slides[0], 0.0), u1 = std::max(slides[size_t(n - 1)], 0.0);
            off[0] = -std::min((rolls[0] * 0.5 * high[0] * high[0] / kEnd + u0 * load(0)) * by, 0.35 * load(0) * kStep);
            off[size_t(n)] = std::min((rolls[size_t(n - 1)] * 0.5 * high[size_t(n - 1)] * high[size_t(n - 1)] / kEnd + u1 * load(n - 1)) * by, 0.35 * load(n - 1) * kStep);
            if (inner < -0.1) off[0] = 0;
            else if (inner > 0.1) off[size_t(n)] = 0;
            for (int i = 0; i < n; ++i) load(i) = std::max(0.0, load(i) + (off[size_t(i)] - off[size_t(i) + 1]) / kStep);
            leaves[0] -= off[0], leaves[1] += off[size_t(n)];
            travelled += by;
            if (travelled >= 0.07 || s + 1 == steps) travelled = 0, put(0, double(s + 1) / steps, s + 1 == steps), put(1, double(s + 1) / steps, s + 1 == steps);
        }
        // More than there is room for before it: on toward the ends, and off them.
        const int middle = (now.lo + now.hi) / 2;
        for (int side = 0; side < 2; ++side) {
            double on = 0;
            for (int k = side ? middle + 1 : middle; side ? k <= now.hi : k >= now.lo; k += side ? 1 : -1) {
                Bin& b = p.bins[size_t(k)];
                b.load += on, on = std::max(b.load - most_of(b.top, p.backs), 0.0), b.load -= on;
            }
            leaves[side] += on * kStep;
            if (leaves[side] > 0) put(side, 1, false);
        }
    }

    // What lies before the blade as it is drawn: rows from one end to the other, none where there is nothing.
    static void draw(const Pushed& p, const Line& l, std::vector<Heap>& to, const SnowGround& ground)
    {
        Heap heap;
        heap.rolled = float(p.rolled);
        auto done = [&] {
            std::vector<PileRow>& rows = heap.rows;
            if (rows.empty()) return;
            // (round ends)
            for (int side = 0; side < 2; ++side) {
                const PileRow last = side ? rows.back() : rows.front();
                const V3 on = V3{-last.out.z, 0, last.out.x} * (1 / std::max(std::hypot(last.out.x, last.out.z), 1e-6)) * (dot(V3{-last.out.z, 0, last.out.x}, l.axis) > 0 == (side == 1) ? 1.0 : -1.0);
                std::vector<PileRow> cap;
                for (int i = 1; i <= 4; ++i) {
                    PileRow r = last;
                    const double k = std::sqrt(1.02 - i * i / 16.0);
                    r.at = last.at + on * (0.45 * last.width * i / 4), r.along += float((side ? 1 : -1) * 0.45 * last.width * i / 4), r.height *= float(k), r.width *= float(0.3 + 0.7 * k);
                    cap.push_back(r);
                }
                if (side) rows.insert(rows.end(), cap.begin(), cap.end());
                else rows.insert(rows.begin(), cap.rbegin(), cap.rend());
            }
            to.push_back(heap);
            rows.clear();
        };
        std::vector<double> high, wide;
        shape_of(p, l, high, wide);
        // It lies along the ground before it, up a hill or down one: evenly from place to place.
        std::vector<double> rises(kBins, 0.0);
        for (int k = l.lo; k <= l.hi; ++k) {
            const V3 f = l.foot[size_t(k)];
            const double w = std::max(wide[size_t(k)], 0.4);
            double toe = 0;
            if (high[size_t(k)] > 0 && ground.height && ground.height(f + l.out[size_t(k)] * w, toe) && std::fabs(toe - f.y) < 1.2 * w) rises[size_t(k)] = (toe - f.y) / w;
        }
        auto rise_at = [&](int k) {
            double sum = 0;
            int n = 0;
            for (int o = std::max(k - 6, l.lo); o <= std::min(k + 6, l.hi); ++o) if (high[size_t(o)] > 0) sum += rises[size_t(o)], ++n;
            return n ? sum / n : 0.0;
        };
        for (int k = l.lo; k <= l.hi; ++k) {
            const double h = high[size_t(k)], rise = rise_at(k), longer = std::sqrt(1 + rise * rise), w = wide[size_t(k)] * longer;
            if (h <= 0) { done(); continue; }
            PileRow r;
            r.at = l.foot[size_t(k)] + l.out[size_t(k)] * 0.02, r.out = (l.out[size_t(k)] + V3{0, rise, 0}) * (1 / longer), r.width = float(w), r.height = float(h), r.along = float((k - kMiddle) * kStep);
            heap.rows.push_back(r);
        }
        done();
    }

    // Where one blade's end follows the other's, a wing behind a front blade: what the first lets go of there goes on before the second, all
    // of it. No ridge stays in the lane along the seam.
    void seams(double dt, Piles& piles)
    {
        for (Pushed& p : pushed_) if (!p.backs) p.inner = {}, p.second = false;               // (one that backs off keeps what was known)
        if (pushed_.size() < 2) return;
        std::vector<Line> lines(pushed_.size());
        for (size_t i = 0; i < pushed_.size(); ++i)
            if (const Pushed& p = pushed_[i]; p.seen < clock_ || !p.framed || p.rests || !lay_out(p, p.pose, lines[i])) lines[i] = {};
        constexpr double kGap = 0.55, kOver = 0.25; // metres between their ends (as they are seen: up to a step more than it is); beyond the first one's end
        for (size_t i = 0; i < pushed_.size(); ++i) {
            Pushed& p = pushed_[i];
            const double speed = std::hypot(p.speed.x, p.speed.z);
            if (lines[i].none() || speed < 0.12) continue;
            const V3 ahead = {p.speed.x / speed, 0, p.speed.z / speed}, right = {-ahead.z, 0, ahead.x};
            for (size_t j = 0; j < pushed_.size(); ++j) {
                if (j == i || lines[j].none() || len(pushed_[j].speed - p.speed) > 1.5) continue;
                for (int side = 0; side < 2; ++side) {
                    const int k = side ? lines[i].hi : lines[i].lo;
                    const V3 end = lines[i].foot[size_t(k)], inside = lines[i].foot[size_t((lines[i].lo + lines[i].hi) / 2)];
                    const double way = dot(inside - end, right) > 0 ? -1 : 1; // (away from the blade)
                    for (const int o : {lines[j].lo, lines[j].hi}) {
                        const V3 first = lines[j].foot[size_t(o)], off = first - end, middle = lines[j].foot[size_t((lines[j].lo + lines[j].hi) / 2)];
                        const double gap = dot(off, right) * way, before = dot(off, ahead);
                        if (std::fabs(gap) > kGap || before < 0.2 || before > 3 || std::fabs(off.y) > 0.5 || (dot(middle - first, right) > 0) != (way > 0) || p.bins[size_t(k)].raised > 0.15) continue;
                        p.inner = p.pose.back(end - inside), p.second = true, pushed_[j].inner = pushed_[j].pose.back(first - middle);
                        const double wide = std::max(gap, 0.0) + kOver, deep = speed * dt + 0.10;
                        double got = 0;
                        const int across = int(std::ceil(wide / 0.035)), along = int(std::ceil((deep + 0.15) / 0.035));
                        for (int a = 0; a <= across; ++a)
                            for (int b = 0; b <= along; ++b) {
                                const V3 q = end + right * (way * wide * a / across) + ahead * (0.15 - (deep + 0.15) * b / along);
                                got += piles.take(Piles::cell_of(q.x), Piles::cell_of(q.z)); // (a cell once: then there is nothing left)
                            }
                        p.bins[size_t(k)].load += got * Piles::kCell * Piles::kCell / kStep;
                    }
                }
            }
        }
    }
    // Parts of one kind have one name. Were the place of another taken for that of the one a blade is known by, all it pushes would jump there.
    static bool several_of(const Pushed& p, const std::vector<Blade>& blades)
    {
        int n = 0;
        for (const Blade& b : blades) for (const auto& q : b.parts) n += q.first == p.part;
        return n > 1;
    }
    void plow(double dt, const SnowGround& ground, Piles& piles, const std::vector<Blade>& blades, const std::vector<Wheel>& wheels)
    {
        double fastest = 0;
        for (const Blade& b : blades) {
            if (b.loose) continue;
            Pushed* mine = nullptr;
            double best = 1.5;
            for (Pushed& p : pushed_) {
                const double d = len(p.at + b.speed * dt - b.at);
                if (p.mesh == b.mesh && p.seen < clock_ && d < (p.mesh == 1 ? best * 1.7 : best)) best = p.mesh == 1 ? d / 1.7 : d, mine = &p; // (joined: its middle moves with its parts)
            }
            if (!mine) {
                if (b.line.places.size() < 3) continue;
                if (pushed_.size() >= kMostBlades) {                       // (one that stands makes room for one that goes)
                    const auto stands = std::find_if(pushed_.begin(), pushed_.end(), [](const Pushed& p) { return std::hypot(p.speed.x, p.speed.z) < 0.12; });
                    if (stands == pushed_.end() || std::hypot(b.speed.x, b.speed.z) < 0.12) continue;
                    drop(*stands, ground, piles), pushed_.erase(stands);
                }
                mine = &pushed_.emplace_back();
                mine->mesh = b.mesh;
            }
            Pushed& p = *mine;
            const Placed* pose = nullptr;
            const V3 should = p.pose.at + p.speed * dt;
            const bool several = several_of(p, blades);
            for (const auto& [part, placed] : b.parts) if (part == p.part && (!pose || len(placed.at - should) < len(pose->at - should))) pose = &placed;
            if (pose && several && p.framed && len(pose->at - should) > 0.20) pose = nullptr;
            if (!pose) {
                Placed as_is;                                              // (none given: it only ever moves, it doesn't turn)
                as_is.at = b.at;
                const uint64_t part = b.parts.empty() ? 0 : b.parts[0].first;
                const Placed other = b.parts.empty() ? as_is : b.parts[0].second.rigid();
                if (p.framed && (several || p.part != part)) {                          // the one it went by isn't seen: from now on by another
                    Placed guess = p.pose;
                    if (p.seen + 1e-9 >= clock_ - dt) guess.at = guess.at + p.speed * dt;
                    hand_over(p, guess, other);
                }
                p.part = part;
                p.pose = other;
                if (!p.framed) p.before = other;
            } else {
                if (p.framed && len(pose->at - p.pose.at) > 3) drop(p, ground, piles), p.framed = false; // (put somewhere else)
                p.pose = pose->rigid();
            }
            p.at = b.at, p.seen = clock_, p.speed = b.speed;
            const double speed = std::hypot(b.speed.x, b.speed.z);
            if (b.here && b.line.places.empty()) { drop(p, ground, piles), p.before = p.pose; continue; } // lifted
            if (!b.here || b.line.places.size() < 3) continue;             // (not looked at: what it has goes with it)
            const bool stands = speed < 0.12;
            const V3 ahead = stands ? V3{} : V3{b.speed.x / speed, 0, b.speed.z / speed};
            if (stands) { p.on = p.pose; continue; }
            const double way = speed * dt;
            const bool had = p.holds();
            p.ends = p.framed && dt > 1e-4 ? turned(p, p.before, p.pose) / dt : 0;
            if (had && !p.rests) p.rests = true, p.rested = p.before;       // (should it turn out to back away: there the heap stays)
            if (!pushes(p, b, ground, piles, wheels, ahead, way)) { p.before = p.pose; continue; }
            p.rests = false;
            look_at(p, b.line.places, ahead, dt, ground, piles);
            Line was, now;
            if (!lay_out(p, p.before, was) || !lay_out(p, p.pose, now)) { p.before = p.pose; continue; }
            // (places the blade isn't seen at any more keep nothing)
            for (int k = 0; k < kBins; ++k)
                if (Bin& bin = p.bins[size_t(k)]; bin.load > 0 && (k < now.lo || k > now.hi)) piles.add(p.pose.point(bin.foot), bin.load * kStep, 0.10, ground.height), bin.load = 0;
            const double wide = (now.hi - now.lo + 1) * kStep, went = len(p.pose.at - p.before.at);
            if (went < 3) {
                const double real = std::max(way, went);
                cut(p, was, now, ground, piles, real, wide);
                flow(p, was, now, ground, piles, real, speed);
                p.gone += real;
            }
            p.rolled = std::fmod(p.rolled + std::min(speed * 1.1, 2.2) * dt, 6.283185307179586);
            p.before = p.on = p.pose;
            spray(p, now, ground, b, ahead, speed, dt, fastest);
        }
        seams(dt, piles);
        for (Pushed& p : pushed_) {
            if (p.seen >= clock_) continue;
            if (len(p.at - eye) > sees) { forget(p); continue; }
            // Up, or gone, or it slides the way it is long: for a moment its snow goes with it, along the ground, then that stays there.
            const Placed* there = nullptr;
            const V3 should = p.pose.at + p.speed * dt;
            for (const Blade& b : blades)
                if (b.loose)
                    for (const auto& [part, placed] : b.parts) if (part == p.part && (!there || len(placed.at - should) < len(there->at - should))) there = &placed;
            if (there && len(there->at - should) > 0.20 && several_of(p, blades)) there = nullptr;
            const double level = p.pose.at.y;
            if (there && len(there->at - p.pose.at) < 3) p.pose = there->rigid(), p.pose.at.y = std::min(p.pose.at.y, level);
            else p.pose.at = p.pose.at + p.speed * dt;
            const bool off = clock_ - p.seen > 0.12 || turned(p, p.on, p.pose) > 0.5;
            double y = 0;
            if (!p.rests && ground.height(p.at + p.speed * (clock_ - p.seen), y)) p.on = p.pose; // (off an edge it stays behind)
            if (off) drop(p, ground, piles), p.framed = false;
        }
        std::erase_if(pushed_, [&](const Pushed& p) { return clock_ - p.seen > 0.5; });
        if (blade_events_.size() > kMostBladeEvents) blade_events_.erase(blade_events_.begin(), blade_events_.end() - ptrdiff_t(kMostBladeEvents));
        if (fastest > 0) blade_speed_ += (fastest - blade_speed_) * (1 - std::exp(-dt / 0.3));
        heaps_.clear();
        for (const Pushed& p : pushed_) {
            Line l;
            // (one that has begun to back: its heap stays where it was until it is clear)
            if (p.holds() && lay_out(p, p.rests ? p.rested : p.pose, l) && !(p.rests && crumbs(p, l))) draw(p, l, heaps_, ground);
        }
        // What was just let go of sinks into the heap that lies there now: nothing changes from one frame to the next.
        std::erase_if(sinking_, [&](const Sinking& s) { return clock_ - s.since > kSinks; });
        for (const Sinking& s : sinking_) {
            const float left = float(1 - (clock_ - s.since) / kSinks);
            heaps_.push_back(s.heap);
            for (PileRow& r : heaps_.back().rows) r.height *= 0.55f + 0.45f * left, r.width *= 0.70f + 0.30f * left;
        }
        if (clock_ - cut_tidied_ > 2) {
            cut_tidied_ = clock_, cut_last_ = nullptr;
            std::erase_if(cut_, [&](const auto& c) { return clock_ - c.second.used > 25; });
        }
    }
    // Off the crest a little, off the ends most of it, and lumps down its front.
    void spray(Pushed& p, const Line& l, const SnowGround& ground, const Blade& b, V3 ahead, double speed, double dt, double& fastest)
    {
        (void)ground;
        const PlowSpray plume = plow_spray(speed);
        p.due += dt;
        const double every = 1.0 / 45;
        const int ticks = std::min(int(p.due / every), 6);
        p.due -= ticks * every;
        double most = 0;
        for (int k = l.lo; k <= l.hi; ++k) most = std::max(most, p.bins[size_t(k)].load);
        if (p.fresh > 0.05 && most > 0.01) fastest = std::max(fastest, speed);
        const double loud = plume.force * std::min(1.0, p.fresh * 1.6);
        if (loud < 0.02) return;
        for (int t = 0; t < ticks; ++t) {
            const double late = t * every;
            const V3 then = b.speed * -late;
            auto toss = [&](int k, bool at_end, double leaves, V3 outward) {
                const Bin& bin = p.bins[size_t(k)];
                double h = 0, w = 0;
                heap_of(bin.load, bin.top, p.backs, h, w);
                const double much = std::min(1.0, bin.load / 0.10), g = 0.7 + 0.6 * chance();
                if (much < 0.05) return;
                const V3 at = l.foot[size_t(k)] + then + l.out[size_t(k)] * (w * 0.6) + V3{0, h * (at_end ? 0.8 : 0.98), 0};
                add(blade_events_, at, outward * (plume.side * g * leaves) + ahead * (speed * (at_end ? 0.55 : 0.95)) + V3{0, plume.up * g * leaves, 0}, l.along[size_t(k)] * 0.16, loud * g * much * (at_end ? 1.0 : 0.45), l.foot[size_t(k)].y, late);
            };
            const int n = l.hi - l.lo;
            for (int side = 0; side < 2; ++side) {
                const V3 outward = l.along[size_t(side ? l.hi : l.lo)] * (side ? 1.0 : -1.0);
                const int end = std::min(int(n * 0.10 * chance()), n);
                toss(side ? l.hi - end : l.lo + end, true, 1.0, outward);
                toss(l.lo + std::min(int((side ? 0.5 + 0.45 * chance() : 0.05 + 0.45 * chance()) * n), n), false, 0.45, outward);
            }
            const int k = l.lo + std::min(int(chance() * n), n);
            const Bin& bin = p.bins[size_t(k)];
            double h = 0, w = 0;
            heap_of(bin.load, bin.top, p.backs, h, w);
            const double g = 0.6 + 0.8 * chance(), much = std::min(1.0, bin.load / 0.08);
            if (much > 0.05) add(blade_events_, l.foot[size_t(k)] + then + l.out[size_t(k)] * (w * 0.35) + V3{0, h * 1.02, 0}, l.out[size_t(k)] * (1.3 * g) + b.speed + V3{0, 0.5 * g, 0}, l.along[size_t(k)] * 0.2, 0.35 * much * std::min(loud * 2, 1.0), l.foot[size_t(k)].y, late);
        }
    }

    // Boards and skis: a little off both edges as they run, and the more they stand across their way the more goes up before the
    // edge, a fan of it when one brakes.
    void glide(double dt, const SnowGround& ground, const std::vector<Glider>& gliders)
    {
        size_t all = 0;
        for (const Glider& g : gliders) all += g.runners.size();
        const double every = std::max(1.0 / 45, double(all) * 5 / double(kMostGlideEvents));
        glide_due_ += dt;
        const int ticks = std::min(int(glide_due_ / every), 6);
        glide_due_ -= ticks * every;
        double fastest = 0;
        for (const Glider& g : gliders) {
            const double speed = std::hypot(g.speed.x, g.speed.z);
            if (speed < 0.4) continue;
            const V3 ahead = {g.speed.x / speed, 0, g.speed.z / speed}, right = {-ahead.z, 0, ahead.x};
            const double v = std::min(speed, 18.0), force = wheel_spray(speed).force;
            for (const Runner& r : g.runners) {
                const double pressed = ground.pressed(r.middle + ahead * (r.length * 0.5 + 0.6));
                const double snow = pressed > 0.74 ? 0 : ground.lying * (1 - 0.6 * std::clamp(pressed / 0.6, 0.0, 1.0));
                if (snow < 0.05 || force <= 0) continue;
                fastest = std::max(fastest, speed);
                const double slip = std::clamp(std::fabs(dot(r.axis, right)), 0.0, 1.0), strength = force * std::min(1.0, 0.35 + snow);
                // Half of what it covers across its way, half along it.
                const double across = (r.length * slip + r.width * (1 - slip)) / 2, along = (r.width * slip + r.length * (1 - slip)) / 2;
                for (int t = 0; t < ticks; ++t) {
                    const double late = t * every;
                    const V3 at = r.middle - g.speed * late;
                    for (int o = -1; o <= 1; o += 2) {
                        const double h = 0.6 + 0.8 * chance();
                        add(glide_events_, at + ahead * (along * (0.2 + 0.6 * chance())) + right * (o * across) + V3{0, 0.04, 0}, right * (o * (0.5 + 0.06 * v) * h) + ahead * (v * 0.30) + V3{0, (0.35 + 0.05 * v) * h, 0}, ahead * 0.12,
                            strength * h * 0.45 * (1 - 0.6 * slip), r.middle.y, late);
                    }
                    if (slip < 0.15) continue;
                    for (int i = 0; i < 3; ++i) {
                        const double h = 0.6 + 0.8 * chance(), k = chance() * 2 - 1;
                        add(glide_events_, at + r.axis * (k * r.length * 0.5) + ahead * (r.width * 0.5) + V3{0, 0.05, 0}, ahead * (v * (0.45 + 0.35 * h)) + right * (0.8 * k) + V3{0, (0.7 + 0.17 * v) * h * slip, 0}, r.axis * std::min(r.length * 0.15, 0.4),
                            strength * h * slip, r.middle.y, late);
                    }
                }
            }
        }
        if (glide_events_.size() > kMostGlideEvents) glide_events_.erase(glide_events_.begin(), glide_events_.end() - ptrdiff_t(kMostGlideEvents));
        if (fastest > 0) glide_speed_ += (fastest - glide_speed_) * (1 - std::exp(-dt / 0.3));
    }

    // How hard a rotor blows, 0..1: by how fast the tips of its blades are. Nothing while it is only starting to turn.
    static double rotor_power(const Rotor& r)
    {
        const double spin = std::fabs(r.spin), k = std::clamp((spin - 3) / 5, 0.0, 1.0);
        return std::clamp((spin * r.radius - 12) / 108, 0.0, 1.0) * k * k * (3 - 2 * k);
    }
    void blow(double dt, const SnowGround& ground, const std::vector<Rotor>& rotors)
    {
        std::vector<const Rotor*> big;
        for (const Rotor& r : rotors) {
            if (r.radius < 1.2 || rotor_power(r) <= 0) continue;
            bool other = false;                                            // (its blades are drawn one by one; or two rotors on one mast)
            for (const Rotor*& b : big)
                if (std::hypot(b->at.x - r.at.x, b->at.z - r.at.z) < 0.7 * std::max(b->radius, r.radius)) other = true, b = b->radius >= r.radius ? b : &r;
            if (!other) big.push_back(&r);
        }
        for (const Rotor* r : big) {
            double y = 0;
            if (!ground.height(r->at + V3{r->radius * 0.8, 0, 0}, y) && !ground.height(r->at - V3{r->radius * 0.8, 0, 0}, y)) continue;
            // Under its own height the air has slowed down little; past three radii it is a breeze.
            const double up = r->at.y - y, near_by = std::clamp(1 - (up - 1.0 * r->radius) / (2.2 * r->radius), 0.0, 1.0), power = rotor_power(*r);
            // (the air is as fast as the blades are; how much snow it lifts grows with more than that)
            const double wind = near_by * near_by * (3 - 2 * near_by) * power, blows = wind * std::sqrt(power) * std::min(ground.lying * 1.5, 1.0);
            if (up < 0 || blows < 0.03) continue;
            const double size = std::clamp(r->radius / 5.1, 0.35, 1.8), rate = double(kMostRotorEvents) / 1.9 / double(big.size()) * (0.15 + 0.85 * wind);
            rotor_due_ += dt * rate;
            for (; rotor_due_ >= 1; rotor_due_ -= 1) {
                const double a = chance() * 6.2831853, far_ = (0.47 + 0.47 * chance()) * r->radius, g = 0.6 + 0.7 * chance();
                const V3 to = {std::cos(a), 0, std::sin(a)}, round = V3{-to.z, 0, to.x} * (r->spin < 0 ? -1.0 : 1.0);
                V3 at = r->at + to * far_;
                double here = 0;
                if (!ground.height(at, here) || here < 0.3 || here > r->at.y - 0.3) continue;
                if (ground.pressed(at) > 0.74) continue;                    // (nothing there to blow)
                at.y = here + 0.08;
                add(rotor_events_, at, (to * (9.0 * g) + round * 1.6 + V3{0, 1.25 * g, 0}) * (0.12 + 0.88 * wind) * std::sqrt(size), round * (0.7 * size), blows * g, here, chance() * dt);
            }
        }
        if (rotor_events_.size() > kMostRotorEvents) rotor_events_.erase(rotor_events_.begin(), rotor_events_.end() - ptrdiff_t(kMostRotorEvents));
    }

    double clock_ = 0, wheel_speed_ = 0, blade_speed_ = 0, rotor_due_ = 0, glide_due_ = 0, glide_speed_ = 0;
    uint32_t state_ = 20261222, seed_ = 0;
    std::vector<Known> known_;
    std::vector<Pushed> pushed_;
    std::vector<SprayEvent> wheel_events_, blade_events_, rotor_events_, glide_events_;
    std::vector<WheelPose> tyres_;
    std::vector<Heap> heaps_;
    static constexpr double kSinks = 0.28;   // seconds
    struct Sinking {
        Heap heap;
        double since = 0;
    };
    std::vector<Sinking> sinking_;
    struct Cut {                             // the snow left on the ground around blades (share_at)
        std::vector<uint8_t> left;
        double used = 0;
    };
    std::unordered_map<uint64_t, Cut> cut_;
    uint64_t cut_key_ = 0;
    Cut* cut_last_ = nullptr;
    double cut_tidied_ = 0, cut_volume_ = 0;
    std::vector<double> moved_;
};

// What a mesh is as a wheel now. round: whether its shape is one, once that is known (-1 before): from then on it is a wheel whatever
// it does. (One that slides ten metres without turning no longer counts as rolling, one in a car that spins round whirls like a rotor:
// a crash; the snow in its tyre stays.) turns: the way it rolls, radians a second. False: no wheel, or not known yet.
template <class State>
bool as_wheel(const MeshShape& mesh, int& round, WheelShape& shape, const Placed& p, const State& s, uint64_t name, Thrower::Wheel& w)
{
    if (!mesh.known || (!s.roller && round <= 0)) return false;
    // Looked at again and again until it is one, ever less often: what is thrown about as it begins to roll turns about another axis than
    // its own, and would be no wheel for good.
    if (round <= 0 && s.spin > 0.8) {
        const int looks = -round;
        if (looks < 32 ? (looks & (looks - 1)) == 0 : looks % 32 == 0) {
            V3 axis = p.along(s.turns);
            axis = axis * (1 / std::max(len(axis), 1e-9));
            if (wheel_shape(mesh, axis, shape)) round = 1;
        }
        if (round <= 0) round = round > -(1 << 30) ? round - 1 : -32;
    }
    if (round <= 0) return false;
    w = {};
    w.mesh = name, w.at = p.point(shape.middle), w.axle = p.way(shape.axle);
    const double size = len(w.axle);
    if (!(size > 1e-4)) return false;
    w.axle = w.axle * (1 / size);
    if (!wheel_as_drawn(shape, p, w.radius, w.half_width)) return false;
    // How far it has turned: where a mark on its side is now, seen as the shader sees it (kTyreVertex: e1, e2).
    const V3 mark = p.way(std::fabs(shape.axle.x) < 0.5 ? V3{1, 0, 0} : V3{0, 1, 0}), a = w.axle;
    V3 e1 = cross(a, std::fabs(a.y) < 0.9 ? V3{0, 1, 0} : V3{1, 0, 0});
    e1 = e1 * (1 / std::max(len(e1), 1e-9));
    w.turned = std::atan2(dot(mark, cross(a, e1)), dot(mark, e1));
    w.speed = s.speed, w.spin = s.spin;
    return true;
}

// A blade is often built of several parts, side by side or before each other: those that go together and touch are one, with
// one heap. Those with a line come first, each under the same name (told apart by where they are); then the loose ones.
inline std::vector<Thrower::Blade> joined(const std::vector<Thrower::Blade>& parts)
{
    std::vector<const Thrower::Blade*> all;
    for (const Thrower::Blade& b : parts)
        if (b.here && !b.line.places.empty()) all.push_back(&b);
    // (in the same order whatever order they come in: the longest first, the one a group is known by)
    std::stable_sort(all.begin(), all.end(), [](const Thrower::Blade* a, const Thrower::Blade* b) { return a->mesh < b->mesh; });
    std::vector<int> group(all.size(), -1);
    auto touch = [](const Thrower::Blade& a, const Thrower::Blade& b) {
        if (len(a.speed - b.speed) > 1.5) return false;
        const auto &p = a.line.places, &q = b.line.places;
        const V3 way = p.back().foot - p.front().foot, r = way * (1 / std::max(len(way), 1e-6));
        const double from = dot(p.front().foot, r), to = dot(p.back().foot, r);
        double low = 1e18, high = -1e18;
        for (const auto& k : q) low = std::min(low, dot(k.foot, r)), high = std::max(high, dot(k.foot, r));
        if (low > to + 0.5 || high < from - 0.5) return false;
        // (one whose end begins where the other's ends, a step behind it, is a blade of its own: a wing. It takes what comes off the first.)
        const double near_by = std::min(to, high) - std::max(from, low) < 0.35 ? 0.55 : 1.0;
        for (size_t i = 0; i < p.size(); i += (i + 3 < p.size() || i + 1 == p.size()) ? 3 : p.size() - 1 - i)
            for (size_t j = 0; j < q.size(); j += (j + 3 < q.size() || j + 1 == q.size()) ? 3 : q.size() - 1 - j)
                if (const V3 d = p[i].foot - q[j].foot; std::fabs(d.y) < 0.5 && d.x * d.x + d.z * d.z < near_by * near_by) return true;
        return false;
    };
    int groups = 0;
    for (size_t i = 0; i < all.size(); ++i) {
        if (group[i] >= 0) continue;
        std::vector<size_t> reach = {i};
        group[i] = groups;
        while (!reach.empty()) {
            const size_t at = reach.back();
            reach.pop_back();
            for (size_t j = 0; j < all.size(); ++j)
                if (group[j] < 0 && touch(*all[at], *all[j])) group[j] = groups, reach.push_back(j);
        }
        ++groups;
    }
    std::vector<Thrower::Blade> out;
    for (int g = 0; g < groups; ++g) {
        Thrower::Blade one;
        one.mesh = 1, one.here = true;
        int n = 0;
        const Thrower::Blade* first = nullptr;
        for (size_t i = 0; i < all.size(); ++i)
            if (group[i] == g) one.speed = one.speed + all[i]->speed, first = first ? first : all[i], ++n;
        one.speed = one.speed * (1.0 / n);
        // (standing: the way they last went)
        V3 way = one.speed;
        if (std::hypot(way.x, way.z) < 0.12) {
            way = {};
            for (size_t i = 0; i < all.size(); ++i)
                if (group[i] == g) way = way + all[i]->heading;
        }
        for (size_t i = 0; i < all.size(); ++i)
            if (group[i] == g) one.parts.insert(one.parts.end(), all[i]->parts.begin(), all[i]->parts.end());
        one.heading = way;
        const double flat = std::hypot(way.x, way.z);
        if (n == 1 || flat < 1e-6) {
            one.line = first->line;
        } else {
            // Across its way in steps: the foremost of them at each.
            const V3 ahead = {way.x / flat, 0, way.z / flat}, right = {-ahead.z, 0, ahead.x}, from = first->line.places.front().foot;
            double low = 1e18, high = -1e18;
            for (size_t i = 0; i < all.size(); ++i)
                if (group[i] == g)
                    for (const auto& q : all[i]->line.places) low = std::min(low, dot(q.foot - from, right)), high = std::max(high, dot(q.foot - from, right));
            const int bins = std::min(int((high - low) / BladeLine::kStep) + 1, 240);
            std::vector<BladeLine::Place> best(static_cast<size_t>(bins));
            std::vector<double> front(static_cast<size_t>(bins), -1e18);
            for (size_t i = 0; i < all.size(); ++i)
                if (group[i] == g)
                    for (const auto& q : all[i]->line.places) {
                        const size_t k = size_t(std::clamp(int((dot(q.foot - from, right) - low) / BladeLine::kStep), 0, bins - 1));
                        const double f = dot(q.foot - from, ahead);
                        if (f > front[k] + 0.45) best[k] = q, front[k] = f;
                        else if (f > front[k]) best[k] = {q.foot, std::max(q.top, best[k].top), q.raised}, front[k] = f;
                        else if (f > front[k] - 0.45) best[k].top = std::max(best[k].top, q.top);
                    }
            int before = -1;
            for (int k = 0; k < bins; ++k) {
                if (front[size_t(k)] < -1e17) continue;
                for (int m = before + 1; before >= 0 && m < k; ++m) {
                    const double t = double(m - before) / (k - before);
                    const auto &a = best[size_t(before)], &b = best[size_t(k)];
                    one.line.places.push_back({a.foot + (b.foot - a.foot) * t, std::min(a.top, b.top), std::max(a.raised, b.raised)});
                }
                one.line.places.push_back(best[size_t(k)]);
                before = k;
            }
        }
        one.at = one.line.places[one.line.places.size() / 2].foot;
        out.push_back(std::move(one));
    }
    // (and the rest, only for where they are)
    for (const Thrower::Blade& b : parts)
        if (!b.here || b.line.places.empty()) out.push_back(b), out.back().line.places.clear(), out.back().here = false, out.back().loose = true;
    return out;
}

} // namespace xmas
