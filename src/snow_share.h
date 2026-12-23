// Christmas Spirit: tracks shared through the server. This part: the tiles and how their cells
// travel. No GL, no network: the caller reads tiles back and sends the chunks.
//
// A tile is 256 x 256 cells of the sharp tracks (3.5 cm), two bytes a cell: pressed, ridge (the tracks texture's R and G). Tiles
// sit on a world-fixed grid. Only cells that went up are sent, and the receiver keeps the higher value of each byte (the press
// shader's own MAX), so a chunk sent twice, out of order or by two players who both saw a track changes nothing.
//
// A chunk is self-contained: it starts with the cell it begins at, then runs of
//   [cells to skip (varint)] [cells that follow (varint, >= 1)] [two bytes for each of them]
// A chunk is checked whole before any cell of it is used: a damaged one changes nothing.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace xmas::share {

constexpr int kTile = 256;                             // cells a side
constexpr size_t kCells = size_t(kTile) * kTile;       // cells in a tile
constexpr size_t kBytes = kCells * 2;                  // pressed, ridge
constexpr double kCellMetres = 0.035;                  // GroundMap::kCell
constexpr double kTileMetres = kTile * kCellMetres;    // 8.96 m

// Rounded down (towards minus infinity, as world cells are on both sides of 0); b > 0.
constexpr long long floor_div(long long a, long long b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
// The tile a world cell is in.
constexpr long long tile_of(long long cell) { return floor_div(cell, kTile); }

// Unsigned LEB128.
inline void put_varint(std::vector<uint8_t>& out, uint32_t v)
{
    while (v >= 0x80) out.push_back(uint8_t(v | 0x80)), v >>= 7;
    out.push_back(uint8_t(v));
}
// False: runs past `end` or longer than five bytes / bigger than 32 bits.
inline bool get_varint(const uint8_t*& p, const uint8_t* end, uint32_t& v)
{
    v = 0;
    for (int shift = 0; shift < 35; shift += 7) {
        if (p >= end) return false;
        const uint8_t b = *p++;
        if (shift == 28 && (b & 0x70)) return false;
        v |= uint32_t(b & 0x7f) << shift;
        if (!(b & 0x80)) return true;
    }
    return false;
}

// The cells of `now` that are higher than in `before` (both kBytes; before null: all cells that aren't zero), as chunks of at
// most `room` bytes each. Returns how many cells went up.
inline size_t encode(const uint8_t* now, const uint8_t* before, size_t room, std::vector<std::vector<uint8_t>>& chunks)
{
    chunks.clear();
    if (room < 16) return 0; // (a chunk needs room for its start, one run's header and a cell)
    auto up = [&](size_t i) {
        const uint8_t a = before ? before[2 * i] : 0, b = before ? before[2 * i + 1] : 0;
        return now[2 * i] > a || now[2 * i + 1] > b;
    };
    size_t changed = 0;
    std::vector<uint8_t> chunk;
    size_t last = 0;
    bool runs = false; // the chunk has a run (one with only its start cell is never sent)
    auto open = [&](size_t at) {
        chunk.clear();
        put_varint(chunk, uint32_t(at));
        last = at, runs = false;
    };
    size_t i = 0;
    bool started = false;
    while (i < kCells) {
        if (!up(i)) {
            ++i;
            continue;
        }
        size_t n = i;
        // A run takes in short gaps (cheaper than a new run's header); a cell that didn't go up is sent as it is now (the
        // receiver's MAX keeps its own if that is higher).
        while (n < kCells && (up(n) || (n + 2 < kCells && (up(n + 1) || up(n + 2))))) ++n;
        while (i < n) {
            if (!started) open(i), started = true;
            // What fits: the skip and count varints (at most 3 bytes each here) and two bytes a cell.
            const size_t used = chunk.size() + 6;
            if (used + 2 > room) { // the chunk is full: a new one starts at this cell
                if (runs) chunks.push_back(chunk);
                open(i);
                continue;
            }
            const size_t fit = std::min(n - i, (room - used) / 2);
            put_varint(chunk, uint32_t(i - last));
            put_varint(chunk, uint32_t(fit));
            runs = true;
            for (size_t k = i; k < i + fit; ++k) {
                chunk.push_back(now[2 * k]), chunk.push_back(now[2 * k + 1]);
                changed += up(k);
            }
            i += fit, last = i;
        }
    }
    if (started && runs) chunks.push_back(chunk);
    return changed;
}

// Puts a chunk into `tile` (kBytes), keeping the higher byte of each cell; `since`: snow that fell since the chunk's values were
// stored (1/255 steps), taken off them first. False (tile unchanged): the chunk is damaged. `cells`: how many it named.
inline bool apply(const uint8_t* data, size_t size, uint8_t* tile, uint8_t since = 0, size_t* cells = nullptr)
{
    // First the whole chunk is checked, then used.
    for (int pass = 0; pass < 2; ++pass) {
        const uint8_t* p = data;
        const uint8_t* const end = data + size;
        uint32_t at = 0;
        if (!get_varint(p, end, at) || at >= kCells) return false;
        size_t cell = at, named = 0;
        while (p < end) {
            uint32_t skip = 0, n = 0;
            if (!get_varint(p, end, skip) || !get_varint(p, end, n) || n == 0) return false;
            if (skip > kCells - cell || n > kCells - cell - skip || size_t(end - p) < size_t(n) * 2) return false;
            cell += skip;
            if (pass == 1)
                for (uint32_t k = 0; k < n; ++k) {
                    uint8_t* t = tile + 2 * (cell + k);
                    const uint8_t a = p[2 * k] > since ? uint8_t(p[2 * k] - since) : 0, b = p[2 * k + 1] > since ? uint8_t(p[2 * k + 1] - since) : 0;
                    t[0] = std::max(t[0], a), t[1] = std::max(t[1], b);
                }
            p += size_t(n) * 2, cell += n, named += n;
        }
        if (pass == 0 && named == 0) return false; // (a chunk always names a cell)
        if (pass == 1 && cells) *cells = named;
    }
    return true;
}

// A tile as the wide map holds it (11.2 cm cells, only how far pressed): the mean of the pressed values of the sharp cells whose
// centres fall in each of its cells. All that is seen of a tile more than 36 m away.
constexpr int kWideCells = 80; // a side
constexpr size_t kWideBytes = size_t(kWideCells) * kWideCells;
inline void wide_of(const uint8_t* cells, uint8_t* wide)
{
    // (cell i begins at the first sharp cell whose centre is past i * 3.2)
    static const auto first = [] {
        struct { int at[kWideCells + 1]; } f{};
        for (int i = 0; i <= kWideCells; ++i) f.at[i] = (i * 32 - 5 + 9) / 10;
        return f;
    }();
    for (int j = 0; j < kWideCells; ++j)
        for (int i = 0; i < kWideCells; ++i) {
            unsigned sum = 0, n = 0;
            for (int b = first.at[j]; b < first.at[j + 1]; ++b)
                for (int a = first.at[i]; a < first.at[i + 1]; ++a) sum += cells[2 * (size_t(b) * kTile + size_t(a))], ++n;
            wide[j * kWideCells + i] = uint8_t(n ? (sum + n / 2) / n : 0);
        }
}

} // namespace xmas::share
