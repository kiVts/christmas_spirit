// Christmas Spirit: tracks far from the camera. The wide map only reaches so far; tiles of it that go out of reach are kept
// here, small, until the camera comes back. Distance loses nothing: only new snow fills them.
#pragma once
#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <cstdlib>
#include <unordered_map>
#include <vector>

namespace xmas {

// What is seen of wide tracks (n x n cells, `stride` bytes a row) from hundreds of metres away: a cell for 4 x 4 of them. What is cleared all over is as
// cleared; ruts and steps are narrower than a cell and leave next to nothing.
// Whether the ground is seen at a place of a map of n x n cells of 28 cm (0 untouched .. 255 cleared), as the picture has it: what was
// just cleared, and a lane (as pressed all around as here; a wheel's track isn't) until more than half of it is white.
inline bool looks_clear(const uint8_t* cells, int n, int x, int z)
{
    if (x < 0 || z < 0 || x >= n || z >= n) return false;
    const int here = cells[size_t(z) * size_t(n) + size_t(x)];
    if (here > 0.74 * 255) return true;
    if (here < 0.30 * 255) return false;
    double alike = 0;
    int looked = 0;
    for (int dz = -2; dz <= 2; ++dz)
        for (int dx = -2; dx <= 2; ++dx) {
            if (dx * dx + dz * dz > 4 || x + dx < 0 || z + dz < 0 || x + dx >= n || z + dz >= n) continue;
            alike += std::min(double(cells[size_t(z + dz) * size_t(n) + size_t(x + dx)]) / here, 1.0), ++looked;
        }
    return alike > 0.9 * looked; // (three cells side by side, a loader's tyre, are 0.85)
}

constexpr int kDistantOf = 4;
inline void distant_of(const uint8_t* wide, int n, uint8_t* out)
{
    const int m = n / kDistantOf;
    std::vector<uint8_t> all(size_t(m) * size_t(m));                       // whether all of a cell is as pressed
    for (int j = 0; j < m; ++j)
        for (int i = 0; i < m; ++i) {
            unsigned sum = 0, least = 255;
            for (int b = 0; b < kDistantOf; ++b)
                for (int a = 0; a < kDistantOf; ++a) {
                    const unsigned v = wide[size_t(j * kDistantOf + b) * size_t(n) + size_t(i * kDistantOf + a)];
                    sum += v, least = std::min(least, v);
                }
            out[size_t(j) * size_t(m) + size_t(i)] = uint8_t((sum + 8) / 16);
            all[size_t(j) * size_t(m) + size_t(i)] = sum && least * 16 * 10 >= sum * 6;
        }
    // (at least two by two of them: a wheel's rut can fill one; what lies past the tile's border counts as the same)
    const auto is = [&](int i, int j) { return i < 0 || j < 0 || i >= m || j >= m || all[size_t(j) * size_t(m) + size_t(i)]; };
    const auto core = [&](int i, int j) { return is(i, j) && (is(i - 1, j) || is(i + 1, j)) && (is(i, j - 1) || is(i, j + 1)); };
    for (int j = 0; j < m; ++j)
        for (int i = 0; i < m; ++i) {
            uint8_t& v = out[size_t(j) * size_t(m) + size_t(i)];
            if (!v) continue;
            bool lane = false;                                             // it, or its border
            for (int b = std::max(j - 1, 0); b <= std::min(j + 1, m - 1) && !lane; ++b)
                for (int a = std::max(i - 1, 0); a <= std::min(i + 1, m - 1) && !lane; ++a) lane = core(a, b);
            if (!lane) v = uint8_t(v * 3 / 10);
        }
}

class TrackStore {
public:
    static constexpr int kTile = 256; // cells a side
    static constexpr size_t kCells = size_t(kTile) * kTile;
    static constexpr size_t kMostBytes = 96u << 20;

    // filled: how much snow has fallen into every track so far (in 1/255), at this moment.
    void put(int x, int z, const uint8_t* cells, uint64_t filled)
    {
        Tile t;
        t.filled = filled;
        for (size_t i = 0; i < kCells;) {
            size_t n = i;
            while (n < kCells && !cells[n] && n - i < 0x7fff) ++n;
            if (n > i) { // nothing pressed: only how long
                t.data.push_back(uint8_t(0x80 | (n - i) >> 8)), t.data.push_back(uint8_t(n - i));
                i = n;
                continue;
            }
            while (n < kCells && n - i < 0x7fff && (cells[n] || (n + 2 < kCells && (cells[n + 1] || cells[n + 2])))) ++n;
            t.data.push_back(uint8_t((n - i) >> 8)), t.data.push_back(uint8_t(n - i));
            t.data.insert(t.data.end(), cells + i, cells + n);
            i = n;
        }
        t.data.shrink_to_fit();
        drop(x, z);
        if (t.data.size() <= 6) return; // an empty one
        bytes_ += t.data.size();
        tiles_[key(x, z)] = std::move(t);
        while (bytes_ > kMostBytes) drop_farthest(x, z);
    }
    // Back into `cells`, with the snow that fell since; false: nothing was pressed there.
    bool take(int x, int z, uint8_t* cells, uint64_t filled)
    {
        const bool any = peek(x, z, cells, filled);
        drop(x, z);
        return any;
    }
    bool has(int x, int z) const { return tiles_.count(key(x, z)) != 0; }
    // The same, and it stays.
    bool peek(int x, int z, uint8_t* cells, uint64_t filled) const
    {
        const auto it = tiles_.find(key(x, z));
        if (it == tiles_.end()) return false;
        const uint64_t since = filled - it->second.filled;
        const std::vector<uint8_t>& d = it->second.data;
        bool any = false;
        size_t out = 0;
        for (size_t i = 0; i + 1 < d.size() && out < kCells;) {
            const bool empty = d[i] & 0x80;
            size_t n = size_t(d[i] & 0x7f) << 8 | d[i + 1];
            i += 2;
            for (; n && out < kCells; --n, ++out) {
                cells[out] = empty ? 0 : uint8_t(d[i] > since ? d[i] - since : 0);
                any = any || cells[out];
                i += !empty;
            }
        }
        for (; out < kCells; ++out) cells[out] = 0;
        return any;
    }
    void clear() { tiles_.clear(), bytes_ = 0; }
    size_t count() const { return tiles_.size(); }
    size_t bytes() const { return bytes_; }
    template <class F>
    void each(F&& f) const { for (const auto& [k, t] : tiles_) f(int(uint32_t(k >> 32)), int(uint32_t(k))); } // (x, z)

private:
    struct Tile {
        std::vector<uint8_t> data;
        uint64_t filled = 0;
    };
    static uint64_t key(int x, int z) { return uint64_t(uint32_t(x)) << 32 | uint32_t(z); }
    void drop(int x, int z)
    {
        const auto it = tiles_.find(key(x, z));
        if (it == tiles_.end()) return;
        bytes_ -= it->second.data.size();
        tiles_.erase(it);
    }
    void drop_farthest(int x, int z)
    {
        int fx = x, fz = z;
        long long most = -1;
        for (const auto& [k, t] : tiles_) {
            const int tx = int(uint32_t(k >> 32)), tz = int(uint32_t(k));
            const long long d = std::llabs((long long)tx - x) + std::llabs((long long)tz - z);
            if (d > most) most = d, fx = tx, fz = tz;
        }
        drop(fx, fz);
    }
    std::unordered_map<uint64_t, Tile> tiles_;
    size_t bytes_ = 0;
};

} // namespace xmas
