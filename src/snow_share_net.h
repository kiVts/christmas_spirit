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
#pragma once
#include "snow_share_store.h"

#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <unordered_map>
#include <vector>

namespace xmas::share {

constexpr uint8_t kWire = 1;
constexpr uint64_t kSettleMs = 60000; // tiles snowed full are looked for this often, on both sides
constexpr size_t kHeader = 32, kPayload = 864; // within the SDK's 896-byte messages
enum class Kind : uint8_t { hello = 1, snow = 2, put = 3, want = 4, tile = 5, cells = 6, stamp = 7 };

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
    if (m[3] < uint8_t(Kind::hello) || m[3] > uint8_t(Kind::stamp)) return false;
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

class Budget {
public:
    // False: too much from this one.
    bool take(size_t size, uint64_t now_ms)
    {
        if (now_ms > last_ms_) left_ = std::min(double(kTakenBurst), left_ + double(now_ms - last_ms_) * double(kTakenRate) / 1000.0), last_ms_ = now_ms;
        const double cost = double(std::max(size, kLeastCost));
        if (left_ < cost) return false;
        left_ -= cost;
        return true;
    }

private:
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
    bool push(std::vector<uint8_t> m)
    {
        if (queued_ + m.size() > kQueueBytes) return false;
        queued_ += m.size();
        q_.push_back(std::move(m));
        return true;
    }
    template <class F>
    void run(uint64_t now_ms, F&& send)
    {
        if (last_ms_) allowance_ = std::min<double>(double(rate_) / 4, allowance_ + double(now_ms - last_ms_) * double(rate_) / 1000.0);
        else allowance_ = double(rate_) / 10;
        last_ms_ = now_ms;
        while (!q_.empty()) {
            const double cost = double(std::max(q_.front().size(), least_));
            if (allowance_ < cost || !send(q_.front())) break; // (the transport is full: later)
            allowance_ -= cost;
            queued_ -= q_.front().size();
            q_.pop_front();
        }
    }
    size_t queued() const { return queued_; }
    void clear() { q_.clear(), queued_ = 0; }

private:
    size_t rate_, least_, queued_ = 0;
    double allowance_ = 0;
    uint64_t last_ms_ = 0;
    std::deque<std::vector<uint8_t>> q_;
};

// --- the host (a dedicated server, or a player hosting) ---------------------------------------------------------------
class Host {
public:
    static constexpr size_t kMostWant = 72; // (tile x, z, version) entries in one want
    Host(uint32_t session, Send send, size_t most_bytes = kStoreBytes) : session_(session), send_(std::move(send)), store_(most_bytes) {}

    Store& store() { return store_; }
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
        for (auto& [peer, p] : peers_) send_snow(peer, p);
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
        now_ms_ = now_ms;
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
            if (!n || !store_.put(h.x, h.z, payload, n, h.filled, &up)) return ++counts_.refused, void();
            if (up) forward(peer, h, before, store_.version(h.x, h.z), payload, n);
            // (every put, also one that raised nothing: the player knows it arrived and doesn't send it again)
            Header s;
            s.kind = Kind::stamp, s.session = session_, s.x = h.x, s.z = h.z, s.version = store_.version(h.x, h.z), s.spare = before,
            s.filled = store_.filled();
            queue(peer, p, message(s));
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
        now_ms_ = std::max(now_ms_, now_ms);
        std::vector<uint8_t> now(kBytes, 0);
        uint32_t before = 0;
        store_.get(x, z, now.data(), &before);
        std::vector<std::vector<uint8_t>> chunks;
        encode(cells, now.data(), kPayload, chunks);
        uint32_t version = store_.newest();
        if (chunks.empty() || !store_.raise(x, z, cells, uint32_t(chunks.size()))) return;
        Header h;
        h.x = x, h.z = z, h.filled = store_.filled();
        for (const auto& c : chunks) forward(~0ull, h, before, ++version, c.data(), c.size()), before = version;
    }
    // Every frame or tick: paced sending, snow every few seconds, peers gone quiet forgotten.
    void tick(uint64_t now_ms)
    {
        now_ms_ = now_ms;
        if (now_ms - settled_ms_ >= kSettleMs) settled_ms_ = now_ms, store_.settle();
        send_waiting();
        const bool snow_due = now_ms - snow_ms_ >= 5000;
        if (snow_due) snow_ms_ = now_ms;
        for (auto it = peers_.begin(); it != peers_.end();) {
            Peer& p = it->second;
            if (now_ms - p.seen_ms > kQuietMs) {
                it = peers_.erase(it);
                continue;
            }
            if (snow_due) send_snow(it->first, p);
            if (snow_due) {
                for (auto f = p.follows.begin(); f != p.follows.end();) f = now_ms - f->second > kFollowMs ? p.follows.erase(f) : std::next(f);
                for (auto f = p.sent.begin(); f != p.sent.end();) f = now_ms - f->second.second >= kResentMs ? p.sent.erase(f) : std::next(f);
            }
            p.out.run(now_ms, [&](const std::vector<uint8_t>& m) {
                const bool ok = send_(it->first, m);
                if (ok) ++counts_.out, counts_.bytes_out += m.size();
                return ok;
            });
            ++it;
        }
    }
    void leave(uint64_t peer) { peers_.erase(peer); }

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
    static constexpr size_t kTilesAhead = 32 * 1024;
    static constexpr size_t kMostWaiting = 1024; // for each player (asked for longest ago: dropped, it asks again if it is near)

private:
    struct Peer {
        uint32_t session = 0;
        uint64_t seen_ms = 0, told_ms = 0;
        SnowState told;
        Budget in;
        std::unordered_map<uint64_t, uint64_t> follows; // tiles it asked for, when
        std::unordered_map<uint64_t, std::pair<uint32_t, uint64_t>> sent; // whole tiles sent to it: version, when
        std::unordered_map<uint64_t, uint32_t> waiting; // tiles it asked for and gets in turn: the version it has
        std::deque<uint64_t> turn;                      // ... in the order it asked
        Pacer out;
    };
    void queue(uint64_t peer, Peer& p, std::vector<uint8_t> m)
    {
        if (!p.out.push(std::move(m))) ++counts_.queued_away;
        (void)peer;
    }
    void send_snow(uint64_t peer, Peer& p)
    {
        Header h;
        h.kind = Kind::snow, h.session = session_, h.filled = store_.filled();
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
            if (f != p.follows.end() && now_ms_ - f->second <= kFollowMs) queue(peer, p, m);
        }
    }
    void send_waiting()
    {
        std::vector<std::pair<uint64_t, Peer*>> who;
        for (auto& [peer, p] : peers_)
            if (!p.turn.empty()) who.push_back({peer, &p});
        if (who.empty()) return;
        std::rotate(who.begin(), who.begin() + ptrdiff_t(first_++ % who.size()), who.end()); // (another one first each tick)
        int left = kTilesPerTick;
        for (bool any = true; any && left;) {
            any = false;
            for (auto& [peer, p] : who) {
                if (left && !p->turn.empty() && p->out.queued() < kTilesAhead) any = true, left -= send_next(peer, *p);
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
    size_t first_ = 0; // who gets the first whole tile this tick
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
    Client(uint64_t host, Send send) : host_(host), send_(std::move(send)), out_(kPlayerRate, kLeastCost) {}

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
                received_.restart(), sent_.clear(), versions_.clear(), arriving_.clear();
                out_.clear(); // (meant for the old one)
                ++changes_;
            } else if (s.thaws != snow_.thaws) { // it all melted: the tracks too, everywhere
                received_.clear(), sent_.clear(), versions_.clear(), arriving_.clear();
                ++changes_, ++melts_;
            }
            snow_ = s;
            received_.set_filled(h.filled);
            return;
        }
        if (!session_ || h.session != session_) return ++counts_.refused, void();
        if (h.kind == Kind::stamp) { // our own cells made that version: had what came before it, we have it all
            if (n || !tile_in_reach(h.x, h.z)) return ++counts_.refused, void();
            if (received_.version(h.x, h.z)) { // (else it is long gone here: there is nothing to have a version of)
                uint32_t& have = versions_[tile_key(h.x, h.z)];
                if (have == h.spare) have = h.version;
            }
            const auto s = sent_.find(tile_key(h.x, h.z));
            if (s != sent_.end() && s->second.unconfirmed) --s->second.unconfirmed;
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
                if (have == h.spare) have = h.version; // (nothing missed in between; else the next want gets the whole tile)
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
        ++counts_.refused; // (a host doesn't send hello, put or want)
    }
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
        // What we pressed counts as received too: the drawing side keeps it when it leaves and comes back.
        received_.raise(x, z, cells);
        while (sent_.size() > kMostSent) {
            auto oldest = sent_.begin();
            for (auto it = sent_.begin(); it != sent_.end(); ++it)
                if (it->second.used < oldest->second.used) oldest = it;
            sent_.erase(oldest);
        }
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
    // Every frame or tick: hello until joined (and every 30 s after; at once when there is snow to tell of again, it starts or
    // stops snowing, or the last of the snow is gone), recent tiles again, paced sending.
    void tick(uint64_t now_ms)
    {
        now_ = now_ms;
        if (now_ms - settled_ms_ >= kSettleMs) {
            settled_ms_ = now_ms;
            if (received_.settle()) forget_versions();
        }
        if (session_)
            for (auto& [key, s] : sent_) {
                // (only what the host hasn't confirmed: Steam loses nothing, but a message can be refused on the way)
                if (now_ms - s.pressed_ms > kRecentMs || now_ms - s.resent_ms < kResendMs || !s.unconfirmed) continue;
                s.resent_ms = now_ms;
                std::vector<std::vector<uint8_t>> chunks;
                encode(s.cells.data(), nullptr, kPayload, chunks);
                Header h;
                h.kind = Kind::put, h.session = session_, h.x = int32_t(uint32_t(key >> 32)), h.z = int32_t(uint32_t(key)), h.filled = s.stamp;
                s.unconfirmed = 0; // (the whole tile again: what went before needn't arrive any more)
                for (const auto& c : chunks) s.unconfirmed += uint32_t(out_.push(message(h, c.data(), c.size())));
            }
        // (the report comes from the drawing thread, whose clock may be a little ahead of now_ms)
        const bool telling = telling_ && now_ms < told_ms_ + kReportMs;
        const int saying = telling ? 1 + 2 * (told_.cover > kFalls) + 4 * (told_.lying > kBareSnow) : 0;
        if (!hello_ms_ || now_ms - hello_ms_ >= (session_ && saying == said_ ? 30000u : 2000u)) {
            hello_ms_ = now_ms, said_ = saying;
            Header h;
            h.kind = Kind::hello;
            std::vector<uint8_t> told;
            if (telling) put_snow(told, told_);
            const std::vector<uint8_t> m = message(h, told.data(), told.size());
            if (send_(host_, m)) ++counts_.out, counts_.bytes_out += m.size();
        }
        out_.run(now_ms, [&](const std::vector<uint8_t>& m) {
            const bool ok = send_(host_, m);
            if (ok) ++counts_.out, counts_.bytes_out += m.size();
            return ok;
        });
    }

private:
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
    Counts counts_;
};

} // namespace xmas::share
