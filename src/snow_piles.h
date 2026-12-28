// Christmas Spirit: snow that lies piled up on the ground: the banks beside a plowed lane, heaps left where a blade stopped, whatever
// was pushed together. Heights on the world's own grid, so it stays where it is whoever looks from where, adds up, slumps where it
// is too steep, is pushed on, driven flat and stepped into, and can be kept and handed to others (snow_pile_pack.h). No GL here.
#pragma once
#include "snow_math.h"
#include "snow_pile_pack.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace xmas {

// Lumps of a hand's to a head's size, as the shaders make them (snow_spray.cpp: lump()): the noise's third channel at a quarter of
// its size, 64 x 64. Empty: smooth.
struct Lumps {
    std::vector<float> noise;
    float smooth(double u, double v) const
    {
        auto part = [](double x, int& at) {
            const double q = x * 64 - 0.5, whole = std::floor(q), f = q - whole;
            at = int(int64_t(whole) & 63);
            return float(f * f * f * (f * (f * 6 - 15) + 10));
        };
        int x = 0, y = 0;
        const float fx = part(u, x), fy = part(v, y);
        auto n = [&](int i, int j) { return noise[size_t((j & 63) * 64 + (i & 63))]; };
        const float a = n(x, y) + (n(x + 1, y) - n(x, y)) * fx, b = n(x, y + 1) + (n(x + 1, y + 1) - n(x, y + 1)) * fx;
        return a + (b - a) * fy;
    }
    // About -1..1.
    float at(V3 p) const
    {
        if (noise.empty()) return 0;
        float a = smooth(p.x * 0.075 + p.y * 0.055, p.z * 0.075 + p.y * 0.055) + smooth(p.z * 0.083 + p.x * 0.047 + 0.4, p.y * 0.083 + p.x * 0.047 + 0.4) - 1;
        float b = smooth(p.x * 0.21 + p.y * 0.17, p.z * 0.21 + p.y * 0.17) + smooth(p.y * 0.23 + p.z * 0.13 + 0.7, p.x * 0.23 + p.z * 0.13 + 0.7) - 1;
        a = std::sqrt(a * a + 0.010f), b = std::sqrt(b * b + 0.008f);
        return (0.40f - a * 1.8f) * 1.1f + (0.30f - b * 1.7f) * 0.75f;
    }
};

class Piles {
public:
    static constexpr int kTile = share::kPileTile, kBlock = 16, kBlocks = kTile / kBlock, kBase = share::kPileBase, kBaseStep = kTile / (kBase - 1);
    static constexpr double kCell = share::kPileCell, kTileMetres = share::kTileMetres;
    static constexpr float kStays = 0.92f;        // as steep as it lies, about: a little steeper until it gives way,
    static constexpr double kPasses = 80;         // a second: snow that gives way takes a moment to come down
    static constexpr float kHolds = 1.22f, kRuns = 0.86f; // ... and once it slides it goes on until it is less steep than that
    static constexpr float kHighest = 1.45f;      // (a clod holds a little more; what is kept of it ends at 1.59)
    static constexpr double kCools = 20;          // seconds after the last change a tile is kept small again
    static constexpr size_t kKeptBytes = 48u << 20; // of the tiles kept small (those not touched for longest go first)
    using Ground = std::function<bool(V3, double&)>; // the ground's height there (world); false: not known

    static uint64_t key_of(long long x, long long z) { return uint64_t(uint32_t(int32_t(x))) << 32 | uint32_t(int32_t(z)); }
    static int32_t key_x(uint64_t k) { return int32_t(uint32_t(k >> 32)); }
    static int32_t key_z(uint64_t k) { return int32_t(uint32_t(k)); }
    static long long cell_of(double metres) { return (long long)std::floor(metres / kCell); }
    static double middle_of(long long cell) { return (double(cell) + 0.5) * kCell; }

    Lumps lumps;

    // --- what is there ---
    bool empty() const { return tiles_.empty(); }
    size_t count() const { return tiles_.size(); }
    double volume()                                // cubic metres (for the checks: unpacks everything)
    {
        double sum = 0;
        for (auto& [k, t] : tiles_) { warm(t); for (float h : t.h) sum += h; }
        return sum * kCell * kCell;
    }
    // How high it lies there, metres over the ground.
    float height(double x, double z) const { return peek(cell_of(x), cell_of(z)); }
    // The ground under it as noted there. False: no pile's tile.
    bool ground(double x, double z, double& y) const
    {
        const Tile* t = find(share::floor_div(cell_of(x), kTile), share::floor_div(cell_of(z), kTile));
        if (!t || t->base.empty()) return false;
        y = base_at(*t, x / kCell / kTile, z / kCell / kTile);
        return true;
    }

    // --- changing it ---
    struct Edge {                                   // of a lane: all of it lands on the side `out` points to
        V3 at, out;
    };
    // Snow put down around a place (at.y: the ground's height), cubic metres, uneven as lumps fall.
    void add(V3 at, double volume, double radius, const Ground& ground, const Edge* edge = nullptr)
    {
        if (!(volume > 1e-7) || !std::isfinite(at.x + at.y + at.z)) return;
        radius = std::clamp(radius, 0.08, 1.5);
        const long long x0 = cell_of(at.x - 2 * radius), x1 = cell_of(at.x + 2 * radius), z0 = cell_of(at.z - 2 * radius), z1 = cell_of(at.z + 2 * radius);
        weights_.clear();
        double sum = 0;
        for (long long z = z0; z <= z1; ++z)
            for (long long x = x0; x <= x1; ++x) {
                const double px = middle_of(x), pz = middle_of(z), d2 = ((px - at.x) * (px - at.x) + (pz - at.z) * (pz - at.z)) / (radius * radius);
                const bool over = edge && (px - edge->at.x) * edge->out.x + (pz - edge->at.z) * edge->out.z < 0;
                const double w = d2 < 4 && !over ? std::exp(-1.6 * d2) * std::clamp(0.95 + 0.65 * lumps.at({px, at.y, pz}), 0.12, 2.2) : 0;
                weights_.push_back(float(w)), sum += w;
            }
        if (!(sum > 0)) return;
        size_t i = 0;
        const double each = volume / sum / (kCell * kCell);
        for (long long z = z0; z <= z1; ++z)
            for (long long x = x0; x <= x1; ++x, ++i)
                if (weights_[i] > 0) raise(x, z, float(weights_[i] * each), at.y, ground);
    }
    // One cell higher by so much (its ground, if nothing is known of it, about y).
    void raise(long long x, long long z, float by, double y, const Ground& ground)
    {
        Tile& t = at_work(share::floor_div(x, kTile), share::floor_div(z, kTile), {middle_of(x), y, middle_of(z)}, ground);
        float& h = t.h[index(x, z)];
        if (by > 0 && over_edge(t, x, z, y, ground)) return; // (down it goes)
        const float before = h;
        h = std::clamp(h + by, 0.0f, 2 * kHighest);
        if (h != before) changed(t, x, z);
    }
    // All of what lies on a cell, taken away: metres.
    float take(long long x, long long z)
    {
        Tile* t = find(share::floor_div(x, kTile), share::floor_div(z, kTile));
        if (!t) return 0;
        const size_t i = index(x, z);
        if (t->h.empty()) {                         // (kept small: most of them have nothing just there)
            if (!block_high(*t, x, z)) return 0;
            warm(*t);
        }
        const float h = t->h[i];
        if (h <= 0) return 0;
        t->h[i] = 0;
        changed(*t, x, z);
        return h;
    }
    float peek(long long x, long long z) const
    {
        const Tile* t = find(share::floor_div(x, kTile), share::floor_div(z, kTile));
        if (!t) return 0;
        if (t->h.empty()) return block_high(*t, x, z) ? float(unpacked(*t).h[index(x, z)] * share::kPileUnit) * shrunk(*t) : 0.0f;
        return t->h[index(x, z)];
    }
    // Whether anything lies in a box of world metres (quick; it may say yes where there is only something close by).
    bool any(double x0, double z0, double x1, double z1) const
    {
        for (long long bz = share::floor_div(cell_of(z0), kBlock); bz <= share::floor_div(cell_of(z1), kBlock); ++bz)
            for (long long bx = share::floor_div(cell_of(x0), kBlock); bx <= share::floor_div(cell_of(x1), kBlock); ++bx)
                if (const Tile* t = find(share::floor_div(bx, kBlocks), share::floor_div(bz, kBlocks)); t && t->high[size_t((bz & (kBlocks - 1)) * kBlocks + (bx & (kBlocks - 1)))]) return true;
        return false;
    }
    // A wheel stands or rolls there: flat under it, and a part of that snow beside it. ahead, side: unit vectors along and across it.
    void press(V3 at, V3 ahead, V3 side, double half_length, double half_width, const Ground& ground)
    {
        const double reach = half_length + half_width + 0.2;
        if (!any(at.x - reach, at.z - reach, at.x + reach, at.z + reach)) return;
        double off[2] = {};
        for (long long z = cell_of(at.z - reach); z <= cell_of(at.z + reach); ++z)
            for (long long x = cell_of(at.x - reach); x <= cell_of(at.x + reach); ++x) {
                const double dx = middle_of(x) - at.x, dz = middle_of(z) - at.z, along = dx * ahead.x + dz * ahead.z, across = dx * side.x + dz * side.z;
                if (std::fabs(along) > half_length || std::fabs(across) > half_width) continue;
                const float h = peek(x, z), stays = 0.060f + 0.012f * lumps.at({middle_of(x), at.y, middle_of(z)}); // (packed hard)
                if (h <= stays) continue;
                raise(x, z, stays - h, at.y, ground);
                off[across > 0] += (h - stays) * kCell * kCell;
            }
        for (int k = 0; k < 2; ++k) add(at + side * ((k ? 1 : -1) * (half_width + 0.10)), off[k] * 0.45, 0.12, ground); // (the rest is pressed together)
    }
    // A foot comes down there. True: into a pile; it leaves a hole in it.
    bool tread(V3 at, V3 forward, double length)
    {
        const long long tx = share::floor_div(cell_of(at.x), kTile), tz = share::floor_div(cell_of(at.z), kTile);
        Tile* t = find(tx, tz);
        double y = 0;
        if (!t || height(at.x, at.z) < 0.06f || !ground(at.x, at.z, y) || std::fabs(at.y - y) > 1.2) return false;
        warm(*t);
        share::PileStep s;
        s.x = uint16_t(std::clamp((at.x - double(tx) * kTileMetres) / kTileMetres * 65536, 0.0, 65535.0)), s.z = uint16_t(std::clamp((at.z - double(tz) * kTileMetres) / kTileMetres * 65536, 0.0, 65535.0));
        s.turn = uint8_t(int(std::lround(std::atan2(forward.x, forward.z) / 6.283185307179586 * 256)) & 255), s.length = uint8_t(std::clamp(length * 100, 10.0, 60.0));
        std::erase_if(t->steps, [&](const share::PileStep& o) { return std::hypot(double(o.x) - s.x, double(o.z) - s.z) * kTileMetres / 65536 < 0.12; });
        if (t->steps.size() >= share::kPileDents) t->steps.erase(t->steps.begin());
        t->steps.push_back(s);
        t->mine = true, t->worked = t->edited = clock_, ++version_; // (it lasts no longer for that)
        return true;
    }
    // Heat at a place: metres of snow that go there, in the middle.
    void melt(V3 at, double radius, double much)
    {
        if (!(radius > 0) || !any(at.x - radius, at.z - radius, at.x + radius, at.z + radius)) return;
        for (long long z = cell_of(at.z - radius); z <= cell_of(at.z + radius); ++z)
            for (long long x = cell_of(at.x - radius); x <= cell_of(at.x + radius); ++x) {
                const double d = std::hypot(middle_of(x) - at.x, middle_of(z) - at.z) / radius;
                if (d >= 1 || peek(x, z) <= 0) continue;
                Tile* t = find(share::floor_div(x, kTile), share::floor_div(z, kTile));
                warm(*t);
                float& h = t->h[index(x, z)];
                h = std::max(0.0f, h - float(much * (1 - d * d)));
                changed(*t, x, z);
            }
    }

    // --- time ---
    // Slumps what is too steep (as fast at any frame rate), and keeps small what nothing happens to any more.
    void step(double dt, const Ground& ground)
    {
        clock_ += std::clamp(dt, 0.0, 0.25);
        due_ = std::min(due_ + std::clamp(dt, 0.0, 0.25) * kPasses, 12.0);
        size_t blocks = 700;                        // at most in a frame (the rest goes on in the next)
        for (; due_ >= 1 && !active_.empty() && blocks; due_ -= 1) slump(ground, blocks);
        if (active_.empty()) due_ = std::min(due_, 1.0);
        if (clock_ - cooled_ > 1) cooled_ = clock_, cool();
    }
    // One of the tiles near the eye, each every ten seconds: its ground is put right where it was noted wrong (by another game too, or before
    // the ground there was known). For this game alone: others do the same when they come near.
    void look_over(V3 eye, const Ground& ground)
    {
        if (tiles_.empty() || !ground || clock_ < looks_over_) return;
        looks_over_ = clock_ + 0.05;
        Tile* oldest = nullptr;
        uint64_t key = 0;
        for (auto& [k, t] : tiles_)
            if (t.some && clock_ - t.looked > 10 && std::hypot((key_x(k) + 0.5) * kTileMetres - eye.x, (key_z(k) + 0.5) * kTileMetres - eye.z) < 34 && (!oldest || t.looked < oldest->looked)) oldest = &t, key = k;
        if (oldest) right_ground(*oldest, key_x(key), key_z(key), ground);
    }
    // Snow that fell on it all, in the steps the tracks fill in by (255 and a track is gone): a pile that nothing more is done to
    // goes under with the lane it lies beside, evenly.
    void fall(double steps) { if (steps > 0) fell_ += steps; }
    double fell() const { return fell_; }
    void clear()
    {
        Piles fresh;
        fresh.lumps = std::move(lumps), fresh.steep_ = std::move(steep_), fresh.version_ = version_ + 1, fresh.seen_ = seen_, fresh.giving = giving, fresh.clears_ = clears_ + 1;
        *this = std::move(fresh);
    }
    uint32_t version() const { return version_; }   // goes up with any change
    uint32_t clears() const { return clears_; }     // ... each time all of it went

    // --- for the drawing ---
    struct Look {                                   // a tile as it is to be seen
        uint64_t key = 0;
        uint32_t version = 0;                       // its heights'
        const std::vector<share::PileStep>* steps = nullptr;
        double scale = 1;                           // how much it has gone under so far: heights read when it was more are so much less now
    };
    // The tiles with something in them within so many metres.
    void around(V3 eye, double radius, std::vector<Look>& out)
    {
        out.clear();
        for (auto& [k, t] : tiles_) {
            if (!t.some || !(left(t, fell_) > 1e-3)) continue;
            const double x = (key_x(k) + 0.5) * kTileMetres - eye.x, z = (key_z(k) + 0.5) * kTileMetres - eye.z;
            if (x * x + z * z < (radius + 6.4) * (radius + 6.4)) out.push_back({k, t.seen, &t.steps, scale_of(t)});
        }
    }
    // Cells of a tile with some of its neighbours' on every side (0.8 m: as far as a bank's shadow is looked for): from (x0, z0) to before (x1, z1), 0..kWithApron.
    static constexpr int kApron = 12, kWithApron = kTile + 2 * kApron;
    struct Box {
        int x0 = kWithApron, z0 = kWithApron, x1 = 0, z1 = 0;
        bool none() const { return x0 >= x1 || z0 >= z1; }
        void take(int ax, int az, int bx, int bz) { x0 = std::min(x0, std::max(ax, 0)), z0 = std::min(z0, std::max(az, 0)), x1 = std::max(x1, std::min(bx, kWithApron)), z1 = std::max(z1, std::min(bz, kWithApron)); }
    };
    double scale(uint64_t key) const { const auto it = tiles_.find(key); return it == tiles_.end() ? 1 : scale_of(it->second); }
    bool lies(uint64_t key) const { const auto it = tiles_.find(key); return it != tiles_.end() && it->second.some; }
    // What changed in it since this was last asked (by each of two that ask). False: nothing.
    bool changes(uint64_t key, int who, Box& box)
    {
        const auto it = tiles_.find(key);
        box = it == tiles_.end() ? Box{} : std::exchange(it->second.box[who & 1], Box{});
        return !box.none();
    }
    // Such cells' heights and their ground (metres over `level`): pairs. blocks: a bit for each of the tile's 8 x 8 blocks that has
    // anything in it or in one beside it.
    bool read(uint64_t key, const Box& box, std::vector<float>& out, double& level, uint64_t& blocks) const
    {
        const int32_t tx = key_x(key), tz = key_z(key);
        const Tile* mine = find(tx, tz);
        if (!mine || mine->base.empty() || box.none()) return false;
        const int wide = box.x1 - box.x0;
        out.assign(size_t(wide) * size_t(box.z1 - box.z0) * 2, 0);
        level = mine->base[0], blocks = 0;
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                const Tile* t = find((long long)tx + dx, (long long)tz + dz);
                if (!t || !t->some) continue;
                for (int b = 0; b < kBlocks * kBlocks; ++b) {
                    if (!t->high[size_t(b)]) continue;
                    const int bx = b % kBlocks + dx * kBlocks, bz = b / kBlocks + dz * kBlocks;
                    for (int j = std::max(bz - 1, 0); j <= std::min(bz + 1, kBlocks - 1); ++j)
                        for (int i = std::max(bx - 1, 0); i <= std::min(bx + 1, kBlocks - 1); ++i) blocks |= 1ull << (j * kBlocks + i);
                }
                // (which of its cells are in the box)
                const int ax = dx * kTile + kApron, az = dz * kTile + kApron;
                const int x0 = std::max(box.x0 - ax, 0), x1 = std::min(box.x1 - ax, kTile), z0 = std::max(box.z0 - az, 0), z1 = std::min(box.z1 - az, kTile);
                if (x0 >= x1 || z0 >= z1) continue;
                const share::PileCells* small_ = t->h.empty() ? &unpacked(*t) : nullptr;
                const float unit = small_ ? float(share::kPileUnit) * shrunk(*t) : 0.0f;
                for (int z = z0; z < z1; ++z)
                    for (int x = x0; x < x1; ++x)
                        out[(size_t(z + az - box.z0) * size_t(wide) + size_t(x + ax - box.x0)) * 2] = small_ ? float(small_->h[size_t(z) * kTile + size_t(x)]) * unit : t->h[size_t(z) * kTile + size_t(x)];
            }
        for (int z = box.z0; z < box.z1; ++z)
            for (int x = box.x0; x < box.x1; ++x) out[(size_t(z - box.z0) * size_t(wide) + size_t(x - box.x0)) * 2 + 1] = float(edge_base(*mine, x - kApron, z - kApron) - level);
        return true;
    }

    // The ground under each of a tile's blocks, metres over its level (read()): in the middle of what it goes through there, and how far
    // it goes from that up and down.
    void ground_of(uint64_t key, std::array<float, kBlocks * kBlocks>& middle, std::array<float, kBlocks * kBlocks>& uneven) const
    {
        middle.fill(0), uneven.fill(0);
        const Tile* t = find(key_x(key), key_z(key));
        if (!t || t->base.empty()) return;
        constexpr int kEach = (kBase - 1) / kBlocks;
        for (int b = 0; b < kBlocks * kBlocks; ++b) {
            float low = 1e9f, top = -1e9f;
            for (int j = b / kBlocks * kEach; j <= (b / kBlocks + 1) * kEach; ++j)
                for (int i = b % kBlocks * kEach; i <= (b % kBlocks + 1) * kEach; ++i) {
                    const float y = t->base[size_t(j) * kBase + size_t(i)] - t->base[0];
                    low = std::min(low, y), top = std::max(top, y);
                }
            middle[size_t(b)] = (low + top) / 2, uneven[size_t(b)] = (top - low) / 2;
        }
    }

    // --- for others and for the disk ---
    // What this game changed in a tile since it was last given out (or came): at most every `pause` seconds for each. The caller sends
    // it on; `whole` tiles where others have nothing of it yet.
    struct Patch {
        uint64_t key = 0;
        share::PileCells cells;
    };
    bool giving = false;                            // others are there to be told
    void take_changes(std::vector<Patch>& out, double pause = 0.4, size_t most = 4)
    {
        out.clear();
        if (!giving) return;
        for (auto& [k, t] : tiles_) {
            if (out.size() >= most) break;
            if (!t.mine || clock_ - t.given < pause) continue;
            warm(t), bake(t);
            Patch p;
            p.key = k, p.cells.whole = !t.known;
            const std::vector<uint8_t> now = bytes_of(t.h);
            if (p.cells.whole) p.cells.h = now;
            else
                for (size_t i = 0; i < now.size(); ++i) p.cells.has[i] = now[i] != t.told[i], p.cells.h[i] = now[i];
            p.cells.ground = centimetres(t.base);
            if (p.cells.whole || std::find(p.cells.has.begin(), p.cells.has.end(), uint8_t(1)) != p.cells.has.end()) t.born = t.baked; // (as it is taken: something done to it)
            for (const share::PileStep& s : t.steps)
                if (p.cells.whole || std::find(t.told_steps.begin(), t.told_steps.end(), s) == t.told_steps.end()) p.cells.steps.push_back(s);
            t.told = now, t.told_steps = t.steps, t.known = true, t.mine = false, t.given = clock_;
            if (!p.cells.empty() || p.cells.whole) out.push_back(std::move(p));
        }
    }
    // Everything here is told anew (another host: it knows nothing of it).
    void tell_all()
    {
        for (auto& [k, t] : tiles_) t.told.clear(), t.told_steps.clear(), t.known = false, t.mine = t.some;
    }
    // Whether something was changed here that wasn't given out yet, or lately enough that it may still be on its way.
    bool working(uint64_t key, double since = 0) const
    {
        const auto it = tiles_.find(key);
        return it != tiles_.end() && (it->second.mine || clock_ - it->second.edited < since);
    }
    // A tile as someone else has it: it is like that here from now on. A patch: its cells are. ago: how much snow fell on it since
    // it was like that (steps as in fall()).
    void put(uint64_t key, const share::PileCells& cells, double ago = 0)
    {
        if (!cells.whole && !tiles_.count(key)) return;    // (a patch of nothing)
        const bool fresh = !tiles_.count(key);
        Tile& t = tiles_[key];
        if (fresh) t.born = t.baked = fell_;
        warm(t), bake(t);
        const float left = float(left_after(ago));
        for (size_t i = 0; i < share::kPileCells; ++i)
            if (cells.whole || cells.has[i]) t.h[i] = float(cells.h[i] * share::kPileUnit) * left;
        if (!cells.ground.empty() && (cells.whole || t.base.empty())) metres(cells.ground, t.base), t.edge = -1, t.edge_again = -1e9, t.looked = -1e9;
        if (t.base.empty()) t.base.assign(share::kPileBases, 0);
        if (cells.whole) t.steps = cells.steps;
        else share::add_steps(t.steps, cells.steps);
        t.told = bytes_of(t.h), t.told_steps = t.steps, t.known = true, t.mine = false, t.worked = clock_ - kCools + 2;
        if (cells.whole || std::find(cells.has.begin(), cells.has.end(), uint8_t(1)) != cells.has.end()) t.born = fell_ - ago;
        t.baked = fell_;
        for (int b = 0; b < kBlocks * kBlocks; ++b) look_at_block(t, b);
        t.some = std::any_of(t.high.begin(), t.high.end(), [](uint8_t v) { return v; });
        ++version_, cells_new(t, key_x(key), key_z(key), 0, 0, kTile, kTile);
    }
    // Nobody has what was given out of it: all of it goes out again once something more happens to it (or now).
    // wait: not for so many seconds.
    void tell_again(uint64_t key, bool now, double wait = 0)
    {
        const auto it = tiles_.find(key);
        if (it == tiles_.end()) return;
        Tile& t = it->second;
        t.told.clear(), t.told_steps.clear(), t.known = false, t.mine = t.mine || now;
        if (wait > 0) t.given = clock_ + wait;
    }
    bool has(uint64_t key) const { return tiles_.count(key) != 0; }
    void forget(uint64_t key)
    {
        const auto it = tiles_.find(key);
        if (it == tiles_.end()) return;
        kept_bytes_ -= it->second.packed.size(), last_ = nullptr;
        cells_new(it->second, key_x(key), key_z(key), 0, 0, kTile, kTile), last_ = nullptr;
        tiles_.erase(it), ++version_;
    }
    // Bytes of what is kept small, and how many tiles are (for the log and the checks).
    size_t kept_bytes() const { return kept_bytes_; }
    size_t memory() const // all that is there for the tiles kept small
    {
        size_t sum = 0;
        for (const auto& [k, t] : tiles_) if (t.h.empty()) sum += sizeof t + t.h.capacity() * 4 + t.told.capacity() + t.packed.capacity() + t.base.capacity() * 4 + (t.steps.capacity() + t.told_steps.capacity()) * sizeof(share::PileStep);
        return sum;
    }
    size_t kept_tiles() const { return size_t(std::count_if(tiles_.begin(), tiles_.end(), [](const auto& t) { return t.second.h.empty(); })); }

private:
    struct Tile {
        std::vector<float> h;                       // metres, while something happens to it (else empty)
        std::vector<uint8_t> packed;                // ... and this
        std::vector<float> base;                    // kBase x kBase: the ground, world metres
        signed char edge = -1;                      // whether the ground falls away somewhere in it: -1 not known yet
        std::vector<share::PileStep> steps;
        std::array<uint8_t, kBlocks * kBlocks> high{}; // whether a block has anything
        std::array<uint8_t, kBlocks * kBlocks> moves{}; // in active_
        std::array<uint8_t, kBlocks * kBlocks> runs{}; // it slid in the last pass
        std::vector<uint8_t> told;                  // what others were told it is (small: just this)
        std::vector<share::PileStep> told_steps;
        bool known = false;                         // others were told of it at all
        bool some = false, mine = false;
        double worked = 0, edited = -1e9, given = -1e9;
        double born = 0, baked = 0;                 // how much snow had fallen when something was last done to it; ... what `h` or `packed` is as of
        double scale = 1;                           // (Look::scale, as of `baked`)
        double edge_again = -1e9;                   // when its ground is looked at again (edge)
        double looked = -1e9;                       // when it was last put right (right_ground)
        uint32_t seen = 0;                          // goes up when it looks different
        Box box[2];                                 // where it does
    };
    static constexpr double kFades = 255;
    // How much is left of a tile's heights since they were written down.
    // (slowly at first and sooner at the end, as the lane beside it is seen to)
    static double left_after(double steps) { return steps >= kFades ? 0.0 : 1 - std::pow(std::max(steps, 0.0) / kFades, 2.2); }
    double left(const Tile& t, double at) const { return left_after(at - t.born); }
    float shrunk(const Tile& t) const { const double then = left(t, t.baked); return then > 0 ? float(left(t, fell_) / then) : 0.0f; }
    void bake(Tile& t)
    {
        if (t.h.empty() || t.baked == fell_) return;
        const float by = shrunk(t);
        for (float& h : t.h) h *= by;
        t.baked = fell_, t.scale *= by;
        if (t.scale < 1e-3) t.scale = 1, looks_new(t, 0, 0, kWithApron, kWithApron);
    }
    double scale_of(const Tile& t) const { return t.scale * shrunk(t); }
    // The ground under a tile's cell, or one just beside it (as it goes on from its edge).
    static double edge_base(const Tile& t, int x, int z)
    {
        const double fx = std::clamp((x + 0.5) / kBaseStep, 0.0, kBase - 1.001), fz = std::clamp((z + 0.5) / kBaseStep, 0.0, kBase - 1.001);
        const int i = int(fx), j = int(fz);
        const double u = fx - i, v = fz - j;
        auto b = [&](int a, int c) { return double(t.base[size_t(c) * kBase + size_t(a)]); };
        return (b(i, j) * (1 - u) + b(i + 1, j) * u) * (1 - v) + (b(i, j + 1) * (1 - u) + b(i + 1, j + 1) * u) * v;
    }
    void looks_new(Tile& t, int ax, int az, int bx, int bz)
    {
        t.seen = ++seen_;
        for (Box& b : t.box) b.take(ax, az, bx, bz);
    }
    // These cells of a tile (0..kTile) look different: in it, and in the neighbours that have them beside their own.
    void cells_new(Tile& t, long long tx, long long tz, int ax, int az, int bx, int bz)
    {
        looks_new(t, ax + kApron, az + kApron, bx + kApron, bz + kApron);
        for (int dz = az < kApron ? -1 : 0; dz <= (bz > kTile - kApron ? 1 : 0); ++dz)
            for (int dx = ax < kApron ? -1 : 0; dx <= (bx > kTile - kApron ? 1 : 0); ++dx)
                if (dx || dz)
                    if (Tile* o = find(tx + dx, tz + dz)) looks_new(*o, ax - dx * kTile + kApron, az - dz * kTile + kApron, bx - dx * kTile + kApron, bz - dz * kTile + kApron);
    }
    static size_t index(long long x, long long z) { return size_t(z & (kTile - 1)) * kTile + size_t(x & (kTile - 1)); }
    const Tile* find(long long tx, long long tz) const
    {
        const uint64_t k = key_of(tx, tz);
        if (last_ && k == last_key_) return last_;
        const auto it = tiles_.find(k);
        if (it == tiles_.end()) return nullptr;
        last_key_ = k, last_ = &it->second;         // (elements of an unordered_map stay where they are)
        return last_;
    }
    Tile* find(long long tx, long long tz) { return const_cast<Tile*>(std::as_const(*this).find(tx, tz)); }
    static bool block_high(const Tile& t, long long x, long long z) { return t.high[size_t(((z & (kTile - 1)) / kBlock) * kBlocks + (x & (kTile - 1)) / kBlock)] != 0; }
    // u, v: in tiles.
    static double base_at(const Tile& t, double u, double v)
    {
        const double x = std::clamp((u - std::floor(u)) * (kBase - 1), 0.0, kBase - 1.001), z = std::clamp((v - std::floor(v)) * (kBase - 1), 0.0, kBase - 1.001);
        const int i = int(x), j = int(z);
        const double fx = x - i, fz = z - j;
        auto b = [&](int a, int c) { return double(t.base[size_t(c) * kBase + size_t(a)]); };
        return (b(i, j) * (1 - fx) + b(i + 1, j) * fx) * (1 - fz) + (b(i, j + 1) * (1 - fx) + b(i + 1, j + 1) * fx) * fz;
    }
    static std::vector<uint8_t> bytes_of(const std::vector<float>& h)
    {
        std::vector<uint8_t> out(h.size());
        for (size_t i = 0; i < h.size(); ++i) out[i] = uint8_t(std::clamp(int(std::lround(h[i] / share::kPileUnit)), 0, 255));
        return out;
    }
    static std::vector<int32_t> centimetres(const std::vector<float>& base)
    {
        std::vector<int32_t> out(base.size());
        for (size_t i = 0; i < base.size(); ++i) out[i] = int32_t(std::lround(base[i] * 100.0));
        return out;
    }
    static void metres(const std::vector<int32_t>& ground, std::vector<float>& base)
    {
        base.resize(share::kPileBases);
        for (size_t i = 0; i < base.size(); ++i) base[i] = float(ground[i] / 100.0);
    }
    static share::PileCells cells_of(const Tile& t)
    {
        share::PileCells c;
        c.h = bytes_of(t.h), c.ground = centimetres(t.base), c.steps = t.steps;
        return c;
    }
    const share::PileCells& unpacked(const Tile& t) const // (the last few asked for)
    {
        for (Unpacked& u : unpacked_)
            if (u.of == &t && u.at == t.worked && u.size == t.packed.size()) { u.used = ++uses_; return u.cells; }
        Unpacked* old = &unpacked_[0];
        for (Unpacked& u : unpacked_) if (u.used < old->used) old = &u;
        old->of = &t, old->at = t.worked, old->size = t.packed.size(), old->used = ++uses_;
        if (!share::unpack_pile(t.packed.data(), t.packed.size(), old->cells)) old->cells = share::PileCells{};
        return old->cells;
    }
    void warm(Tile& t)
    {
        if (!t.h.empty()) return;
        t.h.assign(share::kPileCells, 0.0f);
        if (!t.packed.empty()) {
            const share::PileCells& c = unpacked(t);
            const float by = shrunk(t), unit = float(share::kPileUnit) * by;
            for (size_t i = 0; i < share::kPileCells; ++i) t.h[i] = float(c.h[i]) * unit;
            t.baked = fell_, t.scale *= by;
            if (t.known) t.told = c.h, t.told_steps = t.steps;
            kept_bytes_ -= t.packed.size(), t.packed.clear();
        }
        t.worked = clock_;
    }
    // The tile, ready to be changed. near_: a place in it with its ground's height, for one that is new.
    // Whether a cell is beyond an edge: the tile's ground goes on there as if it were level, the real one is far below.
    static constexpr double kEdge = 0.5;
    // y: how high the snow comes there. Where that is the real ground's height (it is pushed about below the edge), the tile's ground goes there.
    bool over_edge(Tile& t, long long x, long long z, double y_, const Ground& ground)
    {
        if (!ground || t.base.empty() || t.edge == 0) return false;
        const long long tx = share::floor_div(x, kTile), tz = share::floor_div(z, kTile);
        double y = 0;
        if (t.edge < 0) {                           // (looked at once; again now and then where not all of its ground is known yet)
            if (clock_ < t.edge_again) return false;
            t.edge_again = clock_ + 1;
            int known = 0;
            bool falls = false;
            for (int i = 0; i < int(share::kPileBases); ++i) {
                const double from = t.base[size_t(i)], step = kTileMetres / (kBase - 1);
                if (!ground({double(tx) * kTileMetres + (i % kBase) * step, from, double(tz) * kTileMetres + (i / kBase) * step}, y)) continue;
                ++known, falls = falls || std::fabs(from - y) > kEdge;
            }
            if (known == int(share::kPileBases) || falls) t.edge = falls;
            if (!falls) return false;
        }
        const auto from = [&] { return base_at(t, (double(x - tx * kTile) + 0.5) / kTile, (double(z - tz * kTile) + 0.5) / kTile); };
        const double was = from();
        if (!ground({middle_of(x), was, middle_of(z)}, y) || std::fabs(was - y) <= kEdge) return false;
        if (std::fabs(y - y_) >= std::fabs(was - y_)) return was > y || on_a_wall(t, x - tx * kTile, z - tz * kTile); // (it lies on the tile's level: beyond the edge, or under a roof)
        ground_anew(t, tx, tz, x, z, y, ground);
        return std::fabs(from() - y) > kEdge;       // (other snow lies too near, at the other height)
    }
    // The tile's ground goes from the top of a wall to its foot there: no slope is as steep.
    static bool on_a_wall(const Tile& t, long long x, long long z)
    {
        const size_t i = size_t(std::clamp(int(x * 2 + 1) / (2 * kBaseStep), 0, kBase - 2)), j = size_t(std::clamp(int(z * 2 + 1) / (2 * kBaseStep), 0, kBase - 2));
        const float a = t.base[j * kBase + i], b = t.base[j * kBase + i + 1], c = t.base[(j + 1) * kBase + i], d = t.base[(j + 1) * kBase + i + 1];
        return std::max({std::fabs(b - a), std::fabs(d - c), std::fabs(c - a), std::fabs(d - b)}) > 1.4f;
    }
    // The tile's ground around a cell, noted anew: snow comes there at another height (y) than that of the tile when it began. What hung in the
    // air by the old one is gone; where snow lies rightly the ground stays.
    void ground_anew(Tile& t, long long tx, long long tz, long long x, long long z, double y, const Ground& ground)
    {
        const int cx = int(x - tx * kTile), cz = int(z - tz * kTile), i0 = std::clamp((cx * 2 + 1) / (2 * kBaseStep), 0, kBase - 2), j0 = std::clamp((cz * 2 + 1) / (2 * kBaseStep), 0, kBase - 2);
        const auto at = [&](long long cell, long long tile) { return double(tile * kTile + cell) * kCell; };
        const float old[4] = {t.base[size_t(j0) * kBase + size_t(i0)], t.base[size_t(j0) * kBase + size_t(i0) + 1], t.base[size_t(j0 + 1) * kBase + size_t(i0)], t.base[size_t(j0 + 1) * kBase + size_t(i0) + 1]};
        float now[4];
        for (int k = 0; k < 4; ++k) {
            double real = 0;
            if (!ground({at((i0 + k % 2) * kBaseStep, tx), y, at((j0 + k / 2) * kBaseStep, tz)}, real) || std::fabs(real - y) > 1.6) real = y; // (a wall's top or foot: as high as here)
            now[k] = float(real);
        }
        const auto set = [&](const float (&to)[4]) { for (int k = 0; k < 4; ++k) t.base[size_t(j0 + k / 2) * kBase + size_t(i0 + k % 2)] = to[k]; };
        const int ax = std::max((i0 - 1) * kBaseStep, 0), bx = std::min((i0 + 2) * kBaseStep, kTile), az = std::max((j0 - 1) * kBaseStep, 0), bz = std::min((j0 + 2) * kBaseStep, kTile);
        const auto off = [&](int cx_, int cz_, double there) { return std::fabs(base_at(t, (cx_ + 0.5) / kTile, (cz_ + 0.5) / kTile) - there) > kEdge; };
        hangs_.clear();
        for (int cz_ = az; cz_ < bz; ++cz_)
            for (int cx_ = ax; cx_ < bx; ++cx_) {
                const size_t i = size_t(cz_) * kTile + size_t(cx_);
                double there = 0;
                if (t.h[i] < 0.01f || !ground({at(cx_, tx) + kCell / 2, y, at(cz_, tz) + kCell / 2}, there)) continue;
                const bool hung = off(cx_, cz_, there);
                set(now);
                const bool hangs = off(cx_, cz_, there);
                set(old);
                if (hangs && !hung) return;                             // (that would take the ground from under it)
                if (hangs) hangs_.push_back(i);
            }
        set(now);
        for (const size_t i : hangs_) t.h[i] = 0;
        t.known = false, t.told.clear(), t.told_steps.clear();          // (others get it with its ground)
        note(t);
        if (clock_ - t.looked > 0.25) right_ground(t, tx, tz, ground);  // (all around it too: not one square at another height than those beside it)
        cells_new(t, tx, tz, ax, az, bx, bz);
    }
    static V3 place(long long tx, long long tz, int i, double y)
    {
        constexpr double kStep = kTileMetres / (kBase - 1);
        return {double(tx) * kTileMetres + (i % kBase) * kStep, y, double(tz) * kTileMetres + (i / kBase) * kStep};
    }
    // The ground's height at one of a tile's places, from that of the one before it: as it is where it goes on evenly, else level.
    // (up and down a hill too, as steep as 60 degrees: there the ground is half as high half the way, or it goes on beyond as it does here,
    // where a hill begins or ends. A wall or an edge does neither.)
    static double level(long long tx, long long tz, int i, double from, const Ground& ground, int before = -1)
    {
        double y = 0, half = 0;
        if (!ground || !ground(place(tx, tz, i, from), y)) return from;
        const double rise = std::fabs(y - from);
        if (rise < 0.35 || (before < 0 && rise < 0.5)) return y;
        if (before < 0 || rise > 1.1) return from;
        V3 mid = place(tx, tz, i, from);
        const V3 was = place(tx, tz, before, from);
        mid.x = (mid.x + was.x) / 2, mid.z = (mid.z + was.z) / 2;
        if (ground(mid, half) && std::fabs(half - (y + from) / 2) < 0.12 + 0.22 * rise) return y;
        V3 on = place(tx, tz, i, y), back = was;
        on.x += on.x - was.x, on.z += on.z - was.z, back.x -= on.x / 2 - was.x / 2, back.z -= on.z / 2 - was.z / 2;
        const auto as_here = [&](double more) { return more * (y - from) > 0 && std::fabs(more) > 0.6 * rise && std::fabs(more) < 1.7 * rise; };
        if (double far_ = 0; ground(on, far_) && as_here(far_ - y)) return y;
        if (double far_ = 0; ground(back, far_) && as_here(from - far_)) return y;
        return from;
    }
    // A tile's ground, put right from the places where it is as the real one, on and on wherever that goes on evenly: not over a wall, nor onto
    // a roof. What it had is kept where snow would lose its ground by it (at the top of an edge).
    void right_ground(Tile& t, long long tx, long long tz, const Ground& ground)
    {
        t.looked = clock_;
        if (!ground || t.base.empty()) return;
        constexpr int kAll = int(share::kPileBases);
        std::array<double, kAll> real{};
        std::array<char, kAll> is{}, held{};                            // is: 1 as the real one, 2 to be
        std::vector<int> turn;
        bool wrong = false;
        for (int i = 0; i < kAll; ++i) {
            const double was = t.base[size_t(i)];
            if (!ground(place(tx, tz, i, was), real[size_t(i)])) { real[size_t(i)] = std::numeric_limits<double>::quiet_NaN(); continue; }
            if (std::fabs(real[size_t(i)] - was) <= 0.35) is[size_t(i)] = 1, turn.push_back(i);
            else wrong = true;
        }
        if (!wrong || turn.empty()) return;
        const std::vector<int> right = turn;
        std::vector<float> now;
        for (int again = 0; again < 12; ++again) {
            now = t.base, turn = right;
            std::array<char, kAll> done = is;
            bool some = false;
            for (const int i : right) now[size_t(i)] = float(real[size_t(i)]); // (those that are a little off too, once it is done)
            for (size_t n = 0; n < turn.size(); ++n) {
                const int i = turn[n], x = i % kBase, z = i / kBase;
                for (int side = 0; side < 4; ++side) {
                    const int ox = x + (side == 0 ? -1 : side == 1 ? 1 : 0), oz = z + (side == 2 ? -1 : side == 3 ? 1 : 0), o = oz * kBase + ox;
                    if (ox < 0 || oz < 0 || ox >= kBase || oz >= kBase || done[size_t(o)] || held[size_t(o)] || std::isnan(real[size_t(o)])) continue;
                    if (std::fabs(level(tx, tz, o, real[size_t(i)], ground, i) - real[size_t(o)]) > 0.02) continue;
                    now[size_t(o)] = float(real[size_t(o)]), done[size_t(o)] = 2, some = true, turn.push_back(o);
                }
            }
            if (!some) return;
            // Snow that lay on its ground and wouldn't any more: the corners of that square stay as they were.
            bool lost = false;
            const share::PileCells* small_ = t.h.empty() ? &unpacked(t) : nullptr;
            const auto between = [](const std::vector<float>& b, int i, int j, double u, double v) {
                const size_t k = size_t(j) * kBase + size_t(i);
                return (b[k] * (1 - u) + b[k + 1] * u) * (1 - v) + (b[k + kBase] * (1 - u) + b[k + kBase + 1] * u) * v;
            };
            for (int q = 0; q < (kBase - 1) * (kBase - 1); ++q) {
                const int i = q % (kBase - 1), j = q / (kBase - 1);
                const size_t k[4] = {size_t(j) * kBase + size_t(i), size_t(j) * kBase + size_t(i) + 1, size_t(j + 1) * kBase + size_t(i), size_t(j + 1) * kBase + size_t(i) + 1};
                if (std::none_of(k, k + 4, [&](size_t c) { return done[c] == 2; }) || !t.high[size_t(j / 2 * kBlocks + i / 2)]) continue;
                int worse = 0;
                for (int c = 0; c < kBaseStep * kBaseStep; ++c) {
                    const int cx = i * kBaseStep + c % kBaseStep, cz = j * kBaseStep + c / kBaseStep;
                    const size_t at = size_t(cz) * kTile + size_t(cx);
                    if (small_ ? small_->h[at] < 2 : t.h[at] < 0.01f) continue;
                    const double u = (c % kBaseStep + 0.5) / kBaseStep, v = (c / kBaseStep + 0.5) / kBaseStep, was = between(t.base, i, j, u, v), then = between(now, i, j, u, v);
                    double there = 0;
                    if (!ground({(double(tx) * kTile + cx + 0.5) * kCell, was, (double(tz) * kTile + cz + 0.5) * kCell}, there)) continue;
                    worse += (std::fabs(then - there) > kEdge) - (std::fabs(was - there) > kEdge);
                }
                if (worse <= 0) continue;
                for (const size_t c : k) if (done[c] == 2) held[c] = 1, lost = true;
            }
            if (!lost) break;
            now = t.base;                                               // (should it never settle: as it was)
        }
        if (now == t.base) return;
        t.base = std::move(now), t.edge = -1, t.edge_again = -1e9, ++version_;
        cells_new(t, tx, tz, 0, 0, kTile, kTile);
    }
    Tile& at_work(long long tx, long long tz, V3 near_, const Ground& ground)
    {
        if (Tile* t = find(tx, tz)) { warm(*t); return *t; }
        Tile& t = tiles_[key_of(tx, tz)];
        t.h.assign(share::kPileCells, 0.0f), t.worked = clock_, t.born = t.baked = fell_;
        cells_new(t, tx, tz, 0, 0, kTile, kTile);
        t.base.assign(share::kPileBases, std::numeric_limits<float>::quiet_NaN());
        // Its edges are its neighbours' where they have any; from the place it begins at outward, wherever the ground goes on evenly.
        for (int k = 0; k < kBase; ++k)
            for (int side = 0; side < 4; ++side) {
                const Tile* o = std::as_const(*this).find(tx + (side == 0 ? -1 : side == 1 ? 1 : 0), tz + (side == 2 ? -1 : side == 3 ? 1 : 0));
                if (!o || o == &t || o->base.empty()) continue;
                const int mx = side == 0 ? 0 : side == 1 ? kBase - 1 : k, mz = side == 2 ? 0 : side == 3 ? kBase - 1 : k;
                const auto even = [&](float y) {            // (not one on a tower, or far below; nor one that goes on in the air over the ground this begins on)
                    double real = 0;
                    if (std::fabs(y - near_.y) >= 30) return false;
                    return !ground || !ground({(double(tx) + double(mx) / (kBase - 1)) * kTileMetres, y, (double(tz) + double(mz) / (kBase - 1)) * kTileMetres}, real) || std::fabs(y - real) <= kEdge || std::fabs(real - near_.y) >= std::fabs(y - near_.y);
                };
                const int ox = side == 0 ? kBase - 1 : side == 1 ? 0 : k, oz = side == 2 ? kBase - 1 : side == 3 ? 0 : k;
                if (const float y = o->base[size_t(oz * kBase + ox)]; even(y)) t.base[size_t(mz * kBase + mx)] = y;
            }
        const double step = kTileMetres / (kBase - 1);
        const int first = std::clamp(int(std::lround((near_.z - double(tz) * kTileMetres) / step)), 0, kBase - 1) * kBase + std::clamp(int(std::lround((near_.x - double(tx) * kTileMetres) / step)), 0, kBase - 1);
        std::vector<char> done(share::kPileBases, 0);
        std::vector<int> turn = {first};
        if (std::isnan(t.base[size_t(first)])) t.base[size_t(first)] = float(level(tx, tz, first, near_.y, ground));
        done[size_t(first)] = 1;
        for (size_t n = 0; n < turn.size(); ++n) {
            const int i = turn[n], x = i % kBase, z = i / kBase;
            for (int side = 0; side < 4; ++side) {
                const int ox = x + (side == 0 ? -1 : side == 1 ? 1 : 0), oz = z + (side == 2 ? -1 : side == 3 ? 1 : 0);
                if (ox < 0 || oz < 0 || ox >= kBase || oz >= kBase || done[size_t(oz * kBase + ox)]) continue;
                const int o = oz * kBase + ox;
                if (std::isnan(t.base[size_t(o)])) t.base[size_t(o)] = float(level(tx, tz, o, t.base[size_t(i)], ground, i));
                done[size_t(o)] = 1, turn.push_back(o);
            }
        }
        return t;
    }
    void note(Tile& t) { bake(t), t.born = t.baked, t.mine = true, t.worked = t.edited = clock_, ++version_; }
    void changed(Tile& t, long long x, long long z)
    {
        const int b = int(((z & (kTile - 1)) / kBlock) * kBlocks + (x & (kTile - 1)) / kBlock);
        if (t.h[index(x, z)] > 0) t.high[size_t(b)] = 1, t.some = true;
        note(t);
        wake(t, share::floor_div(x, kBlock), share::floor_div(z, kBlock));
        // What lies beside it may slide in, and its neighbours' edges look different.
        const int cx = int(x & (kBlock - 1)), cz = int(z & (kBlock - 1));
        if (cx == 0 || cz == 0 || cx == kBlock - 1 || cz == kBlock - 1)
            for (int dz = cz == 0 ? -1 : 0; dz <= (cz == kBlock - 1 ? 1 : 0); ++dz)
                for (int dx = cx == 0 ? -1 : 0; dx <= (cx == kBlock - 1 ? 1 : 0); ++dx)
                    if (dx || dz) wake_at(share::floor_div(x, kBlock) + dx, share::floor_div(z, kBlock) + dz);
        const int tx = int(x & (kTile - 1)), tz = int(z & (kTile - 1));
        cells_new(t, share::floor_div(x, kTile), share::floor_div(z, kTile), tx, tz, tx + 1, tz + 1);
    }
    void wake(Tile& t, long long bx, long long bz)
    {
        uint8_t& m = t.moves[size_t((bz & (kBlocks - 1)) * kBlocks + (bx & (kBlocks - 1)))];
        if (!m) m = 1, active_.push_back(key_of(bx, bz));
    }
    void wake_at(long long bx, long long bz)
    {
        if (Tile* t = find(share::floor_div(bx, kBlocks), share::floor_div(bz, kBlocks)); t && !t->h.empty() && t->high[size_t((bz & (kBlocks - 1)) * kBlocks + (bx & (kBlocks - 1)))]) wake(*t, bx, bz);
    }
    void look_at_block(Tile& t, int b)
    {
        uint8_t any_ = 0;
        const int bx = b % kBlocks, bz = b / kBlocks;
        for (int z = bz * kBlock; z < (bz + 1) * kBlock && !any_; ++z)
            for (int x = bx * kBlock; x < (bx + 1) * kBlock && !any_; ++x) any_ = t.h[size_t(z) * kTile + size_t(x)] > 0;
        t.high[size_t(b)] = any_;
    }
    // One pass over the blocks something moved in: what is steeper than it can lie goes to the lower cells around.
    void slump(const Ground& ground, size_t& blocks)
    {
        turn_.swap(active_);
        active_.clear();
        for (size_t n = 0; n < turn_.size(); ++n) {
            const long long bx = key_x(turn_[n]), bz = key_z(turn_[n]);
            Tile* t = find(share::floor_div(bx, kBlocks), share::floor_div(bz, kBlocks));
            if (!t) continue;
            if (!blocks) { active_.push_back(turn_[n]); continue; } // (later)
            --blocks;
            t->moves[size_t((bz & (kBlocks - 1)) * kBlocks + (bx & (kBlocks - 1)))] = 0;
            if (t->h.empty()) continue;
            for (int k = 0; k < 6 && slump_block(*t, bx, bz, ground); ++k) {} // (what is far too steep comes down at once)
        }
        turn_.clear();
    }
    // True: something in it was far too steep.
    bool slump_block(Tile& t, long long bx, long long bz, const Ground& ground)
    {
        constexpr int kW = kBlock + 2;
        const long long x0 = bx * kBlock - 1, z0 = bz * kBlock - 1;
        float h[kW * kW], g[kW * kW], by[kW * kW] = {};
        for (int j = 0; j < kW; ++j)
            for (int i = 0; i < kW; ++i) {
                const long long x = x0 + i, z = z0 + j;
                const bool in = i > 0 && j > 0 && i < kW - 1 && j < kW - 1;
                const Tile* o = in ? &t : std::as_const(*this).find(share::floor_div(x, kTile), share::floor_div(z, kTile));
                h[j * kW + i] = !o ? 0 : !o->h.empty() ? o->h[index(x, z)] : peek(x, z);
                g[j * kW + i] = o && !o->base.empty() ? float(base_at(*o, (double(x) + 0.5) / kTile, (double(z) + 0.5) / kTile) - t.base[0]) : std::numeric_limits<float>::quiet_NaN();
            }
        static constexpr int kNext[8] = {-1, 1, -kW, kW, -kW - 1, -kW + 1, kW - 1, kW + 1};
        // (not everywhere as steep: clods hold, loose places run)
        const float* holds = how_steep();
        uint8_t& runs = t.runs[size_t((bz & (kBlocks - 1)) * kBlocks + (bx & (kBlocks - 1)))];
        const float more = runs ? kRuns : kHolds;
        static constexpr float kFar[2] = {float(kCell), float(kCell * 1.41421356)};
        bool any_ = false, out = false, wild = false;
        for (int j = 1; j < kW - 1; ++j)
            for (int i = 1; i < kW - 1; ++i) {
                const int c = j * kW + i;
                if (h[c] < 0.02f) continue;                              // (a thin rest holds together)
                const float steep = h[c] > kHighest ? 0.0f : more * holds[size_t(((z0 + j) & 63) * 64 + ((x0 + i) & 63))];
                float over[8], most = 0, sum = 0;
                for (int k = 0; k < 8; ++k) {
                    const int o = c + kNext[k];
                    const float ground_o = std::isnan(g[o]) ? g[c] : g[o];
                    over[k] = std::max(0.0f, h[c] + g[c] - h[o] - ground_o - steep * kFar[k > 3]);
                    most = std::max(most, over[k]), sum += over[k];
                }
                wild = wild || most > 0.12f;
                if (h[c] > kHighest && most <= 0) by[c] -= h[c] - kHighest, any_ = true; // (as high as it gets)
                if (most < 0.002f) continue;
                const float goes = std::min(h[c] - 0.01f, most * 0.4f);
                if (goes < 0.0004f) continue;
                by[c] -= goes, any_ = true;
                for (int k = 0; k < 8; ++k)
                    if (over[k] > 0) {
                        const int o = c + kNext[k], x = o % kW, z = o / kW;
                        by[o] += goes * over[k] / sum;
                        out = out || x == 0 || z == 0 || x == kW - 1 || z == kW - 1;
                    }
            }
        runs = any_;
        if (!any_) return false;
        for (int j = 0; j < kW; ++j)
            for (int i = 0; i < kW; ++i) {
                const float d = by[j * kW + i];
                if (d == 0) continue;
                const bool in = i > 0 && j > 0 && i < kW - 1 && j < kW - 1;
                if (in && d > 0 && t.edge && over_edge(t, x0 + i, z0 + j, double(t.base[0]) + g[j * kW + i], ground)) continue; // (off the edge it goes)
                if (in) t.h[index(x0 + i, z0 + j)] = std::max(0.0f, t.h[index(x0 + i, z0 + j)] + d);
                else raise(x0 + i, z0 + j, d, double(t.base[0]) + (std::isnan(g[j * kW + i]) ? g[std::clamp(j, 1, kW - 2) * kW + std::clamp(i, 1, kW - 2)] : g[j * kW + i]), ground);
            }
        t.high[size_t((bz & (kBlocks - 1)) * kBlocks + (bx & (kBlocks - 1)))] = 1, t.some = true;
        // (its own edge cells may let more in, its neighbours' look changes with them)
        note(t);
        wake(t, bx, bz);
        for (int k = 0; k < 4; ++k) wake_at(bx + (k == 0 ? -1 : k == 1 ? 1 : 0), bz + (k == 2 ? -1 : k == 3 ? 1 : 0));
        const int cx = int(bx & (kBlocks - 1)) * kBlock, cz = int(bz & (kBlocks - 1)) * kBlock;
        cells_new(t, share::floor_div(bx, kBlocks), share::floor_div(bz, kBlocks), cx, cz, cx + kBlock, cz + kBlock);
        return wild;
    }
    // How steep it lies, by cell, over and over every 64 of them (4.5 m).
    const float* how_steep()
    {
        if (steep_.empty()) {
            steep_.assign(64 * 64, kStays);
            if (!lumps.noise.empty())
                for (int j = 0; j < 64; ++j)
                    for (int i = 0; i < 64; ++i) { // (the noise itself, squeezed: blobs three or four cells across)
                        const float n = 0.6f * lumps.noise[size_t((j * 2 & 63) * 64 + (i * 2 & 63))] + 0.4f * lumps.noise[size_t(((j * 3 + 17) & 63) * 64 + ((i * 3 + 41) & 63))];
                        steep_[size_t(j * 64 + i)] = kStays * std::clamp(1.0f + (n - 0.5f) * 2.4f, 0.62f, 1.45f);
                    }
        }
        return steep_.data();
    }
    void cool()
    {
        for (auto it = tiles_.begin(); it != tiles_.end();) {
            Tile& t = it->second;
            if (fell_ - t.born >= kFades) {         // (snowed under)
                const uint64_t k = it->first;
                ++it, forget(k);
                continue;
            }
            if (fell_ - t.baked >= 1) bake(t);
            if (t.scale < 1e-3) t.scale = 1, cells_new(t, key_x(it->first), key_z(it->first), 0, 0, kTile, kTile);
            if (t.h.empty() || clock_ - t.worked < kCools || (t.mine && giving) || std::any_of(t.moves.begin(), t.moves.end(), [](uint8_t m) { return m; })) { ++it; continue; }
            for (int b = 0; b < kBlocks * kBlocks; ++b) look_at_block(t, b);
            t.some = std::any_of(t.high.begin(), t.high.end(), [](uint8_t v) { return v; });
            if (!t.some) { last_ = nullptr, it = tiles_.erase(it); continue; } // (nothing left of it, and whoever is to know does)
            bake(t);
            t.packed = share::pack_pile(cells_of(t));
            kept_bytes_ += t.packed.size();
            t.packed.shrink_to_fit();
            std::vector<float>().swap(t.h), std::vector<uint8_t>().swap(t.told), std::vector<share::PileStep>().swap(t.told_steps), t.mine = false;
            t.known = t.known && giving;
            ++it;
        }
        if (kept_bytes_ <= kKeptBytes) return;
        std::vector<std::pair<double, uint64_t>> age;
        for (const auto& [k, t] : tiles_) if (t.h.empty()) age.push_back({t.worked, k});
        std::sort(age.begin(), age.end());
        for (const auto& [when, k] : age) {
            if (kept_bytes_ <= kKeptBytes - kKeptBytes / 8) break;
            kept_bytes_ -= tiles_[k].packed.size(), tiles_.erase(k);
        }
        last_ = nullptr;
    }

    std::unordered_map<uint64_t, Tile> tiles_;
    std::vector<uint64_t> active_, turn_;           // blocks (key_of their place) something moves in
    mutable uint64_t last_key_ = 0;
    mutable const Tile* last_ = nullptr;
    struct Unpacked {
        const Tile* of = nullptr;
        double at = 0;                              // (its last change: what is kept small is of then)
        size_t size = 0;
        uint64_t used = 0;
        share::PileCells cells;
    };
    mutable std::array<Unpacked, 25> unpacked_;
    mutable uint64_t uses_ = 0;
    std::vector<float> weights_, steep_;
    std::vector<size_t> hangs_;
    double clock_ = 0, due_ = 0, cooled_ = 0, fell_ = 0, looks_over_ = 0;
    size_t kept_bytes_ = 0;
    uint32_t version_ = 0, seen_ = 0, clears_ = 0;
};

} // namespace xmas
