// Christmas Spirit: the snow that blades pushed aside (snow_piles.h), kept by the host and shared between everyone's games as the
// tracks are. No GL, no network, no files: mails in and out; snow_share_net.h puts them into messages.
//
// Every game that sees a blade works out the bank it leaves, and all of them would say it is theirs. So a tile is written by one of
// them at a time: whoever is closest to it of those that changed it lately. The others see their own until the tile is quiet, and
// take the host's then: about the same bank, a clod here and there apart. Steps count whoever left them.
//   heap   (player: a tile it changed, whole or what changed of it; how far away it is)
//   heaped (host: whether that was taken, the tile's version after and before)
//   pile   (host: a tile, whole or what another player changed of it; the version it is a change to)
//   ask    (player: send that tile whole; or: it has nothing any more, send everything again; or: this is what it has, all in
//          one number: where that isn't what the host thinks it has, twice, something got lost, and it is all sent again)
#pragma once
#include "snow_pile_pack.h"
#include "snow_piles.h"
#include "snow_share_store.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

namespace xmas::share {

struct PileMail {
    enum What : uint8_t { heap, heaped, pile, ask };
    What what = heap;
    int32_t x = 0, z = 0;
    uint32_t version = 0;        // heap, heaped: the player's number for it; pile: the tile's; ask: 1: everything, 2: what it has
    uint64_t filled = 0;         // the snow count it is as of (as the tracks'); ask 2: the number
    std::vector<uint8_t> bytes;  // heap: away (half metres), the tile packed; heaped: taken, after, before; pile: before, the tile packed
};
enum class Taken : uint8_t { no = 0, yes = 1, whole_please = 2 };
namespace pile_detail {
inline void put32(std::vector<uint8_t>& out, uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back(uint8_t(v >> (8 * i))); }
inline uint32_t get32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
inline uint64_t get64(const uint8_t* p) { return uint64_t(get32(p)) | uint64_t(get32(p + 4)) << 32; }
} // namespace pile_detail
constexpr double kPileFades = 255;               // steps of snow until nothing is left of a pile (as of a track)
constexpr int kPileTiles = 18;                   // 161 m around a player are told of (they are drawn as far as 138)
// Of all the tiles somebody has around a place, one number (whatever the order).
inline uint64_t having(uint64_t key, uint32_t version)
{
    uint64_t h = key ^ uint64_t(version) * 0x9e3779b97f4a7c15ull;
    h ^= h >> 33, h *= 0xff51afd7ed558ccdull, h ^= h >> 33, h *= 0xc4ceb9fe1a85ec53ull;
    return h ^ h >> 33;
}
inline bool pile_near(uint64_t key, int32_t x, int32_t z) { return std::hypot(double(int32_t(uint32_t(key >> 32))) - x, double(int32_t(uint32_t(key))) - z) <= kPileTiles; }

// What the host keeps, and for the disk: in kParts files, a tile's by where it is, each written when something in it changed.
class PileStore {
public:
    static constexpr uint32_t kFiles = 8;
    static constexpr size_t kFileBytes = 4u << 20; // each (some 7000 tiles: 30 km of plowed lane)
    static constexpr size_t kMostOpen = 64;       // tiles not packed (33 KB each): beyond, the one touched longest ago is
    struct Tile {
        std::unique_ptr<PileCells> cells;        // while something happens to it
        std::vector<uint8_t> packed;             // (empty: `cells` is newer)
        uint64_t filled = 0, touched = 0, ms = 0;
        uint32_t version = 0;
        bool some = false;                       // anything lies there
    };

    uint32_t version(uint64_t key) const { const auto it = tiles_.find(key); return it == tiles_.end() ? 0 : it->second.version; }
    bool some(uint64_t key) const { const auto it = tiles_.find(key); return it != tiles_.end() && it->second.some; }
    size_t open_tiles() const { return open_.size(); }
    size_t count() const { return tiles_.size(); }
    size_t bytes() const { size_t sum = 0; for (size_t b : bytes_) sum += b; return sum; }
    uint32_t newest() const { return version_; }
    // Changes a tile. False: only a part of one that isn't here.
    bool put(uint64_t key, const PileCells& change, uint64_t filled, uint64_t now_ms)
    {
        auto it = tiles_.find(key);
        if (it == tiles_.end() && !change.whole) return false;
        Tile& t = it == tiles_.end() ? tiles_[key] : it->second;
        if (!t.cells) open(t);
        const uint64_t since = std::min<uint64_t>(filled - std::min(t.filled, filled), 255);
        if (since && !change.whole)
            for (uint8_t& h : t.cells->h) h = uint8_t(std::lround(h * (1 - double(since) / kPileFades)));
        put_patch(*t.cells, change);
        t.cells->whole = true;
        account(key, t, false);
        t.packed.clear(), t.filled = filled, t.version = ++version_, t.touched = ++clock_, t.ms = now_ms;
        t.some = !t.cells->empty();
        ++changes_[file_of(key)];
        open_.insert(key), close_some();
        return true;
    }
    // Only the steps of a change (somebody else writes the tile). False: none that aren't there.
    bool step_in(uint64_t key, const PileCells& change, uint64_t now_ms)
    {
        const auto it = tiles_.find(key);
        if (it == tiles_.end() || change.steps.empty()) return false;
        Tile& t = it->second;
        if (!t.cells) open(t);
        const std::vector<PileStep> before = t.cells->steps;
        add_steps(t.cells->steps, change.steps);
        if (t.cells->steps == before) return false;
        account(key, t, false);
        t.packed.clear(), t.version = ++version_, t.touched = ++clock_, t.ms = now_ms;
        ++changes_[file_of(key)];
        open_.insert(key), close_some();
        return true;
    }
    // A tile packed, as of its `filled` (null: none).
    const std::vector<uint8_t>* packed(uint64_t key, uint32_t& version, uint64_t& filled)
    {
        const auto it = tiles_.find(key);
        if (it == tiles_.end()) return nullptr;
        pack(key, it->second);
        version = it->second.version, filled = it->second.filled;
        return &it->second.packed;
    }
    bool get(uint64_t key, PileCells& out, uint64_t* filled = nullptr) const
    {
        const auto it = tiles_.find(key);
        if (it == tiles_.end()) return false;
        if (filled) *filled = it->second.filled;
        if (it->second.cells) return out = *it->second.cells, true;
        return unpack_pile(it->second.packed.data(), it->second.packed.size(), out);
    }
    // Now and then: tiles left alone are kept small again, those snowed under forgotten.
    void tidy(uint64_t filled, uint64_t now_ms)
    {
        int most = 2;
        for (auto o = open_.begin(); o != open_.end() && most;) {
            const auto it = tiles_.find(*o);
            if (it != tiles_.end() && now_ms - it->second.ms < 10000) { ++o; continue; }
            if (it != tiles_.end()) pack(it->first, it->second), it->second.cells.reset(), --most;
            o = open_.erase(o);
        }
        if (filled == settled_) return;
        settled_ = filled;
        for (auto it = tiles_.begin(); it != tiles_.end();) it = filled - std::min(it->second.filled, filled) >= uint64_t(kPileFades) ? drop(it) : std::next(it);
    }
    void clear()
    {
        for (uint32_t f = 0; f < kFiles; ++f) if (bytes_[f] || in_file_[f]) ++changes_[f];
        tiles_.clear(), open_.clear(), bytes_ = {};
    }

    // --- the files ---
    static uint32_t file_of(uint64_t key)
    {
        uint64_t h = uint64_t(uint32_t(int32_t(uint32_t(key >> 32)) >> 6)) << 32 | uint32_t(int32_t(uint32_t(key)) >> 6); // (570 m: a day's plowing is in one or two)
        h ^= h >> 33, h *= 0xff51afd7ed558ccdull, h ^= h >> 33, h *= 0xc4ceb9fe1a85ec53ull, h ^= h >> 33;
        return uint32_t(h % kFiles);
    }
    uint64_t changes(uint32_t file) const { return changes_[file]; }
    struct File {
        uint32_t number = 0, version = 0;
        uint64_t filled = 0;
        struct Kept {
            uint64_t key, filled;
            uint32_t version;
            std::vector<uint8_t> packed;
        };
        std::vector<Kept> tiles;
    };
    // One as it is now; file_bytes() may run on another thread.
    File file(uint32_t number, uint64_t filled)
    {
        File f{number, version_, filled, {}};
        for (auto& [key, t] : tiles_)
            if (t.some && file_of(key) == number) pack(key, t), f.tiles.push_back({key, t.filled, t.version, t.packed});
        return f;
    }
    static std::vector<uint8_t> file_bytes(File f)
    {
        using namespace pile_detail;
        std::sort(f.tiles.begin(), f.tiles.end(), [](const auto& a, const auto& b) { return a.key < b.key; });
        std::vector<uint8_t> out = {'X', 'S', 'N', 'P'};
        auto u64 = [&](uint64_t v) { put32(out, uint32_t(v)), put32(out, uint32_t(v >> 32)); };
        put32(out, kFormat), u64(f.filled), put32(out, f.version), put32(out, uint32_t(f.tiles.size()));
        for (const auto& t : f.tiles) u64(t.key), u64(t.filled), put32(out, t.version), put32(out, uint32_t(t.packed.size())), out.insert(out.end(), t.packed.begin(), t.packed.end());
        put32(out, crc32(out.data(), out.size()));
        return out;
    }
    // What a file holds, to what is here. filled: the snow count it was written at. False: damaged, nothing changed.
    bool add_file(const uint8_t* data, size_t size, uint32_t number, uint64_t& filled)
    {
        using namespace pile_detail;
        if (number >= kFiles || size < 28 || std::memcmp(data, "XSNP", 4) != 0 || crc32(data, size - 4) != get32(data + size - 4) || get32(data + 4) != kFormat) return false;
        const uint64_t at = get64(data + 8);
        const uint32_t version = get32(data + 16), count = get32(data + 20);
        const uint8_t *p = data + 24, *const end = data + size - 4;
        std::vector<std::pair<uint64_t, Tile>> all;
        for (uint32_t i = 0; i < count; ++i) {
            if (size_t(end - p) < 24) return false;
            Tile t;
            const uint64_t key = get64(p);
            t.filled = get64(p + 8), t.version = get32(p + 16), t.some = true;
            const uint32_t n = get32(p + 20);
            p += 24;
            if (size_t(end - p) < n || n < 2 || t.filled > at || t.version > version || !tile_in_reach(int32_t(uint32_t(key >> 32)), int32_t(uint32_t(key)))) return false;
            t.packed.assign(p, p + n), p += n;
            all.push_back({key, std::move(t)});
        }
        if (p != end) return false;
        in_file_[number] = in_file_[number] || count;
        for (auto& [key, t] : all) {
            if (const auto it = tiles_.find(key); it != tiles_.end()) { if (it->second.version >= t.version) continue; drop(it); }
            t.touched = ++clock_;
            Tile& mine = tiles_[key] = std::move(t);
            account(key, mine, true);
        }
        filled = std::max(filled, at), version_ = std::max(version_, version), settled_ = ~0ull;
        return true;
    }

private:
    static constexpr uint32_t kFormat = 1;
    static constexpr size_t kTileBytes = 160;    // a tile besides its packed bytes
    void close_some()
    {
        while (open_.size() > kMostOpen) {
            auto oldest = open_.begin();
            uint64_t when = ~0ull;
            for (auto o = open_.begin(); o != open_.end(); ++o)
                if (const uint64_t touched = tiles_.find(*o)->second.touched; touched < when) when = touched, oldest = o;
            Tile& t = tiles_.find(*oldest)->second;
            pack(*oldest, t), t.cells.reset(), open_.erase(oldest);
        }
    }
    void open(Tile& t)
    {
        t.cells = std::make_unique<PileCells>();
        if (!t.packed.empty() && !unpack_pile(t.packed.data(), t.packed.size(), *t.cells)) *t.cells = PileCells{};
    }
    void pack(uint64_t key, Tile& t)
    {
        if (!t.packed.empty() || !t.cells) return;
        t.packed = pack_pile(*t.cells);
        t.packed.shrink_to_fit();
        account(key, t, true);
    }
    // What is packed counts (what isn't yet: soon).
    void account(uint64_t key, const Tile& t, bool in)
    {
        const uint32_t f = file_of(key);
        if (t.packed.empty()) return;
        in ? bytes_[f] += t.packed.size() + kTileBytes : bytes_[f] -= t.packed.size() + kTileBytes;
        if (in && bytes_[f] > kFileBytes) full_ |= 1u << f;
    }
    std::unordered_map<uint64_t, Tile>::iterator drop(std::unordered_map<uint64_t, Tile>::iterator it)
    {
        account(it->first, it->second, false), ++changes_[file_of(it->first)], open_.erase(it->first);
        return tiles_.erase(it);
    }

public:
    // A file that got too big lets go of what was touched longest ago. (Not from within the others: they hold on to tiles.)
    void trim()
    {
        for (uint32_t f = 0; f < kFiles; ++f) {
            if (!(full_ >> f & 1)) continue;
            std::vector<std::pair<uint64_t, uint64_t>> age;
            for (const auto& [key, t] : tiles_) if (file_of(key) == f) age.push_back({t.touched, key});
            std::sort(age.begin(), age.end());
            for (const auto& [touched, key] : age) {
                if (bytes_[f] <= kFileBytes - kFileBytes / 16) break;
                drop(tiles_.find(key));
            }
        }
        full_ = 0;
    }

private:
    std::unordered_map<uint64_t, Tile> tiles_;
    std::set<uint64_t> open_;                    // those with cells
    std::array<size_t, kFiles> bytes_{};
    std::array<uint64_t, kFiles> changes_{};
    std::array<bool, kFiles> in_file_{};
    uint32_t version_ = 0, full_ = 0;
    uint64_t clock_ = 0, settled_ = ~0ull;
};

// The host's side.
class PileHost {
public:
    static constexpr int kTiles = kPileTiles;
    static constexpr uint64_t kWritesMs = 3000;  // a tile is the last writer's for so long
    static constexpr uint64_t kAgainMs = 30000;  // everything again to someone: at most this often
    static constexpr size_t kMostThere = 16384;
    PileStore store;
    // To a peer. False: no room now.
    using Emit = std::function<bool(uint64_t peer, const PileMail&)>;

    void leave(uint64_t peer) { peers_.erase(peer); }
    bool knows(uint64_t peer) const { return peers_.count(peer) != 0; }
    void clear()
    {
        store.clear(), writers_.clear();
        for (auto& [peer, p] : peers_) p.there.clear(), p.order.clear();
    }
    // Where a player is (a tile).
    void area(uint64_t peer, int32_t x, int32_t z)
    {
        Peer& p = peers_[peer];
        if (p.placed && p.x == x && p.z == z) return;
        p.placed = true, p.x = x, p.z = z;
        look_around(p);
    }
    void ask(uint64_t peer, const PileMail& m, uint64_t now_ms)
    {
        const auto it = peers_.find(peer);
        if (it == peers_.end()) return;
        if (m.version == 1) return it->second.there.clear(), look_around(it->second);
        if (m.version == 2) {
            // (as long as something is on its way the two differ, but not twice by the same)
            Peer& p = it->second;
            uint64_t has = 0;
            for (const auto& [key, t] : p.there) if (t.version && !t.apart && store.some(key) && pile_near(key, m.x, m.z)) has += having(key, t.version);
            const bool lost = has != m.filled && p.said == m.filled && p.thought == has && p.order.empty();
            p.said = m.filled, p.thought = has;
            if (lost && now_ms - p.again_ms > kAgainMs) p.again_ms = now_ms, p.there.clear(), look_around(p);
            return;
        }
        it->second.there.erase(tile_key(m.x, m.z));
        needs(it->second, m.x, m.z);
    }
    // A tile from a player. False: nothing that can be used. cells: how many it names.
    bool take(uint64_t peer, const PileMail& m, uint64_t filled, uint64_t now_ms, const Emit& emit, size_t* cells = nullptr)
    {
        PileCells change;
        if (!tile_in_reach(m.x, m.z) || m.bytes.size() < 3 || !unpack_pile(m.bytes.data() + 1, m.bytes.size() - 1, change)) return false;
        if (cells) *cells = change.whole ? kPileCells / 4 : size_t(std::count(change.has.begin(), change.has.end(), uint8_t(1)));
        const uint64_t key = tile_key(m.x, m.z);
        const int away = m.bytes[0];
        Peer& p = peers_[peer];
        There& there = noted(p, key);
        Writer& w = writers_[key];
        const uint32_t before = store.version(key);
        const bool only_steps = !change.whole && std::find(change.has.begin(), change.has.end(), uint8_t(1)) == change.has.end();
        const bool may = !w.ms || w.peer == peer || now_ms - w.ms > kWritesMs || away * 3 + 8 < w.away * 2;
        PileMail answer{PileMail::heaped, m.x, m.z, m.version, filled, {}};
        auto say = [&](Taken taken) {
            using namespace pile_detail;
            answer.bytes = {uint8_t(taken)}, put32(answer.bytes, store.version(key)), put32(answer.bytes, before);
            emit(peer, answer);
        };
        if (before && (only_steps || !may)) {              // (steps are everyone's)
            const bool same = !there.apart && there.version == before;
            if (store.step_in(key, change, now_ms)) {
                PileCells only;
                only.whole = false, only.steps = change.steps;
                tell(peer, m.x, m.z, before, filled, pack_pile(only), emit);
            }
            if (only_steps && same) there.version = store.version(key);
            else there.apart = true;
            return say(only_steps ? Taken::yes : Taken::no), true;
        }
        // (part of a tile this player has otherwise than it is here: all of it, then)
        if (!change.whole && (!before || there.apart || there.version != before)) return there.apart = true, say(Taken::whole_please), true;
        // All of a tile from someone who hasn't what it was lately (back from the menu, a new connection), and nobody is at work there:
        // what it has may be old. Then what is higher counts, cell by cell, and it gets what comes of it: nobody's snow goes.
        there.old = there.old || (change.whole && before && (there.apart || there.version != before) && (!w.ms || now_ms - w.ms > kWritesMs));
        std::vector<uint8_t> packed{m.bytes.begin() + 1, m.bytes.end()};
        if (there.old && change.whole && before) {
            PileCells here;
            uint64_t at = 0;
            if (store.get(key, here, &at)) {
                const double left = 1 - double(std::min<uint64_t>(filled - std::min(at, filled), 255)) / kPileFades;
                for (size_t i = 0; i < kPileCells; ++i) change.h[i] = std::max(change.h[i], uint8_t(std::lround(here.h[i] * left)));
                add_steps(change.steps, here.steps);
                if (!here.ground.empty()) change.ground = here.ground;
                packed = pack_pile(change);
            }
        }
        store.put(key, change, filled, now_ms);
        w = {peer, away, now_ms};
        there.version = store.version(key), there.apart = there.old;
        tell(peer, m.x, m.z, change.whole ? 0 : before, filled, std::move(packed), emit);
        say(there.old ? Taken::no : Taken::yes);
        store.trim();
        return true;
    }
    // Every tick: what the players still need, nearest first. room: whether a peer can take more now.
    void tick(uint64_t filled, uint64_t now_ms, const Emit& emit, const std::function<bool(uint64_t)>& room)
    {
        if (now_ms - tidied_ms_ >= 250) {
            tidied_ms_ = now_ms;
            store.tidy(filled, now_ms), store.trim();
            std::erase_if(writers_, [&](const auto& w) { return now_ms - w.second.ms > kWritesMs; });
        }
        for (auto& [peer, p] : peers_)
            for (int sends = 6; sends > 0 && !p.order.empty() && room(peer);) {
                const uint64_t key = p.order.begin()->second;
                PileMail m{PileMail::pile, int32_t(uint32_t(key >> 32)), int32_t(uint32_t(key)), 0, 0, {}};
                const std::vector<uint8_t>* packed = store.packed(key, m.version, m.filled);
                const auto t = p.there.find(key);
                if (packed && (t == p.there.end() || (!t->second.apart && t->second.version < m.version))) {
                    pile_detail::put32(m.bytes, 0), m.bytes.insert(m.bytes.end(), packed->begin(), packed->end());
                    if (!emit(peer, m)) break;
                    --sends, noted(p, key).version = m.version;
                }
                p.order.erase(p.order.begin());
            }
    }

private:
    struct There {
        uint32_t version = 0;                    // what it has
        bool apart = false;                      // it has its own there, and asks when it wants the host's
        bool old = false;                        // ... made from something old: see take()
    };
    struct Peer {
        bool placed = false;
        int32_t x = 0, z = 0;
        std::unordered_map<uint64_t, There> there;
        std::set<std::pair<int, uint64_t>> order; // what it needs: how far away, which
        uint64_t said = 0, thought = 0, again_ms = 0; // what it last said it has, and what it should have had then
    };
    struct Writer {
        uint64_t peer = 0;
        int away = 0;
        uint64_t ms = 0;
    };
    static There& noted(Peer& p, uint64_t key)
    {
        if (p.there.size() >= kMostThere && !p.there.count(key)) p.there.clear(); // (it gets what is around it once more)
        return p.there[key];
    }
    static double off(const Peer& p, int32_t x, int32_t z) { return std::hypot(double(x) - p.x, double(z) - p.z); }
    void needs(Peer& p, int32_t x, int32_t z)
    {
        const uint64_t key = tile_key(x, z);
        const uint32_t v = store.version(key);
        const double far_off = off(p, x, z);
        if (!p.placed || !v || far_off > kTiles) return;
        const auto t = p.there.find(key);
        if (t == p.there.end() || (!t->second.apart && t->second.version < v)) p.order.insert({int(far_off * 4), key});
    }
    void look_around(Peer& p)
    {
        p.order.clear();
        for (int32_t z = p.z - kTiles; z <= p.z + kTiles; ++z)
            for (int32_t x = p.x - kTiles; x <= p.x + kTiles; ++x) needs(p, x, z);
    }
    // A change on to the others near: those that have the tile as it was before get just that, the others all of it in their turn.
    void tell(uint64_t from, int32_t x, int32_t z, uint32_t before, uint64_t filled, std::vector<uint8_t> packed, const Emit& emit)
    {
        const uint64_t key = tile_key(x, z);
        PileMail m{PileMail::pile, x, z, store.version(key), filled, {}};
        pile_detail::put32(m.bytes, before), m.bytes.insert(m.bytes.end(), packed.begin(), packed.end());
        for (auto& [peer, p] : peers_) {
            if (peer == from || !p.placed || off(p, x, z) > kTiles) continue;
            const auto t = p.there.find(key);
            if (t != p.there.end() && t->second.apart) continue;
            const bool has_it = !before || (t != p.there.end() && t->second.version == before);
            if (has_it && emit(peer, m)) noted(p, key).version = m.version;
            else needs(p, x, z);
        }
    }
    std::unordered_map<uint64_t, Peer> peers_;
    std::unordered_map<uint64_t, Writer> writers_;
    uint64_t tidied_ms_ = 0;
};

// A game's side: what it has in g_piles, and the host's. (receive() on the network's thread, exchange() with the drawing; the caller
// keeps them apart.)
class PileClient {
public:
    static constexpr double kQuiet = 1.5;         // seconds without a change of our own until the host's counts
    static constexpr uint64_t kAnswerMs = 15000, kAskMs = 10000;
    static constexpr size_t kMostWaiting = 4096, kMostChanges = 12;
    static constexpr uint64_t kHasMs = 10000;     // it says what it has this often
    std::function<bool(PileMail&&)> send;         // to the host; false: no room now
    bool tells_all = false;                       // the host has just begun, with this game: all that is here is told to it, once

    void receive(PileMail&& m)
    {
        if (!tile_in_reach(m.x, m.z) || m.bytes.size() < 4) return;
        const uint64_t key = tile_key(m.x, m.z);
        auto [it, fresh] = inbox_.try_emplace(key);
        if (fresh) turn_.push_back(key);
        if (m.what == PileMail::pile && !pile_detail::get32(m.bytes.data()))
            std::erase_if(it->second, [](const PileMail& o) { return o.what == PileMail::pile; }); // (a whole one: what came before it is of no use)
        it->second.push_back(std::move(m));
        // (a game that doesn't draw for a while: it asks for what it missed)
        if (it->second.size() > kMostChanges || inbox_.size() > kMostWaiting) inbox_.clear(), turn_.clear(), over_ = true;
    }
    size_t waiting() const { return inbox_.size(); }
    // The host's piles are gone (it all melted): the caller clears its own.
    void clear() { inbox_.clear(), turn_.clear(), tiles_.clear(); }
    // This game's are gone (another world): everything again.
    void start_over() { clear(), over_ = true; }

    // Every frame. filled: the snow count `piles` is at. Some tiles in, one out.
    void exchange(Piles& piles, V3 eye, uint64_t filled, uint64_t now_ms)
    {
        if (over_) {
            if (!send({PileMail::ask, 0, 0, 1, filled, {}})) return;
            // (what is here may be old by now: only what was changed here and not told yet is this game's to tell)
            over_ = false, tiles_.clear();
            if (std::exchange(tells_all, false)) piles.tell_all();
        }
        for (int most = 3; most > 0 && !turn_.empty();) {
            const uint64_t key = turn_.front();
            turn_.pop_front();
            const auto it = inbox_.find(key);
            if (it == inbox_.end()) continue;
            for (const PileMail& m : it->second) most -= m.what == PileMail::pile, read(piles, key, m, filled);
            inbox_.erase(it);
        }
        if (now_ms - looked_ms_ >= 200) {
            looked_ms_ = now_ms;
            for (auto& [key, t] : tiles_) {
                if (t.waits && now_ms - t.sent_ms > kAnswerMs) t.waits = false, piles.tell_again(key, true); // (no answer: once more)
                if (!t.apart || t.waits || piles.working(key, kQuiet) || (t.asked_ms && now_ms - t.asked_ms < kAskMs)) continue;
                if (t.asked >= 3) t = {};         // (the host has nothing there any more)
                else if (send({PileMail::ask, Piles::key_x(key), Piles::key_z(key), 0, filled, {}})) t.asked_ms = now_ms, ++t.asked;
            }
            if (tiles_.size() > 16384) std::erase_if(tiles_, [&](const auto& t) { return !piles.has(t.first) && !t.second.waits; });
        }
        if (now_ms - said_ms_ >= kHasMs && inbox_.empty()) {
            said_ms_ = now_ms;
            const int32_t x = int32_t(std::floor(eye.x / Piles::kTileMetres)), z = int32_t(std::floor(eye.z / Piles::kTileMetres));
            uint64_t has = 0;
            for (const auto& [key, t] : tiles_) if (t.version && !t.apart && piles.lies(key) && pile_near(key, x, z)) has += having(key, t.version);
            if (tile_in_reach(x, z)) send({PileMail::ask, x, z, 2, has, {}});
        }
        piles.take_changes(out_, 0.4, 1);
        for (Piles::Patch& p : out_) {
            PileMail m{PileMail::heap, Piles::key_x(p.key), Piles::key_z(p.key), ++number_, filled, {}};
            const double away = std::hypot((m.x + 0.5) * Piles::kTileMetres - eye.x, (m.z + 0.5) * Piles::kTileMetres - eye.z);
            m.bytes = {uint8_t(std::clamp(away * 2, 0.0, 255.0))};
            const std::vector<uint8_t> packed = pack_pile(p.cells);
            m.bytes.insert(m.bytes.end(), packed.begin(), packed.end());
            const uint32_t number = m.version;
            if (!tile_in_reach(m.x, m.z)) continue;
            Tile& t = tiles_[p.key];
            t.whole = p.cells.whole;
            if (send(std::move(m))) t.waits = true, t.number = number, t.sent_ms = now_ms;
            else piles.tell_again(p.key, true, 1.0);
        }
    }

private:
    struct Tile {
        uint32_t version = 0, number = 0;        // the host's version that is here; the last we sent
        bool apart = false, waits = false;       // here it is otherwise than with the host; ours isn't answered yet
        bool whole = false;                      // ... and was all of it
        int asked = 0;
        uint64_t sent_ms = 0, asked_ms = 0;
    };
    void read(Piles& piles, uint64_t key, const PileMail& m, uint64_t filled)
    {
        using namespace pile_detail;
        if (m.what == PileMail::heaped) {
            const auto it = tiles_.find(key);
            if (m.bytes.size() != 9 || it == tiles_.end()) return;
            Tile& t = it->second;
            const uint32_t after = get32(m.bytes.data() + 1), before = get32(m.bytes.data() + 5);
            if (m.version == t.number) t.waits = false;
            switch (Taken(m.bytes[0])) {
            case Taken::yes:
                if (!before || before == t.version || t.whole) t.version = after, t.apart = false;
                else t.apart = true, t.asked = 0, t.asked_ms = 0;
                break;
            case Taken::whole_please:
                piles.tell_again(key, true);
                break;
            default: // (somebody closer writes it: ours until it is quiet)
                piles.tell_again(key, false, 0.6);
                t.apart = true, t.asked = 0, t.asked_ms = 0;
            }
            return;
        }
        if (m.what != PileMail::pile) return;
        const uint32_t before = get32(m.bytes.data());
        Tile& t = tiles_[key];
        if (t.waits || piles.working(key, kQuiet)) { t.apart = true, t.asked = 0, t.asked_ms = 0; return; }
        if (before && (before != t.version || t.apart || !piles.has(key))) { t.apart = true; return; } // (something was missed)
        PileCells cells;
        if (!unpack_pile(m.bytes.data() + 4, m.bytes.size() - 4, cells) || cells.whole != !before) return;
        piles.put(key, cells, double(filled - std::min(m.filled, filled)));
        t = {}, t.version = m.version;
    }

    std::unordered_map<uint64_t, std::vector<PileMail>> inbox_;
    std::deque<uint64_t> turn_;
    std::unordered_map<uint64_t, Tile> tiles_;
    std::vector<Piles::Patch> out_;
    bool over_ = true;                            // (the first time too)
    uint32_t number_ = 0;
    uint64_t looked_ms_ = 0, said_ms_ = 0;
};

} // namespace xmas::share
