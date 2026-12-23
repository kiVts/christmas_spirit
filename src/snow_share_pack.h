// Christmas Spirit: tracks shared through the server, a tile's cells made small for the way (nothing lost: the same cells come
// out). No GL, no network, no allocation but the result.
//
// The cells a message names lie together (ruts, prints, a plowed lane) and look like the ones beside them, so: which 8 x 8
// blocks have any, which cells of those, and each value as the difference from what its neighbours suggest, all as yes/no
// questions whose likely answer costs next to nothing (an adaptive binary range coder, as in LZMA). Cells it doesn't name
// come out as zero, which the receiver's MAX leaves alone.
#pragma once
#include "snow_share.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <type_traits>
#include <vector>

namespace xmas::share {
namespace pack_detail {

constexpr int kBlock = 8, kBlocks = kTile / kBlock;
constexpr uint32_t kTop = 1u << 24;
using Prob = uint16_t; // of a "no", in 4096ths
constexpr Prob kEven = 2048;

struct Out {
    std::vector<uint8_t>& bytes;
    uint64_t low = 0;
    uint32_t range = 0xffffffffu;
    uint8_t cache = 0;
    uint64_t pending = 1;
    void shift()
    {
        if (uint32_t(low) < 0xff000000u || (low >> 32)) {
            uint8_t c = cache;
            do bytes.push_back(uint8_t(c + uint8_t(low >> 32))), c = 0xff;
            while (--pending);
            cache = uint8_t(low >> 24);
        }
        ++pending;
        low = (low & 0x00ffffffu) << 8;
    }
    bool bit(Prob& p, bool b)
    {
        const uint32_t bound = (range >> 12) * p;
        if (!b) range = bound, p = Prob(p + ((4096 - p) >> 4));
        else low += bound, range -= bound, p = Prob(p - (p >> 4));
        while (range < kTop) range <<= 8, shift();
        return b;
    }
    void end() { for (int i = 0; i < 5; ++i) shift(); }
};
struct In {
    const uint8_t *p, *end;
    uint32_t range = 0xffffffffu, code = 0;
    size_t over = 0; // bytes read past the end
    uint8_t next() { return p < end ? *p++ : (++over, uint8_t(0)); }
    In(const uint8_t* data, size_t size) : p(data), end(data + size) { for (int i = 0; i < 5; ++i) code = code << 8 | next(); }
    bool bit(Prob& q, bool = false)
    {
        const uint32_t bound = (range >> 12) * q;
        bool b;
        if (code < bound) range = bound, q = Prob(q + ((4096 - q) >> 4)), b = false;
        else code -= bound, range -= bound, q = Prob(q - (q >> 4)), b = true;
        while (range < kTop) range <<= 8, code = code << 8 | next();
        return b;
    }
};

struct Model {
    std::array<Prob, 3> block;
    std::array<Prob, 16> cell;
    struct Value {
        std::array<std::array<Prob, 2>, 12> zero;
        std::array<Prob, 3> sign;
        std::array<std::array<Prob, 16>, 12> size; // how many bits the difference has
        std::array<std::array<Prob, 256>, 1> bits;
    } value[2];
    Model()
    {
        auto* p = reinterpret_cast<Prob*>(this);
        for (size_t i = 0; i < sizeof(Model) / sizeof(Prob); ++i) p[i] = kEven;
    }
};

inline int activity(int d) { return d == 0 ? 0 : d < 3 ? 1 : d < 8 ? 2 : d < 20 ? 3 : d < 50 ? 4 : 5; }

// One walk over the tile for both ways: `t` holds the cells (written while reading), `has` which are named.
template <class Coder>
bool walk(Coder& c, uint8_t* t, uint8_t* has)
{
    constexpr bool reading = std::is_same_v<Coder, In>;
    Model m;
    uint8_t blocks[kBlocks + 1][kBlocks + 1] = {}; // (a border of none above and to the left)
    for (int bz = 0; bz < kBlocks; ++bz)
        for (int bx = 0; bx < kBlocks; ++bx) {
            bool any = false;
            if constexpr (!reading)
                for (int z = 0; z < kBlock && !any; ++z) {
                    uint64_t row;
                    std::memcpy(&row, has + (bz * kBlock + z) * kTile + bx * kBlock, 8);
                    any = row != 0;
                }
            any = c.bit(m.block[blocks[bz][bx + 1] + blocks[bz + 1][bx]], any);
            blocks[bz + 1][bx + 1] = any;
            if (!any) continue;
            for (int z = bz * kBlock; z < (bz + 1) * kBlock; ++z)
                for (int x = bx * kBlock; x < (bx + 1) * kBlock; ++x) {
                    const int i = z * kTile + x;
                    const bool w = x && has[i - 1], n = z && has[i - kTile], nw = x && z && has[i - kTile - 1], 
                               ne = z && x + 1 < kTile && (x % kBlock != kBlock - 1 || z % kBlock == 0) && has[i - kTile + 1]; // (the block to the right comes later)
                    const bool named = c.bit(m.cell[size_t(int(w) + 2 * n + 4 * nw + 8 * ne)], has[i] != 0);
                    if constexpr (reading) has[i] = named;
                    if (!named) continue;
                    int spread = 0;
                    for (int k = 0; k < 2; ++k) {
                        const int a = w ? t[2 * (i - 1) + k] : 0, b = n ? t[2 * (i - kTile) + k] : 0, d = nw ? t[2 * (i - kTile - 1) + k] : 0;
                        int guess;
                        if (w && n && nw) guess = d >= std::max(a, b) ? std::min(a, b) : d <= std::min(a, b) ? std::max(a, b) : a + b - d;
                        else guess = w ? a : n ? b : nw ? d : 0;
                        const int unlike = w && n ? std::abs(a - b) + (nw ? std::abs(a - d) : 0) : 30;
                        const int ctx = activity(unlike) + 6 * (k == 0 ? int(guess > 0) : int(spread > 4));
                        auto& v = m.value[k];
                        int diff = reading ? 0 : int(t[2 * i + k]) - guess;
                        if (c.bit(v.zero[size_t(ctx)][guess > 0], diff != 0)) {
                            // (at the ends of 0..255 only one way is left)
                            bool down = diff < 0;
                            if (guess == 0) down = false;
                            else if (guess == 255) down = true;
                            else down = c.bit(v.sign[size_t(k)], down);
                            const uint32_t size = uint32_t(std::abs(diff)) - 1; // 0..254
                            int bits = 0;
                            if constexpr (!reading) while ((size + 1) >> (bits + 1)) ++bits;
                            int at = 0;
                            if constexpr (reading) { while (at < 8 && c.bit(v.size[size_t(ctx)][size_t(at)])) ++at; bits = at; }
                            else for (; at < 8 && c.bit(v.size[size_t(ctx)][size_t(at)], at < bits); ++at) {}
                            uint32_t got = 1;
                            for (int s = bits - 1; s >= 0; --s) {
                                Prob low = kEven; // (the last bits are noise: not worth learning)
                                Prob& p = s >= bits - 2 ? v.bits[0][size_t(bits * 8 + int(got & 3) + (s == bits - 2 ? 4 : 0))] : low;
                                got = got << 1 | uint32_t(c.bit(p, (size + 1) >> s & 1));
                            }
                            if constexpr (reading) diff = down ? -int(got) : int(got);
                        }
                        spread += std::abs(diff);
                        if constexpr (reading) {
                            const int value = guess + diff;
                            if (value < 0 || value > 255) return false;
                            t[2 * i + k] = uint8_t(value);
                        }
                    }
                }
        }
    return true;
}
} // namespace pack_detail

// The cells of `now` higher than in `before` (kBytes each; before null: all that aren't zero), small. Empty: none is.
inline std::vector<uint8_t> pack(const uint8_t* now, const uint8_t* before, size_t* cells = nullptr)
{
    std::vector<uint8_t> out;
    std::vector<uint8_t> has(kCells);
    size_t named = 0;
    for (size_t i = 0; i < kCells; ++i) {
        const uint8_t a = before ? before[2 * i] : 0, b = before ? before[2 * i + 1] : 0;
        named += has[i] = now[2 * i] > a || now[2 * i + 1] > b;
    }
    if (cells) *cells = named;
    if (!named) return out;
    out.reserve(named + 64);
    pack_detail::Out c{out};
    pack_detail::walk(c, const_cast<uint8_t*>(now), has.data()); // (writes nothing when packing)
    c.end();
    while (!out.empty() && out.back() == 0) out.pop_back(); // (read as zeros past the end)
    return out;
}
// Back into `tile` (kBytes, all zero before); `cells`: how many it names. False: damaged; the tile is no good then.
inline bool unpack(const uint8_t* data, size_t size, uint8_t* tile, size_t* cells = nullptr)
{
    if (!size) return false;
    std::vector<uint8_t> has(kCells);
    pack_detail::In c(data, size);
    if (!pack_detail::walk(c, tile, has.data()) || c.p != c.end) return false;
    const size_t named = size_t(std::count(has.begin(), has.end(), uint8_t(1)));
    if (cells) *cells = named;
    return named != 0; // (one always names a cell)
}

// The same for a tile's wide form (kWideBytes).
inline std::vector<uint8_t> pack_wide(const uint8_t* wide)
{
    std::vector<uint8_t> tile(kBytes, 0);
    for (int z = 0; z < kWideCells; ++z)
        for (int x = 0; x < kWideCells; ++x) tile[2 * (size_t(z) * kTile + size_t(x))] = wide[z * kWideCells + x];
    return pack(tile.data(), nullptr);
}
inline bool unpack_wide(const uint8_t* data, size_t size, uint8_t* wide)
{
    std::vector<uint8_t> tile(kBytes, 0);
    if (!unpack(data, size, tile.data())) return false;
    for (int z = 0; z < kWideCells; ++z)
        for (int x = 0; x < kWideCells; ++x) wide[z * kWideCells + x] = tile[2 * (size_t(z) * kTile + size_t(x))];
    return true;
}

} // namespace xmas::share
