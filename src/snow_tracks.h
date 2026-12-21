// Christmas Spirit: tracks far from the camera. The wide map only reaches so far; tiles of it that go out of reach are kept
// here, small, until the camera comes back. Distance loses nothing: only new snow fills them.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <unordered_map>
#include <vector>

namespace xmas {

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
        drop(x, z);
        return any;
    }
    void clear() { tiles_.clear(), bytes_ = 0; }
    size_t count() const { return tiles_.size(); }
    size_t bytes() const { return bytes_; }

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
