// Christmas Spirit: tracks shared through the server, the messages and both sides' rules.
// No GL, no SDK: the caller hands in messages as bytes, with a peer number it keeps per connection, and sends what `send` gets.
//
// Every message: a 32-byte header, then at most kPayload bytes.
//   0 'X' 'S'   1 wire version   3 kind   4 session   8 tile x   12 tile z   16 tile version   20 snow count (filled)   28 spare
// Kinds: hello (player: "I'm here", with the snow it has, if any), snow (host: session, snow count, the snow), put (player:
// cells it pressed), want (player: tiles near it and the versions it has; the host sends it what is newer, and for a minute
// what changes there), tile (host: part of a whole tile; spare: chunk number << 16 | chunks), cells (host: another player's
// put, to the players that asked for its tile lately; spare: the tile's version before it, so a player that missed one
// notices and asks again), stamp (host: the version a player's own put made, spare: the one before it; no payload: the
// player has its own cells, so they never come back to it whole).
// Anything that doesn't fit these rules is dropped and counted, never used.
//
// Since 0.3.2, between two sides that both say so (kPacks in the spare of hello and of snow; older ones ignore it):
// Tracks travel packed (snow_share_pack.h), in as many parts as it takes (spare: part number << 16 | parts; one thing's
// parts follow each other). The player only says where it is, and the host works out what it needs from what it got so far:
// every tile out to kFarTiles in its far form (all that is seen of it there, a hundredth of the bytes), nearest first, and
// the ones near in full.
//   area (player: the tile it is in; version: how often it had to let go of tiles; spare: 1 << 16 | far tiles, near tiles),
//   press (player: as put), whole (host: a tile), more (host: another player's press; the first four bytes: the tile's
//   version before it), wide (host: a tile's far form), got (player: tiles, versions, that came whole; spare 1: far forms).
// ... and between two that say kPiles: piled snow (snow_share_piles.h), heap, heaped, pile and ask.
// Since 0.3.5, to a host that asks (kWho in the spare of snow: one of its scripts wants to know who plows): who (player: the
// blades it sees at work, a few times a second, 16 bytes each: the vehicle's number, which of its bodies (2 bytes), 2 spare, and the
// blade's two ends on that body, from the middle of its box and along its sides, in centimetres).
#pragma once
#include "snow_share_pack.h"
#include "snow_share_piles.h"
#include "snow_share_store.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace xmas::share {

constexpr uint8_t kWire = 1;
constexpr uint64_t kSettleMs = 60000; // tiles snowed full are looked for this often, on both sides
constexpr size_t kHeader = 32, kPayload = 864; // within the SDK's 896-byte messages
enum class Kind : uint8_t { hello = 1, snow = 2, put = 3, want = 4, tile = 5, cells = 6, stamp = 7,
                            area = 8, press = 9, whole = 10, more = 11, wide = 12, got = 13,
                            heap = 14, heaped = 15, pile = 16, ask = 17, who = 18 };
constexpr uint32_t kPacks = 1, kPiles = 2; // (see above)
constexpr uint32_t kManyFar = 4;           // a player that has room for every far form in reach (others: kMostDistant at a time)
constexpr uint32_t kWho = 8;               // a host that wants to know whose blades are at work
constexpr size_t kMostWho = 40;            // blades in one of those messages
struct BladeSeen {
    uint32_t vehicle = 0;
    uint16_t body = 0, spare = 0;
    int16_t au = 0, av = 0, bu = 0, bv = 0;
};
static_assert(sizeof(BladeSeen) == 16);
constexpr int kFarTiles = 34, kNearTiles = 8; // 305 m (the wide map reaches 229 to each side), 72 m (the sharp one 36)
constexpr double kSoonTiles = 5; // 45 m: full ones are seen there, or will be in a moment
constexpr int kSeenTiles = 24; // 215 m to each side: as far as the wide map is drawn (206 m; a square, to its corners 291)
// ... and farther, for the distant tracks: 914 m, at most so many tiles (the nearest). Looked for when the player has gone some way.
constexpr int kDistantTiles = 102, kDistantMoves = 6;
constexpr size_t kMostDistant = 4096;
constexpr uint32_t kMostParts = 192;           // a tile of nothing but noise

struct Header {
    Kind kind = Kind::hello;
    uint32_t session = 0;
    int32_t x = 0, z = 0;
    uint32_t version = 0;
    uint64_t filled = 0;
    uint32_t spare = 0;
};

inline std::vector<uint8_t> message(const Header& h, const uint8_t* payload = nullptr, size_t size = 0)
{
    std::vector<uint8_t> m(kHeader + size, 0);
    auto u32 = [&](size_t at, uint32_t v) { for (int i = 0; i < 4; ++i) m[at + i] = uint8_t(v >> (8 * i)); };
    m[0] = 'X', m[1] = 'S', m[2] = kWire, m[3] = uint8_t(h.kind);
    u32(4, h.session), u32(8, uint32_t(h.x)), u32(12, uint32_t(h.z)), u32(16, h.version);
    u32(20, uint32_t(h.filled)), u32(24, uint32_t(h.filled >> 32)), u32(28, h.spare);
    if (size) std::memcpy(m.data() + kHeader, payload, size);
    return m;
}
// False: not one of ours (another wire version, unknown kind, too long).
inline bool read(const uint8_t* m, size_t size, Header& h)
{
    if (size < kHeader || size > kHeader + kPayload || m[0] != 'X' || m[1] != 'S' || m[2] != kWire) return false;
    if (m[3] < uint8_t(Kind::hello) || m[3] > uint8_t(Kind::who)) return false;
    auto u32 = [&](size_t at) { return uint32_t(m[at]) | uint32_t(m[at + 1]) << 8 | uint32_t(m[at + 2]) << 16 | uint32_t(m[at + 3]) << 24; };
    h.kind = Kind(m[3]), h.session = u32(4), h.x = int32_t(u32(8)), h.z = int32_t(u32(12)), h.version = u32(16);
    h.filled = uint64_t(u32(20)) | uint64_t(u32(24)) << 32, h.spare = u32(28);
    return true;
}

// The snow: a player's in its hello, the host's in every snow message. lying: how long it has been snowing, in terms of what
// covers everything (Settled::level), 0..1; cover: how hard it snows, 0..1; thaws: how often all of it melted (the host's
// count: each time, every player's tracks go); melt_minutes: how long all of it takes to melt (the host's setting).
struct SnowState {
    float lying = 0, cover = 0;
    uint32_t thaws = 0;
    float melt_minutes = 15;
};
constexpr float kBareSnow = 0.03f; // lying: less can't be seen (Settled::kBare)
constexpr float kFalls = 0.02f;    // cover: less isn't snowfall (Settled::step)
// What is left of the snow after so long without snowfall.
inline float melted(float lying, double seconds, double minutes)
{
    return float(std::max(double(lying) - std::max(seconds, 0.0) / (60 * std::max(minutes, 0.1)), 0.0));
}
constexpr size_t kSnowBytes = 16;
inline void put_snow(std::vector<uint8_t>& out, const SnowState& s)
{
    out.resize(kSnowBytes);
    std::memcpy(out.data(), &s.lying, 4), std::memcpy(out.data() + 4, &s.cover, 4), std::memcpy(out.data() + 8, &s.thaws, 4);
    std::memcpy(out.data() + 12, &s.melt_minutes, 4);
}
inline bool get_snow(const uint8_t* p, size_t n, SnowState& s)
{
    if (n != kSnowBytes) return false;
    std::memcpy(&s.lying, p, 4), std::memcpy(&s.cover, p + 4, 4), std::memcpy(&s.thaws, p + 8, 4);
    std::memcpy(&s.melt_minutes, p + 12, 4);
    return s.lying >= 0 && s.lying <= 1 && s.cover >= 0 && s.cover <= 1 && s.melt_minutes >= 0 && s.melt_minutes <= 1440; // (NaN fails too)
}

// What the host keeps of the weather. A dedicated server has none of its own: its players say what they have, and the most
// of it counts (a player hosting counts itself too). While none of them has snowfall it melts here as it does with them, so
// the host knows how much lies also when they only just joined, or after a restart. The tracks fill in as it snows (as each
// player's own did alone), and when the last of the snow is gone, so are the tracks.
class HostSnow {
public:
    // dt: seconds since the last step; told: anyone said lately; most: the most anyone has; minutes: what fills a track in at
    // the heaviest snowfall (the track_minutes setting; 0: never); melt_minutes: that setting. Returns steps of 1/255 to fill
    // the tracks in by.
    uint64_t step(double dt, bool told, const SnowState& most, double minutes, double melt_minutes = 5)
    {
        state_.melt_minutes = float(melt_minutes);
        if (!told || !(dt >= 0)) return 0; // (nobody there to see: everything stays as it is)
        state_.cover = most.cover;
        if (most.cover <= kFalls) state_.lying = melted(state_.lying, dt, melt_minutes);
        state_.lying = std::max(state_.lying, most.lying);
        if (state_.lying > kBareSnow) had_ = true;
        else if (had_) had_ = false, ++state_.thaws;
        if (minutes > 0) due_ += dt * double(most.cover) / (minutes * 60) * 255;
        const double steps = std::floor(due_);
        due_ -= steps;
        return uint64_t(steps);
    }
    // After a restart: as much lies as before.
    void lies(float lying) { state_.lying = lying, had_ = lying > kBareSnow; }
    const SnowState& state() const { return state_; }

private:
    SnowState state_;
    bool had_ = false;
    double due_ = 0;
};

struct Counts {
    uint64_t in = 0, out = 0, bytes_in = 0, bytes_out = 0, dropped = 0, refused = 0, queued_away = 0;
    uint64_t tiles = 0; // whole tiles sent (host)
    uint64_t wides = 0, again = 0; // far forms sent; tiles sent again as nobody said they came (host)
    uint64_t looks = 0; // times the whole store was looked through for somebody (host)
    uint64_t limited = 0; // more than a player may send (host): not looked at
};

using Send = std::function<bool(uint64_t peer, const std::vector<uint8_t>& message)>;

// What a player sends and what a host takes from one. Small messages are work too: each counts as kLeastCost bytes at least,
// on both sides alike. A player's game keeps to kPlayerRate; the host takes twice that, and what piled up while the network or
// the server stood still (kTakenBurst: 16 s of all a player can send). So a player never gets there, whatever it does, and one
// that sends without end costs the host no more than two that plow.
constexpr size_t kLeastCost = 128;
constexpr size_t kPlayerRate = 32 * 1024, kTakenRate = 2 * kPlayerRate, kTakenBurst = 16 * kPlayerRate;
constexpr uint32_t kMostChunks = 256; // messages a whole tile takes at most (every cell pressed: 154)

// Packed tracks: few bytes can name many cells, and those are the work, so a press costs that too, on both sides alike.
constexpr size_t kPackRate = 96 * 1024;  // from a player
constexpr size_t kPackOut = 192 * 1024;  // to a player
constexpr size_t work_of(size_t cells) { return 512 + cells / 8; }
constexpr size_t kPileWork = 4096, kLookWork = 4096; // a tile of piled snow; looking through all there is around a player

class Budget {
public:
    void rate(size_t bytes_a_second) { rate_ = double(bytes_a_second), burst_ = 8 * rate_; }
    // False: too much from this one.
    bool take(size_t size, uint64_t now_ms)
    {
        if (now_ms > last_ms_) left_ = std::min(burst_, left_ + double(now_ms - last_ms_) * rate_ / 1000.0), last_ms_ = now_ms;
        const double cost = double(std::max(size, kLeastCost));
        if (left_ < cost) return false;
        left_ -= cost;
        return true;
    }
    // Work whose cost is only known once it is done: begun while anything is left, and all of it owed. (Who owes gets nothing done
    // until it is made up for.)
    bool begin(uint64_t now_ms) { return take(0, now_ms); }
    void owe(size_t cost) { left_ = std::max(left_ - double(cost), -burst_); }

private:
    double rate_ = double(kTakenRate), burst_ = double(kTakenBurst);
    double left_ = double(kTakenBurst);
    uint64_t last_ms_ = 0;
};

// Keeps a table to `most`: over it, the entries with the lowest `when` go until three quarters are left.
template <class Map, class When>
void keep_newest(Map& m, size_t most, When&& when)
{
    if (m.size() <= most) return;
    const size_t stay = most * 3 / 4;
    std::vector<uint64_t> all;
    all.reserve(m.size());
    for (const auto& e : m) all.push_back(when(e.second));
    const auto cut = all.begin() + ptrdiff_t(all.size() - stay - 1);
    std::nth_element(all.begin(), cut, all.end());
    for (auto it = m.begin(); it != m.end() && m.size() > stay;) it = when(it->second) <= *cut ? m.erase(it) : std::next(it);
}

// What goes out to one peer, paced: at most `rate` bytes a second (a message counts as `least` at least), at most kQueueBytes
// waiting (the rest is dropped: a player asks for what it misses again).
class Pacer {
public:
    static constexpr size_t kQueueBytes = 4u << 20;
    explicit Pacer(size_t rate = 64 * 1024, size_t least = 0) : rate_(rate), least_(least) {}
    void rate(size_t bytes_a_second) { rate_ = bytes_a_second; }
    bool room(size_t bytes) const { return queued_ + bytes <= kQueueBytes; }
    // `work`: what it costs besides its bytes. news: something just pressed (else what was there).
    bool push(std::vector<uint8_t> m, size_t work = 0, bool news = false)
    {
        if (!room(m.size())) return false;
        queued_ += m.size();
        if (news) news_ += m.size();
        q_.push_back({std::move(m), work, news});
        return true;
    }
    template <class F>
    void run(uint64_t now_ms, F&& send)
    {
        if (last_ms_) allowance_ = std::min<double>(double(rate_) / 4, allowance_ + double(now_ms - last_ms_) * double(rate_) / 1000.0);
        else allowance_ = double(rate_) / 10;
        last_ms_ = now_ms;
        while (!q_.empty()) {
            const std::vector<uint8_t>& m = q_.front().m;
            const double cost = double(std::max(m.size(), least_) + q_.front().work);
            if (allowance_ < cost || !send(m)) break; // (the transport is full: later)
            allowance_ -= cost;
            queued_ -= m.size();
            if (q_.front().news) news_ -= m.size();
            q_.pop_front();
        }
    }
    size_t queued() const { return queued_; }
    size_t news() const { return news_; }              // ... of it
    void clear() { q_.clear(), queued_ = news_ = 0; }

private:
    struct Waiting {
        std::vector<uint8_t> m;
        size_t work;
        bool news;
    };
    size_t rate_, least_, queued_ = 0, news_ = 0;
    double allowance_ = 0;
    uint64_t last_ms_ = 0;
    std::deque<Waiting> q_;
};

// Something packed on its way in parts: h as for all of it, `work` counted with the first. False: no room (nothing queued).
inline bool push_parts(Pacer& out, Header h, const std::vector<uint8_t>& packed, size_t work = 0, bool news = false)
{
    const size_t parts = (packed.size() + kPayload - 1) / kPayload;
    if (!parts || parts > kMostParts || !out.room(packed.size() + parts * kHeader)) return false;
    for (size_t i = 0; i < parts; ++i) {
        h.spare = uint32_t(i) << 16 | uint32_t(parts);
        const size_t at = i * kPayload;
        out.push(message(h, packed.data() + at, std::min(packed.size() - at, kPayload)), i ? 0 : work, news);
    }
    return true;
}
// ... and put together again. Parts of one thing follow each other (Steam keeps the order); where one is missing the thing is
// dropped, and comes again when nobody says it arrived.
class Joining {
public:
    // True: `all` is complete. ok: false where the part itself is no good.
    bool take(const Header& h, const uint8_t* payload, size_t n, bool& ok)
    {
        const uint32_t part = h.spare >> 16, parts = h.spare & 0xffff;
        ok = n && part < parts && parts <= kMostParts && (n == kPayload || part + 1 == parts);
        if (!ok) return false;
        if (!part) at_ = h, next_ = 0, all.clear();
        if (part != next_ || h.kind != at_.kind || h.x != at_.x || h.z != at_.z || h.version != at_.version || h.filled != at_.filled ||
            parts != (at_.spare & 0xffff)) {
            next_ = ~0u;
            return false;
        }
        all.insert(all.end(), payload, payload + n);
        return ++next_ == parts ? (next_ = ~0u, true) : false;
    }
    std::vector<uint8_t> all;

private:
    Header at_;
    uint32_t next_ = ~0u;
};

// Piled snow as messages (parts) and back.
constexpr Kind kPileKinds[4] = {Kind::heap, Kind::heaped, Kind::pile, Kind::ask}; // (as PileMail::What)
inline bool push_piles(Pacer& out, uint32_t session, const PileMail& m, size_t work = 0)
{
    Header h;
    h.kind = kPileKinds[m.what], h.session = session, h.x = m.x, h.z = m.z, h.version = m.version, h.filled = m.filled;
    return m.bytes.empty() ? out.push(message(h)) : push_parts(out, h, m.bytes, work);
}
inline PileMail pile_mail(const Header& h, std::vector<uint8_t> bytes)
{
    return {PileMail::What(std::find(std::begin(kPileKinds), std::end(kPileKinds), h.kind) - std::begin(kPileKinds)), h.x, h.z, h.version, h.filled, std::move(bytes)};
}
constexpr uint64_t kOwnPiles = 0;                // the peer number of the hosting game itself, for its piles

// --- the host (a dedicated server, or a player hosting) ---------------------------------------------------------------
class Host {
public:
    static constexpr size_t kMostWant = 72; // (tile x, z, version) entries in one want
    Host(uint32_t session, Send send, size_t most_bytes = kStoreBytes) : session_(session), send_(std::move(send)), store_(most_bytes) {}
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;

    bool offers = true, piles_too = true; // tracks packed, piles (off: as before 0.3.2, for the tests)
    std::function<bool(uint64_t)> room;   // whether this player takes another message now (none: always): not, and only this one waits
    Store& store() { return store_; }
    PileStore& piles() { return piles_.store; }
    void (*on_who)(const BladeSeen& blade) = nullptr; // told of every blade somebody sees at work (none: nobody asks)
    PileClient* own_piles = nullptr; // the hosting game's own side (none on a dedicated server)
    // ... and what that says, and where the game is.
    bool from_own(const PileMail& m)
    {
        if (m.what == PileMail::ask) piles_.ask(kOwnPiles, m, now_ms_);
        else piles_.take(kOwnPiles, m, store_.filled(), now_ms_, emit_);
        return true;
    }
    void own_is_at(int32_t x, int32_t z) { piles_.area(kOwnPiles, x, z); }
    uint32_t session() const { return session_; }
    const Counts& counts() const { return counts_; }
    size_t peers() const { return peers_.size(); }

    // The snow to tell the players (HostSnow::state()). A new count of thaws: the tracks are gone, for everyone at once.
    void set_snow(const SnowState& s, uint64_t now_ms)
    {
        const bool thawed = s.thaws != snow_.thaws;
        snow_ = s;
        if (!thawed) return;
        store_.clear();
        store_.set_filled(store_.filled() + 1), thawed_at_ = store_.filled(); // (what is still on its way was pressed into the snow that is gone)
        packed_.clear(), packed_bytes_ = 0;
        piles_.clear();
        if (own_piles) own_piles->clear();
        for (auto& [peer, p] : peers_) p.there.clear(), p.order.clear(), p.distant.clear(), p.later.clear(), p.distant_later.clear(), p.more_far = false, send_snow(peer, p);
        snow_ms_ = now_ms;
    }
    // The most snow the players told of in the last kToldMs, less what melted since (false: none did).
    bool told(uint64_t now_ms, SnowState& most) const
    {
        bool any = false;
        most = {};
        for (const auto& [peer, p] : peers_)
            if (p.told_ms && now_ms - p.told_ms <= kToldMs)
                any = true, most.cover = std::max(most.cover, p.told.cover),
                most.lying = std::max(most.lying, p.told.cover > kFalls ? p.told.lying : melted(p.told.lying, double(now_ms - p.told_ms) / 1000, snow_.melt_minutes));
        return any;
    }

    // A message from a peer.
    void receive(uint64_t peer, const uint8_t* m, size_t size, uint64_t now_ms)
    {
        now_ms_ = now_ms, store_.from = peer;
        Header h;
        if (!read(m, size, h)) return ++counts_.dropped, void();
        ++counts_.in, counts_.bytes_in += size;
        const uint8_t* payload = m + kHeader;
        const size_t n = size - kHeader;
        if (h.kind == Kind::hello) {
            SnowState told;
            if (n && !get_snow(payload, n, told)) return ++counts_.refused, void();
            Peer& p = peers_[peer];
            p.seen_ms = now_ms;
            if (!p.in.take(size, now_ms)) return ++counts_.limited, void();
            if (p.session != session_) p.session = session_, p.out.clear(), p.follows.clear(), p.sent.clear(), p.waiting.clear(), p.turn.clear();
            if (offers && (h.spare & kPacks) && !p.packs) p.packs = true, p.in.rate(2 * kPackRate), p.out.rate(kPackOut);
            p.piles = p.packs && piles_too && (h.spare & kPiles), p.many = h.spare & kManyFar;
            if (n) p.told = told, p.told_ms = now_ms;
            send_snow(peer, p);
            return;
        }
        const auto it = peers_.find(peer);
        if (it == peers_.end() || h.session != session_) return ++counts_.refused, void(); // (says hello first; another session)
        Peer& p = it->second;
        p.seen_ms = now_ms;
        // (a put not taken: the player isn't told it arrived, and sends it again half a minute later)
        if (!p.in.take(size, now_ms)) return ++counts_.limited, void();
        if (h.kind == Kind::put) {
            bool up = false;
            const uint32_t before = store_.version(h.x, h.z);
            if (h.filled < thawed_at_) return;
            if (!n || !store_.put(h.x, h.z, payload, n, h.filled, &up)) return ++counts_.refused, void();
            if (up) forward(peer, h, before, store_.version(h.x, h.z), payload, n), follow_on(peer, h, before, store_.version(h.x, h.z), nullptr, payload, n);
            // (every put, also one that raised nothing: the player knows it arrived and doesn't send it again)
            Header s;
            s.kind = Kind::stamp, s.session = session_, s.x = h.x, s.z = h.z, s.version = store_.version(h.x, h.z), s.spare = before,
            s.filled = store_.filled();
            queue(peer, p, message(s));
            return;
        }
        if (h.kind == Kind::press) return take_press(peer, p, h, payload, n);
        if (h.kind == Kind::who) {
            if (n % sizeof(BladeSeen) || n / sizeof(BladeSeen) > kMostWho) return ++counts_.refused, void();
            for (size_t i = 0; on_who && i < n; i += sizeof(BladeSeen)) {
                BladeSeen b;
                std::memcpy(&b, payload + i, sizeof b), on_who(b);
            }
            return;
        }
        if (h.kind == Kind::heap || h.kind == Kind::ask) return take_piles(peer, p, h, payload, n);
        if (h.kind == Kind::area) {
            if (n || !p.packs || !tile_in_reach(h.x, h.z)) return ++counts_.refused, void();
            const bool same = p.placed && p.lost == h.version && p.x == h.x && p.z == h.z;
            if (!same) {
                if (!p.in.begin(now_ms)) return ++counts_.limited, void();
                p.in.owe(kLookWork);
            }
            if (p.placed && p.lost != h.version) p.there.clear(), p.looked = false; // (it let go of tiles: which, only it knows)
            p.placed = true, p.lost = h.version, p.x = h.x, p.z = h.z;
            if (!same) look_around(p);
            const int gone = std::max(std::abs(p.x - p.looked_x), std::abs(p.z - p.looked_z));
            p.look = p.look || !p.looked || gone >= kDistantMoves || (gone && now_ms - p.looked_ms >= kFarAgainMs);
            if (p.look && (!p.looked_ms || now_ms - p.looked_ms >= kLookMs)) look_far(p); // (else in tick())
            if (p.piles) piles_.area(peer, h.x, h.z);
            return;
        }
        if (h.kind == Kind::got) {
            if (!p.packs || !n || n % 12 || h.spare > 1) return ++counts_.refused, void();
            for (size_t i = 0; i < n; i += 12) {
                int32_t x, z;
                uint32_t v;
                std::memcpy(&x, payload + i, 4), std::memcpy(&z, payload + i + 4, 4), std::memcpy(&v, payload + i + 8, 4);
                const auto t = p.there.find(tile_key(x, z));
                if (t != p.there.end()) h.spare ? t->second.got_wide = v : t->second.got = v;
            }
            return;
        }
        if (h.kind == Kind::want) {
            if (n % 12 || n / 12 > kMostWant) return ++counts_.refused, void();
            for (size_t i = 0; i < n; i += 12) {
                int32_t x, z;
                uint32_t have;
                std::memcpy(&x, payload + i, 4), std::memcpy(&z, payload + i + 4, 4), std::memcpy(&have, payload + i + 8, 4);
                if (!tile_in_reach(x, z)) return ++counts_.refused, void();
                const uint64_t key = tile_key(x, z);
                p.follows[key] = now_ms;
                const auto waiting = p.waiting.find(key);
                if (waiting != p.waiting.end()) waiting->second = have;
                else if (store_.version(x, z) > have) p.waiting[key] = have, p.turn.push_back(key);
            }
            while (p.turn.size() > kMostWaiting) p.waiting.erase(p.turn.front()), p.turn.pop_front();
            keep_newest(p.follows, kMostFollowed, [](uint64_t when) { return when; });
            return;
        }
        ++counts_.refused; // (a player doesn't send snow, tile or cells)
    }
    // The host's own tracks (a player hosting), all the cells of a tile it pressed in: kept once, what went up goes on to the
    // players near in messages that each have a version of their own (who misses one notices).
    void pressed(int32_t x, int32_t z, const uint8_t* cells, uint64_t now_ms)
    {
        now_ms_ = std::max(now_ms_, now_ms), store_.from = 0;
        std::vector<uint8_t> now(kBytes, 0);
        uint32_t before = 0;
        store_.get(x, z, now.data(), &before);
        std::vector<std::vector<uint8_t>> chunks;
        encode(cells, now.data(), kPayload, chunks);
        uint32_t version = store_.newest();
        if (chunks.empty() || !store_.raise(x, z, cells, uint32_t(chunks.size()))) return;
        Header h;
        h.x = x, h.z = z, h.filled = store_.filled();
        if (packers()) {
            const std::vector<uint8_t> packed = pack(cells, now.data());
            follow_on(~0ull, h, before, store_.version(x, z), &packed, nullptr, 0);
        }
        for (const auto& c : chunks) forward(~0ull, h, before, ++version, c.data(), c.size()), before = version;
    }
    // Every frame or tick: paced sending, snow every few seconds, peers gone quiet forgotten.
    void tick(uint64_t now_ms)
    {
        now_ms_ = now_ms;
        if (now_ms - settled_ms_ >= kSettleMs) settled_ms_ = now_ms, store_.settle();
        store_.pack_cold(now_ms);
        send_waiting();
        // (first what costs little and is seen from afar, the far forms and the piles; the full tiles take what is left)
        Turn turn;
        send_around(turn, true);
        piles_.tick(store_.filled(), now_ms, emit_, [&](uint64_t peer) {
            const auto it = peers_.find(peer);
            return peer == kOwnPiles || (it != peers_.end() && !it->second.absent_ms && it->second.out.queued() - it->second.out.news() < kTilesAhead);
        });
        send_around(turn, false);
        const bool snow_due = now_ms - snow_ms_ >= 5000;
        if (snow_due) snow_ms_ = now_ms;
        for (auto it = peers_.begin(); it != peers_.end();) {
            Peer& p = it->second;
            if (now_ms - p.seen_ms > kQuietMs) {
                piles_.leave(it->first);
                it = peers_.erase(it);
                continue;
            }
            if (snow_due) again(p), send_snow(it->first, p); // (again: only while nothing waits to go out)
            if (snow_due) {
                for (auto f = p.follows.begin(); f != p.follows.end();) f = now_ms - f->second > kFollowMs ? p.follows.erase(f) : std::next(f);
                for (auto f = p.sent.begin(); f != p.sent.end();) f = now_ms - f->second.second >= kResentMs ? p.sent.erase(f) : std::next(f);
            }
            ++it;
        }
        send_out(now_ms);
    }
    void leave(uint64_t peer) { peers_.erase(peer), piles_.leave(peer); }
    // Who is here now. The others get nothing, and are forgotten after a while (a connection may only be gone for a moment).
    template <class Is>
    void here(Is&& is, uint64_t now_ms)
    {
        for (auto it = peers_.begin(); it != peers_.end();) {
            Peer& p = it->second;
            if (is(it->first)) p.absent_ms = 0;
            else if (!p.absent_ms) p.absent_ms = std::max<uint64_t>(now_ms, 1);
            else if (now_ms - p.absent_ms > kAbsentMs) { piles_.leave(it->first), it = peers_.erase(it); continue; }
            ++it;
        }
    }

    static constexpr uint64_t kAbsentMs = 30000;
    static constexpr uint64_t kQuietMs = 120000;  // (players say hello every 30 s)
    static constexpr uint64_t kToldMs = 90000;    // what a player said of its snow counts this long
    static constexpr uint64_t kFollowMs = 60000;  // a tile a player asked for: what changes there goes to it this long
    static constexpr size_t kMostFollowed = 4096; // ... this many for each player (360 lie around one; the rest it flew over)
    size_t followed(uint64_t peer) const
    {
        const auto it = peers_.find(peer);
        return it == peers_.end() ? 0 : it->second.follows.size();
    }
    static constexpr uint64_t kResentMs = 60000;  // a whole tile sent to a player: the same version again only after this
    // Whole tiles cost time to work out, and a player arriving where much was pressed asks for hundreds at once: they wait
    // their turn, so many a tick for all players together, and only for a player with little left to go out.
    static constexpr int kTilesPerTick = 4;
    static constexpr size_t kTilesAhead = 16 * 1024;
    // What others press has a share of its own, so neither takes all the room from the other: it goes on as it is only while less than this
    // of it waits; beyond, it comes with the tiles, as it is by then. (Players from before 0.3.2, whose presses come in many small
    // pieces: some seconds of what they take.)
    static constexpr size_t kPressesAhead = 48 * 1024, kCellsAhead = 256 * 1024;
    static constexpr size_t kMostWaiting = 1024; // for each player (asked for longest ago: dropped, it asks again if it is near)
    // To players that take them packed: what has to be worked out first a tick, for all of them together (a full tile about
    // 0.6 ms, a far form 0.15; what is worked out is kept for the next player). A far tile someone is pressing in goes again
    // every kLaterMs; what nobody said arrived, after kLostMs.
    static constexpr int kPacksPerTick = 2, kWidesPerTick = 8, kSendsPerTick = 64;
    static constexpr uint64_t kLaterMs = 500, kLostMs = 15000;
    // Who went only a little way: what is far away is looked through again after so long (what it still waited for near its edge, too).
    static constexpr uint64_t kFarAgainMs = 5000;
    static constexpr uint64_t kLookMs = 1000;         // ... and never sooner than this (it goes through the whole store)
    static constexpr size_t kMostThere = 65536;       // tiles noted for each player (32700 lie in reach)
    static constexpr size_t kPackedBytes = 16u << 20; // kept worked out

private:
    // What waits for the players goes out in turns, a few messages each: the transport takes only so many for all of them together, and
    // in one fixed order the first ones would get all of it on a full server, the last (who came last) not even their first answer.
    void send_out(uint64_t now_ms)
    {
        std::vector<std::pair<uint64_t, Peer*>> who;
        for (auto& [peer, p] : peers_) if (p.out.queued() && !p.absent_ms) who.push_back({peer, &p});
        if (who.empty()) return;
        std::sort(who.begin(), who.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        const auto next = std::find_if(who.begin(), who.end(), [&](const auto& w) { return w.first > last_out_; });
        std::rotate(who.begin(), next == who.end() ? who.begin() : next, who.end()); // (after the one that got something last)
        for (bool any = true, full = false; any && !full;) {
            any = false;
            for (auto& [peer, p] : who) {
                int left = kSendsEach;
                p->out.run(now_ms, [&, to = peer](const std::vector<uint8_t>& m) {
                    if (!left || (room && !room(to))) return false;
                    if (!send_(to, m)) return full = true, false;
                    --left, any = true, last_out_ = to;
                    ++counts_.out, counts_.bytes_out += m.size();
                    return true;
                });
                if (full) break;
            }
        }
    }
    static constexpr int kSendsEach = 2;
    uint64_t last_out_ = 0;

    struct Peer {
        uint32_t session = 0;
        uint64_t seen_ms = 0, told_ms = 0;
        SnowState told;
        Budget in;
        std::unordered_map<uint64_t, uint64_t> follows; // tiles it asked for, when
        std::unordered_map<uint64_t, std::pair<uint32_t, uint64_t>> sent; // whole tiles sent to it: version, when
        std::unordered_map<uint64_t, uint32_t> waiting; // tiles it asked for and gets in turn: the version it has
        std::deque<uint64_t> turn;                      // ... in the order it asked
        // A player that takes tracks packed: what it was sent of each tile (full, far form) and said it got.
        bool packs = false, placed = false, piles = false;
        int32_t x = 0, z = 0; // the tile it is in
        uint32_t lost = 0;
        struct There {
            uint32_t full = 0, wide = 0, got = 0, got_wide = 0;
            uint64_t when = 0;
        };
        std::unordered_map<uint64_t, There> there;
        std::set<std::pair<int, uint64_t>> order;  // what it needs: how soon (lower first), 2 x that + 1 for a full tile; which tile
        std::unordered_set<uint64_t> later;        // tiles something was pressed in: looked at every kLaterMs
        uint64_t later_ms = 0;
        // Tiles farther away than that, only their far forms: how far, which; those that changed (looked at now and then).
        std::set<std::pair<int, uint64_t>> distant;
        std::unordered_set<uint64_t> distant_later;
        uint64_t distant_ms = 0;
        bool looked = false, look = false;         // ...; it is to be done again (kLookMs)
        uint64_t absent_ms = 0;                    // not among those here since then (here())
        int32_t looked_x = 0, looked_z = 0;
        uint64_t looked_ms = 0;
        bool many = false, more_far = false;       // it has room for all of them; there were more than fit in `distant`
        uint32_t turns = 0;
        Joining joining;
        Pacer out;
    };
    void queue(uint64_t peer, Peer& p, std::vector<uint8_t> m)
    {
        if (!p.out.push(std::move(m))) ++counts_.queued_away;
        (void)peer;
    }
    // --- players that take tracks packed ---
    bool packers() const
    {
        for (const auto& [peer, p] : peers_) if (p.packs && p.placed) return true;
        return false;
    }
    static double tiles_off(const Peer& p, int32_t x, int32_t z) { return std::hypot(double(x) - p.x, double(z) - p.z); }
    static constexpr int kSoonAfter = kFarTiles * 4 + 4; // in the order: the far forms of what is seen are before that
    // What it needs of a tile now goes in its order: first the far forms of all that is seen, nearest first; then the full ones around the
    // player, the far forms beyond, and the other full ones. (A far form is 0.4 KB, a full one 20: on a plowed road the full ones alone
    // take all there is to send while the player drives, and whatever comes after them never goes.)
    void needs(Peer& p, int32_t x, int32_t z, uint32_t v)
    {
        const double off = tiles_off(p, x, z);
        if (!v || off > kDistantTiles) return;
        const auto t = p.there.find(tile_key(x, z));
        const uint32_t full = t == p.there.end() ? 0 : t->second.full, wide = t == p.there.end() ? 0 : t->second.wide;
        if (off > kFarTiles) {
            if (std::max(full, wide) < v) p.distant.insert({int(off * 4), tile_key(x, z)});
            return;
        }
        const bool seen = std::max(std::abs(x - p.x), std::abs(z - p.z)) <= kSeenTiles;
        constexpr int kSoon = kSoonAfter, kBeyond = kSoon + int(kSoonTiles) * 4 + 4;
        if (std::max(full, wide) < v) p.order.insert({(int(off * 4) + (seen ? 0 : kBeyond)) * 2, tile_key(x, z)});
        if (full < v && off <= kNearTiles) p.order.insert({(int(off * 4) + (full ? 0 : off <= kSoonTiles ? kSoon : kBeyond + 4 * kFarTiles)) * 2 + 1, tile_key(x, z)});
    }
    // It is in another tile: what it needs from here.
    void look_around(Peer& p)
    {
        p.order.clear();
        for (int32_t z = p.z - kFarTiles; z <= p.z + kFarTiles; ++z)
            for (int32_t x = p.x - kFarTiles; x <= p.x + kFarTiles; ++x) needs(p, x, z, store_.version(x, z));
    }
    // Everything beyond that: through all there is, not through all the places there are.
    void look_far(Peer& p)
    {
        ++counts_.looks;
        p.looked = true, p.looked_x = p.x, p.looked_z = p.z, p.looked_ms = now_ms_, p.more_far = p.look = false;
        p.distant.clear();
        store_.each([&](int32_t x, int32_t z, uint32_t v) {
            if (const double off = tiles_off(p, x, z); off > kFarTiles && off <= kDistantTiles) needs(p, x, z, v);
        });
        while (p.distant.size() > kMostDistant) p.distant.erase(std::prev(p.distant.end())), p.more_far = p.many;
    }
    // A tile went from version `before` to `after` by what is packed (or by a chunk, from a player that doesn't pack): on to
    // the players near that have it as it was before; the others get the tile, in their order.
    void follow_on(uint64_t from, Header h, uint32_t before, uint32_t after, const std::vector<uint8_t>* packed, const uint8_t* chunk, size_t size)
    {
        const uint64_t key = tile_key(h.x, h.z);
        std::vector<uint8_t> with;
        for (auto& [peer, p] : peers_) {
            if (!p.packs || !p.placed) continue;
            const double off = tiles_off(p, h.x, h.z);
            if (off > kFarTiles) {
                if (off <= kDistantTiles && p.distant_later.size() < kMostDistant) p.distant_later.insert(key);
                continue;
            }
            const auto t = p.there.find(key);
            const bool had = !before || (t != p.there.end() && t->second.full == before); // (nothing there before: nothing missed)
            if (peer == from) {
                if (had) noted(p, key).full = after;
                else p.later.insert(key);
                continue;
            }
            if (!had || off > kNearTiles || p.out.news() >= kPressesAhead) {
                p.later.insert(key);
                continue;
            }
            h.session = session_, h.version = after;
            bool sent;
            if (packed) {
                if (with.empty()) with.resize(4), std::memcpy(with.data(), &before, 4), with.insert(with.end(), packed->begin(), packed->end());
                h.kind = Kind::more;
                sent = push_parts(p.out, h, with, 0, true);
            } else {
                h.kind = Kind::cells, h.spare = before;
                sent = p.out.push(message(h, chunk, size), 0, true);
            }
            if (sent) noted(p, key).full = after;
            else ++counts_.queued_away, p.later.insert(key);
        }
    }
    typename Peer::There& noted(Peer& p, uint64_t key)
    {
        if (p.there.size() >= kMostThere && !p.there.count(key)) keep_newest(p.there, kMostThere - 1, [](const typename Peer::There& t) { return t.when; });
        auto& t = p.there[key];
        t.when = now_ms_;
        return t;
    }
    void take_press(uint64_t peer, Peer& p, const Header& h, const uint8_t* payload, size_t n)
    {
        bool ok = true;
        if (!p.packs || !tile_in_reach(h.x, h.z) || h.filled > store_.filled()) return ++counts_.refused, void();
        if (!p.joining.take(h, payload, n, ok)) return counts_.refused += !ok, void();
        if (!p.in.begin(now_ms_)) return ++counts_.limited, void();
        std::vector<uint8_t> cells(kBytes, 0);
        size_t named = 0;
        const bool good = unpack(p.joining.all.data(), p.joining.all.size(), cells.data(), &named);
        p.in.owe(work_of(good ? named : kCells));
        if (!good) return ++counts_.refused, void();
        if (h.filled < thawed_at_) return;
        // (for players that don't pack: the same as chunks, a version for each)
        std::vector<std::vector<uint8_t>> chunks;
        const uint64_t key = tile_key(h.x, h.z);
        for (const auto& [other, o] : peers_)
            if (other != peer && !o.packs && o.follows.count(key)) { encode(cells.data(), nullptr, kPayload, chunks); break; }
        uint32_t before = store_.version(h.x, h.z), version = store_.newest();
        bool up = false;
        if (!store_.merge(h.x, h.z, cells.data(), h.filled, &up, uint32_t(std::max<size_t>(chunks.size(), 1)))) return ++counts_.refused, void();
        const uint32_t after = store_.version(h.x, h.z);
        Header s;
        s.kind = Kind::stamp, s.session = session_, s.x = h.x, s.z = h.z, s.version = after, s.spare = before, s.filled = store_.filled();
        if (up) {
            follow_on(peer, h, before, after, &p.joining.all, nullptr, 0);
            for (const auto& c : chunks) forward(peer, h, before, ++version, c.data(), c.size()), before = version;
        }
        queue(peer, p, message(s));
    }
    void take_piles(uint64_t peer, Peer& p, const Header& h, const uint8_t* payload, size_t n)
    {
        if (!p.piles || !tile_in_reach(h.x, h.z)) return ++counts_.refused, void();
        if (h.kind == Kind::ask) {
            if (n) return ++counts_.refused, void();
            if (!p.in.begin(now_ms_)) return ++counts_.limited, void();
            if (h.version) p.in.owe(kLookWork);
            return piles_.ask(peer, pile_mail(h, {}), now_ms_);
        }
        bool ok = true;
        if (!p.joining.take(h, payload, n, ok)) return counts_.refused += !ok, void();
        if (!p.in.begin(now_ms_)) return ++counts_.limited, void();
        p.in.owe(kPileWork);
        if (h.filled < thawed_at_) return;
        if (!piles_.take(peer, pile_mail(h, p.joining.all), store_.filled(), now_ms_, emit_)) ++counts_.refused;
    }
    // A tile worked out for the way: kept until its version changes.
    struct Packed {
        uint32_t version = 0;
        uint64_t filled = 0;
        std::vector<uint8_t> bytes;
    };
    const Packed* packed(uint64_t key, bool wide, int& left)
    {
        const int32_t x = int32_t(uint32_t(key >> 32)), z = int32_t(uint32_t(key));
        Packed& k = packed_[{key, wide}];
        if (k.version && k.version == store_.version(x, z)) return &k;
        if (!wide) { // (kept packed already: nothing to work out)
            uint32_t v = 0;
            uint64_t filled = 0;
            if (const auto* ready = store_.kept_packed(x, z, v, filled)) {
                packed_bytes_ -= k.bytes.size(), k = {v, filled, *ready}, packed_bytes_ += k.bytes.size();
                return &k;
            }
        }
        if (left <= 0) return nullptr;
        --left;
        packed_bytes_ -= k.bytes.size();
        std::vector<uint8_t> cells(kBytes);
        if (!store_.kept(x, z, cells.data(), k.version, k.filled)) return packed_.erase({key, wide}), nullptr;
        if (wide) {
            uint8_t w[kWideBytes];
            wide_of(cells.data(), w);
            k.bytes = pack_wide(w);
        } else {
            k.bytes = pack(cells.data(), nullptr);
        }
        packed_bytes_ += k.bytes.size();
        return &k;
    }
    struct Turn { int fulls = kPacksPerTick, wides = kWidesPerTick, sends = kSendsPerTick; }; // what is left to do in this tick
    // far_only: only the far forms that come before every full tile.
    void send_around(Turn& turn, bool far_only)
    {
        std::vector<Peer*> who;
        for (auto& [peer, p] : peers_) {
            if (!p.packs || !p.placed || p.absent_ms) continue;
            if (!far_only && p.look && now_ms_ - p.looked_ms >= kLookMs) look_far(p);
            if (!p.later.empty() && now_ms_ - p.later_ms >= kLaterMs) {
                p.later_ms = now_ms_;
                for (uint64_t key : p.later) {
                    const int32_t x = int32_t(uint32_t(key >> 32)), z = int32_t(uint32_t(key));
                    needs(p, x, z, store_.version(x, z));
                }
                p.later.clear();
            }
            if (!far_only && !p.distant_later.empty() && now_ms_ - p.distant_ms >= kDistantMs) {
                p.distant_ms = now_ms_;
                for (uint64_t key : p.distant_later) {
                    const int32_t x = int32_t(uint32_t(key >> 32)), z = int32_t(uint32_t(key));
                    needs(p, x, z, store_.version(x, z));
                }
                p.distant_later.clear();
            }
            if (!far_only && p.more_far && p.distant.empty() && now_ms_ - p.looked_ms >= kDistantMs) look_far(p); // (the next of them)
            if (!p.order.empty() || (!far_only && !p.distant.empty())) who.push_back(&p);
        }
        if (who.empty()) return;
        if (packed_bytes_ > kPackedBytes) packed_.clear(), packed_bytes_ = 0;
        std::rotate(who.begin(), who.begin() + ptrdiff_t(first_++ % who.size()), who.end());
        for (bool any = true; any && turn.sends > 0;) {
            any = false;
            for (Peer* p : who)
                if (turn.sends > 0 && p->out.queued() - p->out.news() < kTilesAhead) {
                    // (one full tile to so many far forms of what is far away: those are half of the bytes then)
                    const bool far_first = !far_only && !p->distant.empty() && ++p->turns % 32;
                    if ((far_first && send_one(*p, p->distant, turn, false, true)) || send_one(*p, p->order, turn, far_only, false)) any = true, --turn.sends;
                }
        }
    }
    // The next thing in its order. False: nothing for now (what comes next has to be worked out first: next tick).
    static constexpr uint64_t kDistantMs = 3000; // what changes far away goes out again this often
    // order: its order, or what is far away (distant: far forms only).
    bool send_one(Peer& p, std::set<std::pair<int, uint64_t>>& order, Turn& turn, bool far_only, bool distant)
    {
        while (!order.empty()) {
            const auto [when, key] = *order.begin();
            const bool full = !distant && (when & 1);
            if (far_only && (full || when >= kSoonAfter * 2)) return false;
            const int32_t x = int32_t(uint32_t(key >> 32)), z = int32_t(uint32_t(key));
            const uint32_t v = store_.version(x, z);
            const auto t = p.there.find(key);
            const uint32_t has = t == p.there.end() ? 0 : full ? t->second.full : std::max(t->second.full, t->second.wide);
            if (!v || has >= v) { // (gone, or it came by another way)
                order.erase(order.begin());
                continue;
            }
            const Packed* k = packed(key, !full, full ? turn.fulls : turn.wides);
            if (!k) return false;
            order.erase(order.begin());
            auto& note = noted(p, key);
            if (k->bytes.empty()) { // (all of it 0: nothing to see)
                (full ? note.full : note.wide) = v, (full ? note.got : note.got_wide) = v;
                continue;
            }
            Header h;
            h.kind = full ? Kind::whole : Kind::wide, h.session = session_, h.x = x, h.z = z, h.version = k->version, h.filled = k->filled;
            if (!push_parts(p.out, h, k->bytes)) return ++counts_.queued_away, p.later.insert(key), false;
            (full ? note.full : note.wide) = v;
            ++(full ? counts_.tiles : counts_.wides);
            return true;
        }
        return false;
    }
    // What it was sent long ago and never said it got: as if never sent.
    void again(Peer& p)
    {
        for (auto& [key, t] : p.there) {
            if ((t.full == t.got && t.wide == t.got_wide) || now_ms_ - t.when < kLostMs || p.out.queued()) continue;
            if (t.full != t.got) t.full = 0;
            if (t.wide != t.got_wide) t.wide = 0;
            t.got = t.full, t.got_wide = t.wide;
            p.later.insert(key), ++counts_.again;
        }
    }
    void send_snow(uint64_t peer, Peer& p)
    {
        Header h;
        h.kind = Kind::snow, h.session = session_, h.filled = store_.filled(), h.spare = (offers ? kPacks | (piles_too ? kPiles : 0) : 0) | (on_who ? kWho : 0);
        std::vector<uint8_t> s;
        put_snow(s, snow_);
        queue(peer, p, message(h, s.data(), s.size()));
    }
    void forward(uint64_t from, Header h, uint32_t before, uint32_t version, const uint8_t* chunk, size_t size)
    {
        h.kind = Kind::cells, h.session = session_, h.version = version, h.spare = before;
        const std::vector<uint8_t> m = message(h, chunk, size);
        const uint64_t key = tile_key(h.x, h.z);
        for (auto& [peer, p] : peers_) {
            if (peer == from) continue;
            const auto f = p.follows.find(key);
            if (f == p.follows.end() || now_ms_ - f->second > kFollowMs) continue;
            if (p.out.news() < kCellsAhead) counts_.queued_away += !p.out.push(m, 0, true);
            else if (p.waiting.emplace(key, 0).second) p.turn.push_back(key);
        }
    }
    void send_waiting()
    {
        std::vector<std::pair<uint64_t, Peer*>> who;
        for (auto& [peer, p] : peers_)
            if (!p.turn.empty() && !p.absent_ms) who.push_back({peer, &p});
        if (who.empty()) return;
        std::rotate(who.begin(), who.begin() + ptrdiff_t(first_++ % who.size()), who.end()); // (another one first each tick)
        int left = kTilesPerTick;
        for (bool any = true; any && left;) {
            any = false;
            for (auto& [peer, p] : who) {
                if (left && !p->turn.empty() && p->out.queued() - p->out.news() < kTilesAhead) any = true, left -= send_next(peer, *p);
            }
        }
    }
    // The next tile a player waits for. False: it needs none any more (it left there, has it by now, or got it lately).
    bool send_next(uint64_t peer, Peer& p)
    {
        const uint64_t key = p.turn.front();
        p.turn.pop_front();
        const auto waiting = p.waiting.find(key);
        const uint32_t have = waiting->second;
        p.waiting.erase(waiting);
        const int32_t x = int32_t(uint32_t(key >> 32)), z = int32_t(uint32_t(key));
        const uint32_t v = store_.version(x, z);
        const auto f = p.follows.find(key);
        if (v <= have || f == p.follows.end() || now_ms_ - f->second > kFollowMs) return false;
        // (sent already and maybe still on its way: not again so soon)
        auto& sent = p.sent[key];
        if (sent.first == v && now_ms_ - sent.second < kResentMs) return false;
        sent = {v, now_ms_};
        send_tile(peer, p, x, z);
        ++counts_.tiles;
        return true;
    }
    void send_tile(uint64_t peer, Peer& p, int32_t x, int32_t z)
    {
        std::vector<uint8_t> cells(kBytes);
        uint32_t v = 0;
        if (!store_.get(x, z, cells.data(), &v)) return;
        std::vector<std::vector<uint8_t>> chunks;
        encode(cells.data(), nullptr, kPayload, chunks);
        if (chunks.empty() || chunks.size() > 0xffff) return;
        Header h;
        h.kind = Kind::tile, h.session = session_, h.x = x, h.z = z, h.version = v, h.filled = store_.filled();
        for (size_t i = 0; i < chunks.size(); ++i) {
            h.spare = uint32_t(i) << 16 | uint32_t(chunks.size());
            queue(peer, p, message(h, chunks[i].data(), chunks[i].size()));
        }
    }

    uint32_t session_;
    Send send_;
    Store store_;
    SnowState snow_;
    std::unordered_map<uint64_t, Peer> peers_;
    uint64_t snow_ms_ = 0, now_ms_ = 0, settled_ms_ = 0;
    uint64_t thawed_at_ = 0; // the snow count when it last all melted
    size_t first_ = 0; // who gets the first whole tile this tick
    std::map<std::pair<uint64_t, bool>, Packed> packed_; // tile, whether its far form
    size_t packed_bytes_ = 0;
    PileHost piles_;
    PileHost::Emit emit_ = [this](uint64_t peer, const PileMail& m) {
        if (peer == kOwnPiles) return own_piles ? own_piles->receive(PileMail(m)), true : true;
        const auto it = peers_.find(peer);
        if (it == peers_.end() || !it->second.piles || (m.what == PileMail::pile && it->second.out.queued() - it->second.out.news() >= kTilesAhead)) return false; // (later, as it is then)
        return push_piles(it->second.out, session_, m);
    };
    Counts counts_;
};

// --- a player connected to a host ---------------------------------------------------------------------------------
class Client {
public:
    static constexpr size_t kMostSent = 96;      // tiles whose last sent cells are kept (the rest is sent whole next time)
    static constexpr uint64_t kResendMs = 30000; // a tile pressed in the last kRecentMs is sent whole again this often (a lost
    static constexpr uint64_t kRecentMs = 300000; // message, a host that restarted: nothing of ours stays missing there)
    static constexpr uint64_t kReportMs = 5000;   // the snow this game told of counts this long
    static constexpr size_t kMostArriving = 1024; // whole tiles half here at once (the host sends them one after another)
    size_t remembered() const { return versions_.size() + arriving_.size(); } // tiles something is noted of
    Client(uint64_t host, Send send) : host_(host), send_(std::move(send)), out_(kPlayerRate, kLeastCost)
    {
        piles.send = [this](PileMail&& m) { return push_piles(out_, session_, m, m.what == PileMail::heap ? kPileWork : m.version ? kLookWork : 0); };
    }
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    bool offers = true, piles_too = true; // as the host's
    PileClient piles;           // (used while takes_piles())
    bool takes_piles() const { return session_ && takes_piles_; }
    // Tiles from the host and from the other players (their cells, at the host's snow count).
    Store& received() { return received_; }
    bool joined() const { return session_ != 0; }
    uint32_t session() const { return session_; }
    const SnowState& snow() const { return snow_; }
    const Counts& counts() const { return counts_; }
    // Bumped whenever a tile in received() changed: the drawing side puts tiles in again when it moves on.
    uint64_t changes() const { return changes_; }
    size_t queued() const { return out_.queued(); } // bytes waiting to go
    // Bumped when the host says all the snow melted: the drawing side's tracks go too (what was received already went).
    uint64_t melts() const { return melts_; }
    // The snow this game has, told again every frame it is drawn (sent with every hello; none: nothing told, as where this
    // game has no weather). A game that stopped drawing says nothing: kReportMs after its last report it isn't told any more.
    void report(const SnowState& s, uint64_t now_ms) { told_ = s, told_ms_ = now_ms, telling_ = true; }
    void report_none() { telling_ = false; }
    bool tile_changed_since(int32_t x, int32_t z, uint32_t version) const { return received_.version(x, z) != version; }

    void receive(const uint8_t* m, size_t size)
    {
        Header h;
        if (!read(m, size, h)) return ++counts_.dropped, void();
        ++counts_.in, counts_.bytes_in += size;
        const uint8_t* payload = m + kHeader;
        const size_t n = size - kHeader;
        if (h.kind == Kind::snow) {
            SnowState s;
            if (!get_snow(payload, n, s)) return ++counts_.refused, void();
            if (h.session != session_) { // a new host session: what was received belongs to another world
                session_ = h.session;
                received_.restart(), sent_.clear(), unsure_.clear(), versions_.clear(), arriving_.clear();
                wides_.clear(), got_.clear(), got_wide_.clear(), area_ms_ = 0;
                out_.clear(); // (meant for the old one)
                packs_ = takes_piles_ = asks_who_ = false, out_.rate(kPlayerRate);
                piles.start_over();
                ++changes_;
            } else if (s.thaws != snow_.thaws) { // it all melted: the tracks too, everywhere
                received_.clear(), sent_.clear(), unsure_.clear(), versions_.clear(), arriving_.clear();
                wides_.clear(), got_.clear(), got_wide_.clear();
                piles.clear();
                ++changes_, ++melts_;
            }
            snow_ = s;
            received_.set_filled(h.filled);
            if (offers && (h.spare & kPacks) && !packs_) packs_ = true, out_.rate(kPackRate);
            takes_piles_ = packs_ && piles_too && (h.spare & kPiles), asks_who_ = h.spare & kWho;
            return;
        }
        if (!session_ || h.session != session_) return ++counts_.refused, void();
        if (h.kind == Kind::stamp) { // our own cells made that version: had what came before it, we have it all
            if (n || !tile_in_reach(h.x, h.z)) return ++counts_.refused, void();
            if (received_.version(h.x, h.z)) { // (else it is long gone here: there is nothing to have a version of)
                uint32_t& have = versions_[tile_key(h.x, h.z)];
                if (have == h.spare || (packs_ && !h.spare)) have = h.version, came(h.x, h.z, have);
            }
            const auto s = sent_.find(tile_key(h.x, h.z));
            if (s != sent_.end() && s->second.unconfirmed) --s->second.unconfirmed;
            else if (const auto u = unsure_.find(tile_key(h.x, h.z)); u != unsure_.end() && !--u->second.unconfirmed) unsure_.erase(u);
            return;
        }
        if (h.kind == Kind::tile || h.kind == Kind::cells) {
            const uint32_t index = h.spare >> 16, count = h.spare & 0xffff;
            if (h.kind == Kind::tile && (index >= count || count > kMostChunks)) return ++counts_.refused, void();
            // Kept at the host's count: a chunk stamped later than the count we know moves it on.
            received_.set_filled(h.filled);
            bool up = false;
            if (!n || !received_.put(h.x, h.z, payload, n, h.filled, &up)) return ++counts_.refused, void();
            if (up) ++changes_;
            if (versions_.size() > received_.count() + kMostArriving) forget_versions();
            uint32_t& have = versions_[tile_key(h.x, h.z)];
            if (h.kind == Kind::cells) {
                if (have == h.spare || (packs_ && !h.spare)) have = h.version, came(h.x, h.z, have); // (nothing missed in between; else the next want gets the whole tile)
                return;
            }
            // A whole tile counts once every chunk of it is here.
            Arriving& a = arriving_[tile_key(h.x, h.z)];
            if (a.version != h.version || a.got.size() != count) a.version = h.version, a.got.assign(count, false), a.left = count;
            if (!a.got[index]) a.got[index] = true, --a.left;
            a.used = ++clock_;
            if (!a.left) {
                have = std::max(have, h.version);
                arriving_.erase(tile_key(h.x, h.z));
            }
            keep_newest(arriving_, kMostArriving, [](const Arriving& t) { return t.used; });
            return;
        }
        if (h.kind == Kind::whole || h.kind == Kind::more || h.kind == Kind::wide) return take_packed(h, payload, n);
        if ((h.kind == Kind::pile || h.kind == Kind::heaped) && takes_piles_) {
            bool ok = true;
            if (joining_.take(h, payload, n, ok)) piles.receive(pile_mail(h, joining_.all));
            counts_.refused += !ok;
            return;
        }
        ++counts_.refused; // (a host doesn't send hello, put or want)
    }
    // Whether the host takes and sends tracks packed: then here_is() says where this game is, and nothing has to be asked for.
    bool packs() const { return packs_; }
    // The tile this game's eye is in.
    void here_is(int32_t x, int32_t z)
    {
        if (tile_in_reach(x, z) && (!placed_ || x != x_ || z != z_)) x_ = x, z_ = z, placed_ = true, moved_ = true;
    }
    // A tile's far form (0: none; else a number that changes with it) and its cells now (kWideBytes).
    uint32_t wide_version(int32_t x, int32_t z) const
    {
        const auto it = wides_.find(tile_key(x, z));
        return it == wides_.end() ? 0 : it->second.number;
    }
    bool wide(int32_t x, int32_t z, uint8_t* cells) const
    {
        const auto it = wides_.find(tile_key(x, z));
        if (it == wides_.end() || !unpack_wide(it->second.packed.data(), it->second.packed.size(), cells)) return false;
        const int since = int(std::min<uint64_t>(received_.filled() - it->second.filled, 255));
        for (size_t i = 0; i < kWideBytes; ++i) cells[i] = uint8_t(std::max(int(cells[i]) - since, 0));
        return true;
    }
    // A tile as it is seen from far away: its far form, and what is here of the full tile (it was near, or this game pressed in it; it may be
    // older or newer than the far form). A number that changes with either (0: nothing here), and its cells.
    uint32_t far_number(int32_t x, int32_t z) const
    {
        const uint32_t full = received_.version(x, z), form = wide_version(x, z);
        return full || form ? uint32_t(having(full, form)) | 1 : 0;
    }
    bool far_look(int32_t x, int32_t z, uint8_t* cells) const
    {
        const bool form = wide(x, z, cells);
        if (!received_.version(x, z)) return form;
        std::vector<uint8_t> tile(kBytes);
        uint8_t full[kWideBytes];
        if (!received_.get(x, z, tile.data())) return form;
        wide_of(tile.data(), full);
        for (size_t i = 0; i < kWideBytes; ++i) cells[i] = form ? std::max(cells[i], full[i]) : full[i];
        return true;
    }
    uint32_t newest_wide() const { return wide_number_; }
    template <class F>
    void each_wide(F&& f) const { for (const auto& [key, w] : wides_) f(int32_t(uint32_t(key >> 32)), int32_t(uint32_t(key)), w.number); } // (x, z, its number)
    size_t wides() const { return wides_.size(); }
    static constexpr size_t kMostWides = 49152;    // (32700 lie in reach at most, kDistantTiles; the rest was there before. Some 0.4 KB each)
    static constexpr uint64_t kAreaMs = 200, kGotMs = 500;
    // Cells this game pressed in a tile (kBytes, at the host's snow count): what went up since the last time goes to the host.
    void pressed(int32_t x, int32_t z, const uint8_t* cells)
    {
        if (!session_ || !tile_in_reach(x, z)) return;
        Sent& s = sent_[tile_key(x, z)];
        if (s.cells.empty()) s.cells.assign(kBytes, 0);
        const uint64_t filled = received_.filled();
        if (s.stamp < filled) { // what we sent has filled in as much as everywhere since
            const uint8_t since = uint8_t(std::min<uint64_t>(filled - s.stamp, 255));
            for (uint8_t& c : s.cells) c = c > since ? uint8_t(c - since) : 0;
        }
        s.stamp = filled;
        if (packs_) {
            size_t named = 0;
            const std::vector<uint8_t> packed = pack(cells, s.cells.data(), &named);
            if (packed.empty()) return;
            Header p;
            p.kind = Kind::press, p.session = session_, p.x = x, p.z = z, p.filled = filled;
            if (push_parts(out_, p, packed, work_of(named))) {
                for (size_t i = 0; i < kBytes; ++i) s.cells[i] = std::max(s.cells[i], cells[i]);
                s.used = ++clock_, s.pressed_ms = now_, ++s.unconfirmed;
                if (!s.resent_ms) s.resent_ms = now_;
            } else {
                sent_.erase(tile_key(x, z)), ++counts_.queued_away;
            }
            pressed_here(x, z, cells);
            return;
        }
        std::vector<std::vector<uint8_t>> chunks;
        if (!encode(cells, s.cells.data(), kPayload, chunks)) return;
        Header h;
        h.kind = Kind::put, h.session = session_, h.x = x, h.z = z, h.filled = received_.filled();
        size_t queued = 0;
        for (const auto& c : chunks) queued += out_.push(message(h, c.data(), c.size()));
        if (queued == chunks.size()) {
            for (size_t i = 0; i < kBytes; ++i) s.cells[i] = std::max(s.cells[i], cells[i]);
            s.used = ++clock_, s.pressed_ms = now_, s.unconfirmed += uint32_t(chunks.size());
            if (!s.resent_ms) s.resent_ms = now_;
        } else {
            sent_.erase(tile_key(x, z)), ++counts_.queued_away; // (whole next time)
        }
        pressed_here(x, z, cells);
    }
    // Tiles near this game (nearest first), each with nothing or the version it has: the host sends what is newer.
    void want(const std::vector<std::pair<int32_t, int32_t>>& tiles)
    {
        if (!session_) return;
        Header h;
        h.kind = Kind::want, h.session = session_;
        std::vector<uint8_t> payload;
        auto flush = [&] {
            if (!payload.empty()) out_.push(message(h, payload.data(), payload.size()));
            payload.clear();
        };
        for (const auto& [x, z] : tiles) {
            if (!tile_in_reach(x, z)) continue;
            const auto it = versions_.find(tile_key(x, z));
            const uint32_t have = it == versions_.end() || !received_.version(x, z) ? 0 : it->second;
            const uint8_t* px = reinterpret_cast<const uint8_t*>(&x);
            const uint8_t* pz = reinterpret_cast<const uint8_t*>(&z);
            const uint8_t* pv = reinterpret_cast<const uint8_t*>(&have);
            payload.insert(payload.end(), px, px + 4), payload.insert(payload.end(), pz, pz + 4), payload.insert(payload.end(), pv, pv + 4);
            if (payload.size() / 12 == Host::kMostWant) flush();
        }
        flush();
    }
    // The host wants to know whose blades are at work, and: these are.
    bool asks_who() const { return session_ && asks_who_; }
    void at_work(const std::vector<BladeSeen>& blades)
    {
        if (!asks_who() || blades.empty()) return;
        std::vector<uint8_t> all(sizeof(BladeSeen) * std::min(blades.size(), kMostWho));
        std::memcpy(all.data(), blades.data(), all.size());
        Header h;
        h.kind = Kind::who, h.session = session_;
        out_.push(message(h, all.data(), all.size()));
    }
    // Every frame or tick: hello until joined (and every 30 s after; at once when there is snow to tell of again, it starts or
    // stops snowing, or the last of the snow is gone), recent tiles again, paced sending.
    void tick(uint64_t now_ms)
    {
        now_ = now_ms;
        if (now_ms - settled_ms_ >= kSettleMs) {
            settled_ms_ = now_ms;
            if (received_.settle()) forget_versions();
            std::erase_if(wides_, [&](const auto& w) { return received_.filled() - w.second.filled >= w.second.highest; });
        }
        if (session_)
            for (auto& [key, s] : sent_) {
                // (only what the host hasn't confirmed: Steam loses nothing, but a message can be refused on the way)
                if (now_ms - s.pressed_ms > kRecentMs || now_ms - s.resent_ms < kResendMs || !s.unconfirmed) continue;
                s.resent_ms = now_ms;
                if (packs_) {
                    size_t named = 0;
                    const std::vector<uint8_t> packed = pack(s.cells.data(), nullptr, &named);
                    Header p;
                    p.kind = Kind::press, p.session = session_, p.x = int32_t(uint32_t(key >> 32)), p.z = int32_t(uint32_t(key)), p.filled = s.stamp;
                    if (push_parts(out_, p, packed, work_of(named))) s.unconfirmed = 1; // (no room: another time)
                    continue;
                }
                std::vector<std::vector<uint8_t>> chunks;
                encode(s.cells.data(), nullptr, kPayload, chunks);
                Header h;
                h.kind = Kind::put, h.session = session_, h.x = int32_t(uint32_t(key >> 32)), h.z = int32_t(uint32_t(key)), h.filled = s.stamp;
                s.unconfirmed = 0; // (the whole tile again: what went before needn't arrive any more)
                for (const auto& c : chunks) s.unconfirmed += uint32_t(out_.push(message(h, c.data(), c.size())));
            }
        if (session_ && !unsure_.empty()) send_unsure();
        // (the report comes from the drawing thread, whose clock may be a little ahead of now_ms)
        const bool telling = telling_ && now_ms < told_ms_ + kReportMs;
        const int saying = telling ? 1 + 2 * (told_.cover > kFalls) + 4 * (told_.lying > kBareSnow) : 0;
        if (!hello_ms_ || now_ms - hello_ms_ >= (session_ && saying == said_ ? 30000u : 2000u)) {
            hello_ms_ = now_ms, said_ = saying;
            Header h;
            h.kind = Kind::hello, h.spare = offers ? kPacks | (piles_too ? kPiles : 0) | kManyFar : 0;
            std::vector<uint8_t> told;
            if (telling) put_snow(told, told_);
            const std::vector<uint8_t> m = message(h, told.data(), told.size());
            if (send_(host_, m)) ++counts_.out, counts_.bytes_out += m.size();
        }
        // Where this game is: when it moves on, and now and then (the host may have forgotten it).
        if (session_ && packs_ && placed_ && (!area_ms_ || (now_ms - area_ms_ >= kAreaMs && moved_) || now_ms - area_ms_ >= 5000)) {
            area_ms_ = now_ms, moved_ = false;
            Header h;
            h.kind = Kind::area, h.session = session_, h.x = x_, h.z = z_, h.version = began_ + received_.trims() + wide_trims_;
            out_.push(message(h));
        }
        if (now_ms - got_ms_ >= kGotMs) got_ms_ = now_ms, say_got(got_, 0), say_got(got_wide_, 1);
        out_.run(now_ms, [&](const std::vector<uint8_t>& m) {
            const bool ok = send_(host_, m);
            if (ok) ++counts_.out, counts_.bytes_out += m.size();
            return ok;
        });
    }

private:
    // What we pressed counts as received too: the drawing side keeps it when it leaves and comes back.
    void pressed_here(int32_t x, int32_t z, const uint8_t* cells)
    {
        received_.raise(x, z, cells);
        while (sent_.size() > kMostSent) {
            auto oldest = sent_.begin();
            for (auto it = sent_.begin(); it != sent_.end(); ++it)
                if (it->second.used < oldest->second.used) oldest = it;
            // (the host hasn't said it has all of that yet: it is asked about later, and the tile is still here to be sent)
            if (const uint32_t n = oldest->second.unconfirmed; n && unsure_.size() < kMostUnsure) {
                Unsure& u = unsure_[oldest->first];
                u.unconfirmed += n, u.sent_ms = now_;
            }
            sent_.erase(oldest);
        }
    }
    // What went out of sent_ before the host had it: where it says nothing for kResendMs, all that is here of the tile goes to it.
    void send_unsure()
    {
        int most = 2;                                      // (each has to be packed)
        for (auto it = unsure_.begin(); it != unsure_.end() && most > 0 && out_.queued() < 64 * 1024;) {
            Unsure& u = it->second;
            if (now_ - u.sent_ms < kResendMs) { ++it; continue; }
            Header p;
            p.kind = Kind::press, p.session = session_, p.x = int32_t(uint32_t(it->first >> 32)), p.z = int32_t(uint32_t(it->first)), p.filled = received_.filled();
            std::vector<uint8_t> cells(kBytes);
            size_t named = 0;
            std::vector<uint8_t> packed;
            if (packs_ && u.tries < 10 && received_.get(p.x, p.z, cells.data())) packed = pack(cells.data(), nullptr, &named);
            --most;
            if (packed.empty()) { it = unsure_.erase(it); continue; } // (gone, snowed under; or a host that takes none of it)
            if (push_parts(out_, p, packed, work_of(named))) u.unconfirmed = 1, u.sent_ms = now_, ++u.tries;
            ++it;
        }
    }
    void came(int32_t x, int32_t z, uint32_t version) { if (packs_) got_[tile_key(x, z)] = version; }
    void say_got(std::unordered_map<uint64_t, uint32_t>& what, uint32_t wide)
    {
        Header h;
        h.kind = Kind::got, h.session = session_, h.spare = wide;
        std::vector<uint8_t> payload;
        for (auto it = what.begin(); it != what.end();) {
            const int32_t at[2] = {int32_t(uint32_t(it->first >> 32)), int32_t(uint32_t(it->first))};
            const auto* a = reinterpret_cast<const uint8_t*>(at);
            const auto* v = reinterpret_cast<const uint8_t*>(&it->second);
            payload.insert(payload.end(), a, a + 8), payload.insert(payload.end(), v, v + 4);
            it = what.erase(it);
            if (payload.size() / 12 == Host::kMostWant || it == what.end()) out_.push(message(h, payload.data(), payload.size())), payload.clear();
        }
    }
    void take_packed(const Header& h, const uint8_t* payload, size_t n)
    {
        bool ok = true;
        if (!tile_in_reach(h.x, h.z)) return ++counts_.refused, void();
        if (!joining_.take(h, payload, n, ok)) return counts_.refused += !ok, void();
        const uint8_t* data = joining_.all.data();
        size_t size = joining_.all.size();
        const uint64_t key = tile_key(h.x, h.z);
        received_.set_filled(h.filled);
        if (h.kind == Kind::wide) {
            uint8_t cells[kWideBytes];
            if (!unpack_wide(data, size, cells)) return ++counts_.refused, void();
            if (wides_.size() >= kMostWides && !wides_.count(key)) keep_newest(wides_, kMostWides - 1, [](const Wide& w) { return uint64_t(w.number); }), ++wide_trims_;
            wides_[key] = {joining_.all, h.filled, ++wide_number_, *std::max_element(cells, cells + kWideBytes)};
            got_wide_[key] = h.version;
            return;
        }
        uint32_t before = 0;
        if (h.kind == Kind::more) {
            if (size < 5) return ++counts_.refused, void();
            std::memcpy(&before, data, 4), data += 4, size -= 4;
        }
        std::vector<uint8_t> cells(kBytes, 0);
        bool up = false;
        if (!unpack(data, size, cells.data()) || !received_.merge(h.x, h.z, cells.data(), h.filled, &up)) return ++counts_.refused, void();
        if (up) ++changes_;
        if (versions_.size() > received_.count() + kMostArriving) forget_versions();
        uint32_t& have = versions_[key];
        if (h.kind == Kind::whole || !before || have == before) have = h.version, came(h.x, h.z, have);
    }
    // What isn't here any more has no version either: asked for as a tile we have nothing of.
    void forget_versions()
    {
        std::erase_if(versions_, [&](const auto& v) { return !received_.version(int32_t(uint32_t(v.first >> 32)), int32_t(uint32_t(v.first))); });
    }
    struct Sent {
        std::vector<uint8_t> cells; // what we sent, at the snow count `stamp` (resent with it: the host ages it from there)
        uint64_t stamp = 0, used = 0, pressed_ms = 0, resent_ms = 0;
        uint32_t unconfirmed = 0; // puts the host hasn't stamped yet
    };
    struct Unsure {
        uint32_t unconfirmed = 0;
        int tries = 0;
        uint64_t sent_ms = 0;
    };
    static constexpr size_t kMostUnsure = 4096;
    std::unordered_map<uint64_t, Unsure> unsure_;
    uint64_t host_;
    Send send_;
    Pacer out_;
    uint32_t session_ = 0;
    SnowState snow_;
    Store received_;
    std::unordered_map<uint64_t, Sent> sent_;
    std::unordered_map<uint64_t, uint32_t> versions_; // the host's version of each tile we have
    struct Arriving {
        uint32_t version = 0, left = 0;
        uint64_t used = 0;
        std::vector<bool> got;
    };
    std::unordered_map<uint64_t, Arriving> arriving_; // whole tiles on their way
    uint64_t hello_ms_ = 0, settled_ms_ = 0, clock_ = 0, changes_ = 0, melts_ = 0, now_ = 0;
    SnowState told_;
    uint64_t told_ms_ = 0;
    bool telling_ = false;
    int said_ = 0; // what the last hello said: nothing, or whether it snows and snow lies
    // With a host that packs.
    bool packs_ = false, takes_piles_ = false, asks_who_ = false, placed_ = false, moved_ = false;
    int32_t x_ = 0, z_ = 0;
    uint64_t area_ms_ = 0, got_ms_ = 0;
    Joining joining_;
    std::unordered_map<uint64_t, uint32_t> got_, got_wide_; // came whole since the last time the host was told: version
    struct Wide {
        std::vector<uint8_t> packed;
        uint64_t filled = 0;
        uint32_t number = 0;
        uint8_t highest = 0;
    };
    std::unordered_map<uint64_t, Wide> wides_;
    uint32_t wide_number_ = 0, wide_trims_ = 0;
    // Where its count of what it let go of begins: another one each time a game joins anew, so a host that still knows it from before (it was
    // away for some seconds only) doesn't take it for one that has everything.
    static uint32_t another() { static std::atomic<uint32_t> n{0}; return (n += 1u << 16); }
    uint32_t began_ = another();
    Counts counts_;
};

} // namespace xmas::share
