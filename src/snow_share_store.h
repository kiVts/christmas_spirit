// Christmas Spirit: tracks shared through the server, the host's store. No GL, no network,
// no files: the caller sends what it returns and writes save() where it likes.
//
// Tiles are kept as one chunk each (snow_share.h, against an empty tile), with the `filled` count they were stored at: snow
// that fell since comes off every value when the tile is next used. A tile's version goes up each time something in it goes up;
// players ask for tiles newer than the version they have.
#pragma once
#include "snow_share.h"

#include <cstdint>
#include <cstring>
#include <map>
#include <unordered_map>
#include <vector>

namespace xmas::share {

constexpr int32_t kFarthestTile = 120000;         // tiles from the world's origin (1075 km: the game's islands reach past 100 km)
constexpr size_t kStoreBytes = 64u << 20;         // kept tiles at most (the least recently touched go first)
constexpr size_t kTileBytes = 150;                // what a tile takes besides its chunk (here and in the file)

inline uint64_t tile_key(int32_t x, int32_t z) { return uint64_t(uint32_t(x)) << 32 | uint32_t(z); }
inline bool tile_in_reach(int32_t x, int32_t z) { return x >= -kFarthestTile && x <= kFarthestTile && z >= -kFarthestTile && z <= kFarthestTile; }

class Store {
public:
    explicit Store(size_t most_bytes = kStoreBytes) : most_(most_bytes) {}
    struct Tile {
        std::vector<uint8_t> chunk; // the whole tile (an empty vector: nothing pressed)
        uint64_t filled = 0;        // the snow count its values are at
        uint32_t version = 0;
        uint8_t highest = 0;        // of its values: once that much snow fell on them nothing of the tile is left
        uint64_t touched = 0;       // a running count: what was touched longest ago goes first
    };

    // Snow fallen into every track since the start (1/255 steps). Only goes up.
    void set_filled(uint64_t filled) { filled_ = std::max(filled_, filled); }
    uint64_t filled() const { return filled_; }

    // A chunk from a player: its values are at `stamp` (the snow count the player had). False: refused (damaged, out of reach,
    // from the future). `went_up`: whether anything in the tile went up (its version did then).
    bool put(int32_t x, int32_t z, const uint8_t* data, size_t size, uint64_t stamp, bool* went_up = nullptr)
    {
        if (went_up) *went_up = false;
        if (!tile_in_reach(x, z) || stamp > filled_) return false;
        std::vector<uint8_t> tile(kBytes, 0);
        const auto it = tiles_.find(tile_key(x, z));
        if (it != tiles_.end()) load(it->second, tile.data());
        std::vector<uint8_t> before = tile;
        const uint64_t late = filled_ - stamp;
        if (!apply(data, size, tile.data(), uint8_t(std::min<uint64_t>(late, 255)))) return false;
        if (tile == before) {
            if (it != tiles_.end()) it->second.touched = ++clock_;
            return true;
        }
        store(tiles_[tile_key(x, z)], tile.data(), 1);
        if (went_up) *went_up = true;
        return true;
    }
    // A tile this game pressed itself, all its cells (kBytes, at the current count): the higher of each stays, kept once
    // however much went up. Its version goes up by `steps`: a number for each message that carries a part of it to others.
    // False: nothing went up.
    bool raise(int32_t x, int32_t z, const uint8_t* cells, uint32_t steps = 1)
    {
        if (!tile_in_reach(x, z)) return false;
        std::vector<uint8_t> tile(kBytes, 0);
        const auto it = tiles_.find(tile_key(x, z));
        if (it != tiles_.end()) load(it->second, tile.data()), it->second.touched = ++clock_;
        bool up = false;
        for (size_t i = 0; i < kBytes; ++i) up |= cells[i] > tile[i], tile[i] = std::max(tile[i], cells[i]);
        if (!up) return false;
        store(tiles_[tile_key(x, z)], tile.data(), steps);
        return true;
    }
    // The tile now (kBytes; snow fallen since taken off). False: none kept there (cells untouched).
    bool get(int32_t x, int32_t z, uint8_t* cells, uint32_t* version = nullptr) const
    {
        const auto it = tiles_.find(tile_key(x, z));
        if (it == tiles_.end()) return false;
        std::memset(cells, 0, kBytes);
        load(it->second, cells);
        if (version) *version = it->second.version;
        return true;
    }
    uint32_t version(int32_t x, int32_t z) const
    {
        const auto it = tiles_.find(tile_key(x, z));
        return it == tiles_.end() ? 0 : it->second.version;
    }
    // Tiles snowed full are forgotten (cheap: nothing is worked out for it). Returns how many were.
    size_t settle()
    {
        if (settled_ == filled_) return 0; // (no snow since the last time)
        settled_ = filled_;
        size_t gone = 0;
        for (auto it = tiles_.begin(); it != tiles_.end();) {
            if (filled_ - it->second.filled < it->second.highest) {
                ++it;
                continue;
            }
            bytes_ -= size_of(it->second);
            it = tiles_.erase(it), ++gone;
        }
        return gone;
    }
    void clear() { tiles_.clear(), bytes_ = 0; }
    // Another host's tracks from here on: its snow count starts anew too. (Versions go on: none comes twice.)
    void restart() { clear(), filled_ = 0, settled_ = ~0ull; }
    size_t count() const { return tiles_.size(); }
    size_t bytes() const { return bytes_; }
    uint32_t newest() const { return version_; }
    uint64_t stored() const { return stored_; } // how often a tile was worked out and kept anew (what costs time here)

    // The store as bytes (to keep on disk) and back. load_from: false and the store untouched when damaged.
    std::vector<uint8_t> save() const
    {
        std::vector<uint8_t> out;
        auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back(uint8_t(v >> (8 * i))); };
        auto u64 = [&](uint64_t v) { for (int i = 0; i < 8; ++i) out.push_back(uint8_t(v >> (8 * i))); };
        out.insert(out.end(), {'X', 'S', 'N', 'T'});
        u32(kFormat), u64(filled_), u32(version_), u32(uint32_t(tiles_.size()));
        std::map<uint64_t, const Tile*> order; // (the same store gives the same bytes)
        for (const auto& [key, t] : tiles_) order[key] = &t;
        for (const auto& [key, t] : order) {
            u64(key), u64(t->filled), u32(t->version), u32(uint32_t(t->chunk.size()));
            out.insert(out.end(), t->chunk.begin(), t->chunk.end());
        }
        u32(crc32(out.data(), out.size()));
        return out;
    }
    bool load_from(const uint8_t* data, size_t size)
    {
        if (size < 28 || std::memcmp(data, "XSNT", 4) != 0) return false;
        if (crc32(data, size - 4) != rd32(data + size - 4)) return false;
        const uint8_t* p = data + 4;
        const uint8_t* const end = data + size - 4;
        if (rd32(p) != kFormat) return false;
        const uint64_t filled = rd64(p + 4);
        const uint32_t version = rd32(p + 12), count = rd32(p + 16);
        p += 20;
        std::unordered_map<uint64_t, Tile> tiles;
        size_t bytes = 0;
        std::vector<uint8_t> scratch(kBytes);
        for (uint32_t i = 0; i < count; ++i) {
            if (size_t(end - p) < 24) return false;
            const uint64_t key = rd64(p), stamp = rd64(p + 8);
            const uint32_t v = rd32(p + 16), n = rd32(p + 20);
            p += 24;
            if (size_t(end - p) < n || n == 0 || stamp > filled || v > version) return false;
            const int32_t x = int32_t(uint32_t(key >> 32)), z = int32_t(uint32_t(key));
            std::memset(scratch.data(), 0, kBytes);
            if (!tile_in_reach(x, z) || !apply(p, n, scratch.data()) || tiles.count(key)) return false;
            Tile t;
            t.chunk.assign(p, p + n), t.filled = stamp, t.version = v, t.touched = i;
            t.highest = *std::max_element(scratch.begin(), scratch.end());
            bytes += size_of(t);
            tiles[key] = std::move(t);
            p += n;
        }
        if (p != end) return false;
        tiles_ = std::move(tiles), bytes_ = bytes, filled_ = filled, version_ = version, clock_ = count, settled_ = ~0ull;
        trim();
        return true;
    }

private:
    static constexpr uint32_t kFormat = 1;
    static uint32_t rd32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
    static uint64_t rd64(const uint8_t* p) { return uint64_t(rd32(p)) | uint64_t(rd32(p + 4)) << 32; }
    static uint32_t crc32(const uint8_t* p, size_t n)
    {
        uint32_t c = 0xffffffffu;
        for (size_t i = 0; i < n; ++i) {
            c ^= p[i];
            for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
        }
        return ~c;
    }
    // The tile's cells now (snow fallen since its stamp taken off), into `cells` (zeroed by the caller).
    void load(const Tile& t, uint8_t* cells) const
    {
        if (t.chunk.empty()) return;
        apply(t.chunk.data(), t.chunk.size(), cells, uint8_t(std::min<uint64_t>(filled_ - t.filled, 255)));
    }
    // `cells` as the tile at the current snow count (an empty chunk: nothing pressed).
    void keep(Tile& t, const uint8_t* cells) const
    {
        std::vector<std::vector<uint8_t>> chunks;
        encode(cells, nullptr, kBytes * 2, chunks);
        t.chunk = chunks.empty() ? std::vector<uint8_t>() : std::move(chunks[0]);
        t.filled = filled_, t.highest = *std::max_element(cells, cells + kBytes);
    }
    // Something in it went up: kept anew, its version `steps` on. (May trim: the reference isn't good after.)
    void store(Tile& t, const uint8_t* cells, uint32_t steps)
    {
        if (t.version) bytes_ -= size_of(t); // (else new: not counted yet)
        keep(t, cells);
        t.version = version_ += steps;
        t.touched = ++clock_;
        bytes_ += size_of(t);
        ++stored_;
        trim();
    }
    static size_t size_of(const Tile& t) { return t.chunk.size() + kTileBytes; }
    // Over the most it may keep: the tiles touched longest ago go, a sixteenth of it at once (not a search for each new tile).
    void trim()
    {
        if (bytes_ <= most_) return;
        std::vector<std::pair<uint64_t, uint64_t>> by_age;
        by_age.reserve(tiles_.size());
        for (const auto& [key, t] : tiles_) by_age.push_back({t.touched, key});
        std::sort(by_age.begin(), by_age.end());
        for (const auto& [touched, key] : by_age) {
            if (bytes_ <= most_ - most_ / 16) break;
            const auto it = tiles_.find(key);
            bytes_ -= size_of(it->second);
            tiles_.erase(it);
        }
    }

    std::unordered_map<uint64_t, Tile> tiles_;
    size_t most_ = kStoreBytes, bytes_ = 0;
    uint64_t filled_ = 0, clock_ = 0, stored_ = 0, settled_ = ~0ull;
    uint32_t version_ = 0;
};

} // namespace xmas::share
