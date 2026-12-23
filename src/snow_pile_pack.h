// Christmas Spirit: snow that lies piled up (what blades pushed aside), a tile of it as bytes: for the disk, for the way through the
// network, and for what is far away. No GL, no network. Nothing is lost but what is finer than kPileUnit.
//
// A tile is one of the tracks' tiles (8.96 m, the same grid): 128 x 128 heights, 7 cm apart; the height of the ground under them,
// 17 x 17 every 56 cm; and the steps somebody left in them. Whole, or a patch: only the cells that changed.
#pragma once
#include "snow_share_pack.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace xmas::share {

constexpr int kPileTile = 128;                               // cells a side
constexpr size_t kPileCells = size_t(kPileTile) * kPileTile;
constexpr double kPileCell = kTileMetres / kPileTile;        // 7 cm
constexpr double kPileUnit = 0.00625;                        // metres of height: 255 are 1.6 m
constexpr int kPileBase = 17;                                // heights of the ground a side
constexpr size_t kPileBases = size_t(kPileBase) * kPileBase;
constexpr size_t kPileDents = 96;                            // steps kept in a tile

constexpr int kPileSpan = 10000;                             // the most a tile's ground goes up and down, centimetres
struct PileStep {                                            // a step: where in the tile (65536ths), its way, how big
    uint16_t x = 0, z = 0;
    uint8_t turn = 0, length = 0;                            // 256ths of a turn; centimetres
    bool operator==(const PileStep&) const = default;
};
struct PileCells {
    bool whole = true;                                       // else only the cells in `has`
    std::vector<uint8_t> h, has;                             // kPileCells each (has: 1 or 0; whole: not used)
    std::vector<int32_t> ground;                             // kPileBases, centimetres (world); empty: not known
    std::vector<PileStep> steps;                             // whole: all of them; a patch: new ones
    PileCells() : h(kPileCells, 0), has(kPileCells, 0) {}
    bool empty() const { return whole ? std::all_of(h.begin(), h.end(), [](uint8_t v) { return !v; }) : steps.empty() && std::none_of(has.begin(), has.end(), [](uint8_t v) { return v; }); }
};

namespace pack_detail {
constexpr int kPileBlock = 8, kPileBlocks = kPileTile / kPileBlock;

// A whole number, mostly small.
struct Number {
    std::array<Prob, 8> zero, sign;
    std::array<std::array<Prob, 24>, 8> size;
    std::array<Prob, 256> bits;
    Number() { zero.fill(kEven), sign.fill(kEven), bits.fill(kEven); for (auto& s : size) s.fill(kEven); }
    template <class Coder>
    bool code(Coder& c, size_t ctx, int32_t& v)
    {
        constexpr bool reading = std::is_same_v<Coder, In>;
        if (!c.bit(zero[ctx], v != 0)) return v = 0, true;
        const bool down = c.bit(sign[ctx], v < 0);
        const uint32_t much = reading ? 0 : uint32_t(std::abs(int64_t(v)));  // 1..
        int n = 0;
        if constexpr (!reading) while (much >> (n + 1)) ++n;
        int at = 0;
        if constexpr (reading) { while (at < 23 && c.bit(size[ctx][size_t(at)])) ++at; n = at; }
        else for (; at < 23 && c.bit(size[ctx][size_t(at)], at < n); ++at) {}
        uint32_t got = 1;
        for (int s = n - 1; s >= 0; --s) {
            Prob low = kEven;
            Prob& p = s >= n - 2 && n < 16 ? bits[size_t(n * 8 + int(got & 3) + (s == n - 2 ? 4 : 0))] : low;
            got = got << 1 | uint32_t(c.bit(p, much >> s & 1));
        }
        if constexpr (reading) v = down ? -int32_t(got) : int32_t(got);
        return true;
    }
};
template <class Coder>
void raw(Coder& c, uint32_t& v, int bits)
{
    uint32_t got = 0;
    for (int s = bits - 1; s >= 0; --s) {
        Prob even = kEven;
        got = got << 1 | uint32_t(c.bit(even, v >> s & 1));
    }
    v = got;
}
inline int32_t med(int32_t a, int32_t b, int32_t d) { return d >= std::max(a, b) ? std::min(a, b) : d <= std::min(a, b) ? std::max(a, b) : a + b - d; }

template <class Coder>
bool walk_pile(Coder& c, PileCells& t)
{
    constexpr bool reading = std::is_same_v<Coder, In>;
    Prob flag[3] = {kEven, kEven, kEven};
    t.whole = c.bit(flag[0], t.whole);
    // The heights.
    std::array<Prob, 3> block;
    std::array<Prob, 16> cell;
    block.fill(kEven), cell.fill(kEven);
    Number number;
    uint8_t blocks[kPileBlocks + 1][kPileBlocks + 1] = {};
    auto named = [&](size_t i) { return t.whole ? t.h[i] != 0 : t.has[i] != 0; };
    for (int bz = 0; bz < kPileBlocks; ++bz)
        for (int bx = 0; bx < kPileBlocks; ++bx) {
            bool any = false;
            if constexpr (!reading)
                for (int k = 0; k < kPileBlock * kPileBlock && !any; ++k) any = named(size_t(bz * kPileBlock + k / kPileBlock) * kPileTile + size_t(bx * kPileBlock + k % kPileBlock));
            any = c.bit(block[blocks[bz][bx + 1] + blocks[bz + 1][bx]], any);
            blocks[bz + 1][bx + 1] = any;
            if (!any) continue;
            for (int z = bz * kPileBlock; z < (bz + 1) * kPileBlock; ++z)
                for (int x = bx * kPileBlock; x < (bx + 1) * kPileBlock; ++x) {
                    const size_t i = size_t(z) * kPileTile + size_t(x);
                    const bool w = x && named(i - 1), n = z && named(i - kPileTile), nw = x && z && named(i - kPileTile - 1),
                               ne = z && x + 1 < kPileTile && (x % kPileBlock != kPileBlock - 1 || z % kPileBlock == 0) && named(i - kPileTile + 1);
                    const bool here = c.bit(cell[size_t(int(w) + 2 * n + 4 * nw + 8 * ne)], named(i));
                    if constexpr (reading) t.has[i] = here;
                    if (!here) continue;
                    const int32_t a = w ? t.h[i - 1] : 0, b = n ? t.h[i - kPileTile] : 0, d = nw ? t.h[i - kPileTile - 1] : 0;
                    const int32_t guess = w && n ? nw ? med(a, b, d) : (a + b) / 2 : w ? a : n ? b : 0;
                    const int unlike = w && n ? std::abs(a - b) + (nw ? std::abs(a - d) : 0) : 64;
                    int32_t off = reading ? 0 : int32_t(t.h[i]) - guess;
                    number.code(c, size_t(unlike < 2 ? 0 : unlike < 5 ? 1 : unlike < 12 ? 2 : unlike < 28 ? 3 : unlike < 64 ? 4 : 5), off);
                    if constexpr (reading) {
                        const int32_t v = guess + off;
                        if (v < (t.whole ? 1 : 0) || v > 255) return false;
                        t.h[i] = uint8_t(v);
                    }
                }
        }
    // The ground.
    bool ground = !t.ground.empty();
    ground = c.bit(flag[1], ground);
    if (ground) {
        if constexpr (reading) t.ground.assign(kPileBases, 0);
        Number level;
        uint32_t first = uint32_t(t.ground[0]);
        raw(c, first, 32);
        t.ground[0] = int32_t(first);
        if (std::abs(int64_t(t.ground[0])) > 2000000) return false; // (20 km)
        for (int i = 1; i < int(kPileBases); ++i) {
            const int x = i % kPileBase, z = i / kPileBase;
            const int32_t guess = x && z ? med(t.ground[size_t(i - 1)], t.ground[size_t(i - kPileBase)], t.ground[size_t(i - kPileBase - 1)]) : t.ground[size_t(x ? i - 1 : i - kPileBase)];
            int32_t off = reading ? 0 : std::clamp(t.ground[size_t(i)] - guess, -(1 << 22), 1 << 22);
            level.code(c, 0, off);
            t.ground[size_t(i)] = guess + off;
            if (std::abs(int64_t(t.ground[size_t(i)])) > 20000000) return false;
        }
        if (const auto [low, high] = std::minmax_element(t.ground.begin(), t.ground.end()); int64_t(*high) - *low > kPileSpan) return false; // (made up)
    }
    // The steps.
    uint32_t n = uint32_t(std::min(t.steps.size(), kPileDents));
    raw(c, n, 7);
    if (n > kPileDents) return false;
    if constexpr (reading) t.steps.assign(n, {});
    for (uint32_t i = 0; i < n; ++i) {
        PileStep& s = t.steps[i];
        uint32_t x = s.x, z = s.z, turn = s.turn, length = s.length;
        raw(c, x, 16), raw(c, z, 16), raw(c, turn, 8), raw(c, length, 8);
        s = {uint16_t(x), uint16_t(z), uint8_t(turn), uint8_t(length)};
    }
    return true;
}
} // namespace pack_detail

constexpr uint8_t kPileFormat = 1;
inline std::vector<uint8_t> pack_pile(const PileCells& t)
{
    std::vector<uint8_t> out = {kPileFormat};
    pack_detail::Out c{out};
    pack_detail::walk_pile(c, const_cast<PileCells&>(t)); // (writes nothing that isn't there already when packing)
    c.end();
    while (out.size() > 2 && out.back() == 0) out.pop_back();
    return out;
}
// False: damaged, or a newer version's.
inline bool unpack_pile(const uint8_t* data, size_t size, PileCells& t)
{
    t = PileCells{};
    if (size < 2 || data[0] != kPileFormat) return false;
    pack_detail::In c(data + 1, size - 1);
    if (!pack_detail::walk_pile(c, t) || c.p != c.end) return false;
    if (t.whole) t.has.assign(kPileCells, 0);
    return true;
}
// Steps somebody left, to those there are.
inline void add_steps(std::vector<PileStep>& to, const std::vector<PileStep>& more)
{
    // (every game that sees somebody walk makes that step, each a little beside the others': within 12 cm it is the same one)
    const auto same = [](const PileStep& a, const PileStep& b) { return std::hypot(double(a.x) - b.x, double(a.z) - b.z) < 0.12 / (kPileTile * 0.07) * 65536; };
    for (const PileStep& s : more)
        if (std::none_of(to.begin(), to.end(), [&](const PileStep& o) { return same(o, s); })) to.push_back(s);
    if (to.size() > kPileDents) to.erase(to.begin(), to.end() - ptrdiff_t(kPileDents));
}
// What a patch changes of a tile. (The ground is taken where the tile had none.)
inline void put_patch(PileCells& tile, const PileCells& patch)
{
    if (patch.whole) {
        const std::vector<int32_t> ground = patch.ground.empty() ? tile.ground : patch.ground;
        tile = patch, tile.ground = ground;
        return;
    }
    for (size_t i = 0; i < kPileCells; ++i) if (patch.has[i]) tile.h[i] = patch.h[i];
    if (tile.ground.empty()) tile.ground = patch.ground;
    add_steps(tile.steps, patch.steps);
}

} // namespace xmas::share
