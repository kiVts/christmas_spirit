// Christmas Spirit: tracks shared through the server, the host's store. No GL, no network,
// no files: the caller sends what it returns and writes save() where it likes.
//
// Tiles are kept as one chunk each (snow_share.h, against an empty tile), with the `filled` count they were stored at: snow
// that fell since comes off every value when the tile is next used. A tile's version goes up each time something in it goes up;
// players ask for tiles newer than the version they have.
//
// Tiles nobody pressed in for a while are kept packed (snow_share_pack.h, a third of the size). For the disk the tiles are in
// kParts parts, each a file of its own that is only written when something in it changed; a tile stays in its part.
#pragma once
#include "snow_share_pack.h"

#include <cstdint>
#include <array>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <unordered_map>
#include <vector>

namespace xmas::share {

constexpr int32_t kFarthestTile = 120000;         // tiles from the world's origin (1075 km: the game's islands reach past 100 km)
constexpr size_t kStoreBytes = 64u << 20;         // kept tiles at most (the least recently touched go first)
constexpr uint32_t kParts = 32;
constexpr size_t kPartBytes = 4u << 20;           // a part takes new tiles up to this (and lets go of one that grows it over a quarter more)
constexpr size_t kTileBytes = 150;                // what a tile takes besides its chunk (here and in the file)

inline uint64_t tile_key(int32_t x, int32_t z) { return uint64_t(uint32_t(x)) << 32 | uint32_t(z); }
inline bool tile_in_reach(int32_t x, int32_t z) { return x >= -kFarthestTile && x <= kFarthestTile && z >= -kFarthestTile && z <= kFarthestTile; }

inline uint32_t crc32(const uint8_t* p, size_t n)
{
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
            t[i] = c;
        }
        return t;
    }();
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; ++i) c = c >> 8 ^ table[(c ^ p[i]) & 0xff];
    return ~c;
}

class Store {
public:
    explicit Store(size_t most_bytes = kStoreBytes) : most_(most_bytes) {}
    struct Tile {
        std::shared_ptr<const std::vector<uint8_t>> chunk; // the whole tile (none: nothing pressed); never changed, only replaced
        bool packed = false;        // it is packed
        uint8_t part = 0;           // for the disk
        uint64_t filled = 0;        // the snow count its values are at
        uint32_t version = 0;
        uint8_t highest = 0;        // of its values: once that much snow fell on them nothing of the tile is left
        uint64_t touched = 0;       // a running count: what was touched longest ago goes first
    };

    // Told of every tile that goes up: whoever sent that (`from`, set before), its cells before and after, both as of now (none: nobody asks).
    void (*rose)(uint64_t from, int32_t x, int32_t z, const uint8_t* before, const uint8_t* after) = nullptr;
    uint64_t from = 0;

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
        if (rose) rose(from, x, z, before.data(), tile.data());
        store(tile_key(x, z), tile.data(), 1);
        if (went_up) *went_up = true;
        return true;
    }
    // The same with all the cells of a tile (kBytes, at `stamp`; changed: brought to the count now) instead of a chunk; its
    // version goes up by `steps`.
    bool merge(int32_t x, int32_t z, uint8_t* cells, uint64_t stamp, bool* went_up = nullptr, uint32_t steps = 1)
    {
        if (went_up) *went_up = false;
        if (!tile_in_reach(x, z) || stamp > filled_) return false;
        if (const int since = int(std::min<uint64_t>(filled_ - stamp, 255)))
            for (size_t i = 0; i < kBytes; ++i) cells[i] = uint8_t(std::max(int(cells[i]) - since, 0));
        const bool up = raise(x, z, cells, steps);
        if (went_up) *went_up = up;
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
        const std::vector<uint8_t> before = rose ? tile : std::vector<uint8_t>{};
        bool up = false;
        for (size_t i = 0; i < kBytes; ++i) up |= cells[i] > tile[i], tile[i] = std::max(tile[i], cells[i]);
        if (!up) return false;
        if (rose) rose(from, x, z, before.data(), tile.data());
        store(tile_key(x, z), tile.data(), steps);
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
    // The tile as it is kept: its cells at `filled` (kBytes), so the same for as long as its version is.
    bool kept(int32_t x, int32_t z, uint8_t* cells, uint32_t& version, uint64_t& filled) const
    {
        const auto it = tiles_.find(tile_key(x, z));
        if (it == tiles_.end()) return false;
        std::memset(cells, 0, kBytes);
        cells_of(it->second, cells, 0);
        version = it->second.version, filled = it->second.filled;
        return true;
    }
    // The tile packed, at `filled`, where it is kept so (else null).
    const std::vector<uint8_t>* kept_packed(int32_t x, int32_t z, uint32_t& version, uint64_t& filled) const
    {
        const auto it = tiles_.find(tile_key(x, z));
        if (it == tiles_.end() || !it->second.packed || !it->second.chunk) return nullptr;
        version = it->second.version, filled = it->second.filled;
        return it->second.chunk.get();
    }
    // Every tick: packs at most `most` tiles that nothing went up in for kColdMs (each about 0.6 ms). Returns how many.
    static constexpr uint64_t kColdMs = 60000;
    int pack_cold(uint64_t now_ms, int most = 1)
    {
        now_ms_ = now_ms;
        int done = 0;
        while (done < most && !hot_.empty() && now_ms - hot_.front().ms >= kColdMs) {
            const Hot h = hot_.front();
            hot_.pop_front();
            const auto it = tiles_.find(h.key);
            if (it == tiles_.end() || it->second.packed || it->second.version != h.version || !it->second.chunk) continue;
            Tile& t = it->second;
            std::vector<uint8_t> cells(kBytes, 0);
            cells_of(t, cells.data(), 0);
            auto small_one = std::make_shared<std::vector<uint8_t>>(pack(cells.data(), nullptr));
            ++done;
            if (small_one->empty() || small_one->size() >= t.chunk->size()) continue;
            small_one->shrink_to_fit();
            count(t, false);
            t.chunk = std::move(small_one), t.packed = true; // (the same cells: the file need not be written for it)
            count(t, true);
        }
        return done;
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
            count(it->second, false); // (in the file it is snowed full as well)
            it = tiles_.erase(it), ++gone;
        }
        return gone;
    }
    void clear()
    {
        for (uint32_t p = 0; p < kParts; ++p) if (parts_[p].bytes || parts_[p].in_file) ++parts_[p].changes, parts_[p].bytes = 0;
        tiles_.clear(), hot_.clear(), bytes_ = 0;
    }
    // Another host's tracks from here on: its snow count starts anew too. (Versions go on: none comes twice.)
    void restart() { clear(), filled_ = 0, settled_ = ~0ull; }
    size_t count() const { return tiles_.size(); }
    template <class F>
    void each(F&& f) const { for (const auto& [key, t] : tiles_) f(int32_t(uint32_t(key >> 32)), int32_t(uint32_t(key)), t.version); } // (x, z, version)
    size_t bytes() const { return bytes_; }
    uint32_t trims() const { return trims_; } // how often tiles went for lack of room
    uint32_t newest() const { return version_; }
    uint64_t stored() const { return stored_; } // how often a tile was worked out and kept anew (what costs time here)

    // The store as bytes (to keep on disk) and back. load_from: false and the store untouched when damaged.
    std::vector<uint8_t> save() const
    {
        std::vector<Part> all = parts(~0u);
        for (uint32_t p = 1; p < kParts; ++p) all[0].tiles.insert(all[0].tiles.end(), all[p].tiles.begin(), all[p].tiles.end());
        return bytes_of(all[0]);
    }
    // The parts asked for (a bit for each) as they are now, one after another; quick, and bytes_of() may run on another thread.
    struct Part {
        uint32_t number = 0, version = 0;
        uint64_t filled = 0;
        std::vector<std::pair<uint64_t, Tile>> tiles;
    };
    std::vector<Part> parts(uint32_t which) const
    {
        std::vector<Part> out;
        std::array<int, kParts> at;
        for (uint32_t p = 0; p < kParts; ++p) {
            at[p] = which >> p & 1 ? int(out.size()) : -1;
            if (at[p] >= 0) out.push_back({p, version_, filled_, {}});
        }
        for (const auto& [key, t] : tiles_) if (at[t.part] >= 0) out[size_t(at[t.part])].tiles.push_back({key, t});
        return out;
    }
    // Goes up when a part has to be written again.
    uint64_t changes(uint32_t part) const { return parts_[part].changes; }
    size_t part_bytes(uint32_t part) const { return parts_[part].bytes; }
    static std::vector<uint8_t> bytes_of(const Part& part)
    {
        std::vector<uint8_t> out;
        auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back(uint8_t(v >> (8 * i))); };
        auto u64 = [&](uint64_t v) { for (int i = 0; i < 8; ++i) out.push_back(uint8_t(v >> (8 * i))); };
        out.insert(out.end(), {'X', 'S', 'N', 'T'});
        std::map<uint64_t, const Tile*> order; // (the same store gives the same bytes)
        size_t size = 28;
        bool any_packed = false;
        for (const auto& [key, t] : part.tiles) order[key] = &t, size += 28 + (t.chunk ? t.chunk->size() : 0), any_packed |= t.packed;
        out.reserve(size);
        // (without packed tiles: as before 0.3.2, which can read it)
        u32(any_packed ? kFormatPacked : kFormat), u64(part.filled), u32(part.version), u32(uint32_t(order.size()));
        for (const auto& [key, t] : order) {
            static const std::vector<uint8_t> none;
            const std::vector<uint8_t>& chunk = t->chunk ? *t->chunk : none;
            u64(key), u64(t->filled), u32(t->version), u32(uint32_t(chunk.size()));
            if (any_packed) u32(uint32_t(t->packed) | uint32_t(t->highest) << 8);
            out.insert(out.end(), chunk.begin(), chunk.end());
        }
        u32(crc32(out.data(), out.size()));
        return out;
    }
    bool load_from(const uint8_t* data, size_t size)
    {
        Store fresh(most_);
        if (!fresh.add_from(data, size, 0)) return false;
        fresh.rose = rose, fresh.from = from;
        *this = std::move(fresh);
        return true;
    }
    // What a part's file holds, to what is here (a tile in two of them: the newer counts). A file from before there were parts
    // is part 0; what doesn't fit there goes on to others, which are then to be written. False: damaged, nothing changed.
    bool add_from(const uint8_t* data, size_t size, uint32_t part)
    {
        if (part >= kParts) return false;
        if (size < 28 || std::memcmp(data, "XSNT", 4) != 0) return false;
        if (crc32(data, size - 4) != rd32(data + size - 4)) return false;
        const uint8_t* p = data + 4;
        const uint8_t* const end = data + size - 4;
        const uint32_t format = rd32(p);
        if (format != kFormat && format != kFormatPacked) return false;
        const uint64_t filled = rd64(p + 4);
        const uint32_t version = rd32(p + 12), count = rd32(p + 16);
        p += 20;
        std::unordered_map<uint64_t, Tile> tiles;
        std::vector<uint64_t> order;
        std::vector<uint8_t> scratch(kBytes);
        const size_t head = format == kFormatPacked ? 28 : 24;
        for (uint32_t i = 0; i < count; ++i) {
            if (size_t(end - p) < head) return false;
            const uint64_t key = rd64(p), stamp = rd64(p + 8);
            const uint32_t v = rd32(p + 16), n = rd32(p + 20);
            const uint32_t how = head == 28 ? rd32(p + 24) : 0;
            p += head;
            if (size_t(end - p) < n || n == 0 || stamp > filled || v > version || how > 0xffff || (how & 0xff) > 1) return false;
            const int32_t x = int32_t(uint32_t(key >> 32)), z = int32_t(uint32_t(key));
            if (!tile_in_reach(x, z) || tiles.count(key)) return false;
            Tile t;
            t.packed = how & 1, t.highest = uint8_t(how >> 8);
            if (!t.packed) { // (a packed one isn't worked out here, that takes seconds for a big store: the file's checksum was right)
                std::memset(scratch.data(), 0, kBytes);
                if (!apply(p, n, scratch.data())) return false;
                t.highest = *std::max_element(scratch.begin(), scratch.end());
            }
            t.chunk = std::make_shared<std::vector<uint8_t>>(p, p + n), t.filled = stamp, t.version = v, t.part = uint8_t(part);
            order.push_back(key), tiles[key] = std::move(t);
            p += n;
        }
        if (p != end) return false;
        parts_[part].in_file = parts_[part].in_file || count;
        for (uint64_t key : order) {
            Tile& t = tiles[key];
            const auto here = tiles_.find(key);
            if (here != tiles_.end()) {
                if (here->second.version >= t.version) continue;
                this->count(here->second, false);
                tiles_.erase(here);
            }
            t.touched = ++clock_;
            if (parts_[t.part].bytes + size_of(t) > kPartBytes + kPartBytes / 4) ++parts_[t.part].changes, t.part = uint8_t(open_part(size_of(t))), ++parts_[t.part].changes;
            this->count(t, true);
            if (!t.packed) hot_.push_back({key, t.version, 0});
            tiles_[key] = std::move(t);
        }
        filled_ = std::max(filled_, filled), version_ = std::max(version_, version), settled_ = ~0ull;
        trim();
        return true;
    }

private:
    static constexpr uint32_t kFormat = 1, kFormatPacked = 2;
    static uint32_t rd32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
    static uint64_t rd64(const uint8_t* p) { return uint64_t(rd32(p)) | uint64_t(rd32(p + 4)) << 32; }
    // The tile's cells now (snow fallen since its stamp taken off), into `cells` (zeroed by the caller).
    void load(const Tile& t, uint8_t* cells) const
    {
        cells_of(t, cells, uint8_t(std::min<uint64_t>(filled_ - t.filled, 255)));
    }
    static void cells_of(const Tile& t, uint8_t* cells, uint8_t since)
    {
        if (!t.chunk || t.chunk->empty()) return;
        if (!t.packed) return void(apply(t.chunk->data(), t.chunk->size(), cells, since));
        if (!unpack(t.chunk->data(), t.chunk->size(), cells)) return void(std::memset(cells, 0, kBytes)); // (never: it was packed here)
        if (since)
            for (size_t i = 0; i < kBytes; ++i) cells[i] = cells[i] > since ? uint8_t(cells[i] - since) : 0;
    }
    // In or out of what is counted.
    void count(const Tile& t, bool in)
    {
        const size_t n = size_of(t);
        in ? bytes_ += n : bytes_ -= n;
        in ? parts_[t.part].bytes += n : parts_[t.part].bytes -= n;
    }
    // The part new tiles go to: the same one until it is full, so what is pressed about the same time is written together.
    uint32_t open_part(size_t room)
    {
        if (parts_[open_].bytes + room <= kPartBytes) return open_;
        for (uint32_t p = 0; p < kParts; ++p) if (parts_[p].bytes < parts_[open_].bytes) open_ = p;
        return open_;
    }
    // `cells` as the tile at the current snow count (an empty chunk: nothing pressed).
    void keep(Tile& t, const uint8_t* cells) const
    {
        std::vector<std::vector<uint8_t>> chunks;
        encode(cells, nullptr, kBytes * 2, chunks);
        t.chunk = chunks.empty() ? nullptr : std::make_shared<std::vector<uint8_t>>(std::move(chunks[0]));
        t.packed = false;
        t.filled = filled_, t.highest = *std::max_element(cells, cells + kBytes);
    }
    // Something in it went up: kept anew, its version `steps` on. (May trim.)
    void store(uint64_t key, const uint8_t* cells, uint32_t steps)
    {
        Tile& t = tiles_[key];
        const bool known = t.version != 0; // (else new: not counted yet)
        if (known) count(t, false);
        keep(t, cells);
        if (!known) t.part = uint8_t(open_part(size_of(t)));
        else if (parts_[t.part].bytes + size_of(t) > kPartBytes + kPartBytes / 4) ++parts_[t.part].changes, t.part = uint8_t(open_part(size_of(t)));
        ++parts_[t.part].changes;
        t.version = version_ += steps;
        t.touched = ++clock_;
        count(t, true);
        hot_.push_back({key, t.version, now_ms_});
        ++stored_;
        trim();
    }
    static size_t size_of(const Tile& t) { return (t.chunk ? t.chunk->size() : 0) + kTileBytes; }
    // Over the most it may keep: the tiles touched longest ago go, a sixteenth of it at once (not a search for each new tile).
    void trim()
    {
        if (bytes_ <= most_) return;
        ++trims_;
        std::vector<std::pair<uint64_t, uint64_t>> by_age;
        by_age.reserve(tiles_.size());
        for (const auto& [key, t] : tiles_) by_age.push_back({t.touched, key});
        std::sort(by_age.begin(), by_age.end());
        for (const auto& [touched, key] : by_age) {
            if (bytes_ <= most_ - most_ / 16) break;
            const auto it = tiles_.find(key);
            count(it->second, false), ++parts_[it->second.part].changes;
            tiles_.erase(it);
        }
    }

    struct Hot { // something went up in it at `ms`: packed when nothing did since
        uint64_t key;
        uint32_t version;
        uint64_t ms;
    };
    struct PartState {
        size_t bytes = 0;
        uint64_t changes = 0;
        bool in_file = false; // it had tiles in its file at the start
    };
    std::unordered_map<uint64_t, Tile> tiles_;
    std::deque<Hot> hot_;
    std::array<PartState, kParts> parts_{};
    uint32_t open_ = 0;
    uint64_t now_ms_ = 0;
    size_t most_ = kStoreBytes, bytes_ = 0;
    uint64_t filled_ = 0, clock_ = 0, stored_ = 0, settled_ = ~0ull;
    uint32_t version_ = 0, trims_ = 0;
};

} // namespace xmas::share
