// Christmas Spirit: who plowed the snow. The host works it out by itself: tracks come from every game that sees a plow, so who
// sends them says nothing about who drove it. What does: where every vehicle was in the last minute, and who sat at its controls.
// Snow that is gone now goes to the vehicle whose way it lies in. No game, no network, no files here.
#pragma once
#include "snow_share.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <unordered_map>
#include <utility>
#include <vector>

namespace xmas::credit {

// What a body covers of the ground: a rectangle (x, z: its middle; u: the way its first side goes, half its sides) and its underside.
struct Box {
    double x = 0, z = 0, y = 0, ux = 1, uz = 0, hu = 0, hv = 0;
};
constexpr int kNobody = -1;
// A body of a vehicle now. unit: the same for all that is joined (a truck, its plow, its trailer).
struct Body {
    uint64_t key = 0;
    uint32_t unit = 0, vehicle = 0;
    int driver = kNobody;                 // a player's number
    Box box;
};
// A blade's line, as it is on the body it belongs to: its two ends, from the middle of the box and along its sides (metres).
struct Edge {
    double au = 0, av = 0, bu = 0, bv = 0;
    bool sound() const
    {
        for (double d : {au, av, bu, bv}) if (!(std::fabs(d) < 25)) return false;
        return std::hypot(bu - au, bv - av) < 16;
    }
};
// (never less than nothing: times come from more than one thread)
inline uint64_t since_then(uint64_t now, uint64_t then) { return now > then ? now - then : 0; }
// Snow someone cleared.
struct Plowed {
    int driver = kNobody;
    uint32_t vehicle = 0;
    double x = 0, y = 0, z = 0, square_metres = 0;
};

// Who of those aboard drives: whoever uses the controls the most of late. (One aboard: that one. Nobody touched anything: who got in first.)
class Drivers {
public:
    struct Seated {
        int player = kNobody;
        uint32_t vehicle = 0;
        bool steers = false;              // the seat's controls are used right now
    };
    void look(const std::vector<Seated>& seated, uint64_t ms)
    {
        for (const Seated& s : seated) {
            Aboard& a = aboard_[s.player];
            if (a.vehicle != s.vehicle || since_then(ms, a.seen) > 2000) a = {s.vehicle, 0, ms, ms};
            const double dt = double(since_then(ms, a.seen));
            a.use = a.use * std::exp2(-dt / 10000) + (s.steers ? std::max(dt, 1.0) : 0), a.seen = ms;
        }
        std::erase_if(aboard_, [&](const auto& a) { return a.second.seen != ms; });
        std::erase_if(chosen_, [&](const auto& c) { return !aboard_.count(c.second); });
    }
    // unit_of(vehicle) -> its unit. Returns the player (and the vehicle they sit in) of each unit that has one.
    template <class UnitOf>
    std::unordered_map<uint32_t, std::pair<int, uint32_t>> of_units(UnitOf&& unit_of)
    {
        std::unordered_map<uint32_t, std::pair<int, uint32_t>> out;
        std::map<uint32_t, std::vector<int>> units;
        for (const auto& [player, a] : aboard_) units[unit_of(a.vehicle)].push_back(player);
        for (const auto& [unit, players] : units) {
            int best = players[0];
            for (int p : players) {
                const Aboard &a = aboard_[p], &b = aboard_[best];
                if (a.use != b.use ? a.use > b.use : a.since < b.since) best = p;
            }
            // Whoever drives stays it when they take their hands off on a straight, also while somebody plays with the keys.
            const auto now = chosen_.find(unit);
            if (now != chosen_.end() && std::count(players.begin(), players.end(), now->second) && aboard_[best].use < aboard_[now->second].use * 1.5 + 1500) best = now->second;
            if (aboard_[best].use > 0) chosen_[unit] = best;
            out[unit] = {best, aboard_[best].vehicle};
        }
        return out;
    }

private:
    struct Aboard {
        uint32_t vehicle = 0;
        double use = 0;                   // how much of the last seconds (ms)
        uint64_t since = 0, seen = 0;
    };
    std::map<int, Aboard> aboard_;
    std::unordered_map<uint32_t, int> chosen_;
};

// What each script that asks has still to be told: put together by driver, vehicle and place (36 m), or, where that would be too many, by driver and vehicle.
class Ledger {
public:
    static constexpr size_t kMost = 900;                // entries
    static constexpr uint64_t kForgetMs = 6 * 3600000; // a script that didn't ask for so long
    void add(const std::vector<Plowed>& all)
    {
        for (auto& [script, a] : askers_) {
            for (const Plowed& e : all) put(a, e);
            if (a.sums.size() <= kMost) continue;
            a.coarse = true;
            const auto sums = std::exchange(a.sums, {});
            for (const auto& [key, s] : sums) put(a, s);
        }
    }
    // The first time a script asks: nothing yet, it counts from then on.
    std::vector<Plowed> ask(uint64_t script, uint64_t ms)
    {
        std::erase_if(askers_, [&](const auto& a) { return since_then(ms, a.second.ms) > kForgetMs; });
        Asker& a = askers_[script];
        a.ms = ms, a.coarse = false;
        std::vector<Plowed> out;
        for (const auto& [key, s] : std::exchange(a.sums, {})) out.push_back(s);
        return out;
    }
    void clear() { for (auto& [script, a] : askers_) a.sums.clear(), a.coarse = false; }

private:
    using Key = std::array<long long, 4>;
    struct Asker {
        std::map<Key, Plowed> sums;
        uint64_t ms = 0;
        bool coarse = false;
    };
    static void put(Asker& a, const Plowed& e)
    {
        const Key key = {e.driver, e.vehicle, a.coarse ? 0 : (long long)std::floor(e.x / 36), a.coarse ? 0 : (long long)std::floor(e.z / 36)};
        const auto [it, fresh] = a.sums.emplace(key, e);
        if (fresh) return;
        Plowed& s = it->second;
        const double all = s.square_metres + e.square_metres, part = all > 0 ? e.square_metres / all : 0;
        s.x += (e.x - s.x) * part, s.y += (e.y - s.y) * part, s.z += (e.z - s.z) * part, s.square_metres = all;
    }
    std::map<uint64_t, Asker> askers_;
};

// Who cleared it. The games that see a blade at work say whose it is and where on the vehicle (they draw it; the host only knows boxes): the snow
// under its way is that vehicle's, and the first one's: behind it nothing was left. Where nobody says (games from before 0.3.5), it is worked out from
// what each vehicle leaves behind. What counts for one: snow gone that only it drove over; what counts against it: snow it drove over that still
// lies there. Where several were, it was the first of those that clear.
class Credit {
public:
    static constexpr uint64_t kKeepMs = 60000;    // how long a vehicle's way is remembered
    static constexpr uint64_t kSoonMs = 45000;    // cleared snow is told of within this, or it is nobody's
    static constexpr uint64_t kTogetherMs = 1000; // news is judged so much later, with what came about the places around
    static constexpr double kBeside = 0.3;        // metres: snow beside a blade that went with it
    static constexpr double kAround = 2.5;        // metres: a blade drawn bigger than it is (parts edited by hand) reaches this far
    static constexpr uint8_t kPacked = 153;       // what wheels, feet and tank tracks press at most (0.6)
    static constexpr uint8_t kCleared = 204;      // from here on it was pushed away
    static constexpr uint8_t kMelted = 240;       // (in the second byte as well: it melted)

    static constexpr int kSide = 4, kBlocks = share::kTile / kSide; // looked at in squares of 14 cm
    struct Block {                        // snow that is gone: its middle, how much, when it was told of
        double x, z, area;
        uint64_t ms;
        int32_t ix, iz;                   // its square, counted through the world
    };
    struct Told {
        uint64_t from;
        int32_t x, z;
        uint64_t ms;
        std::vector<Block> blocks;
        std::bitset<size_t(kBlocks) * kBlocks> snow; // where it still lies
    };

    // Every vehicle's bodies, ten times a second.
    void seen(const std::vector<Body>& bodies, uint64_t ms)
    {
        for (const Body& b : bodies) {
            std::deque<Pose>& way = ways_[b.key];
            if (!way.empty()) {
                Pose& last = way.back();
                const double gone = std::hypot(b.box.x - last.box.x, b.box.z - last.box.z);
                const bool followed = since_then(ms, last.until) < 1000 && gone < 15; // (else it was somewhere else in between)
                if (followed) last.until = ms;
                if (followed && gone < 0.3 && std::fabs(b.box.ux * last.box.uz - b.box.uz * last.box.ux) < 0.05 && std::fabs(b.box.y - last.box.y) < 0.3 &&
                    b.driver == last.driver && b.unit == last.unit && b.vehicle == last.vehicle) continue;
                const Pose next{b.box, followed ? last.box.x : b.box.x, followed ? last.box.z : b.box.z, ms, ms, b.unit, b.vehicle, b.driver, last.moved || gone >= 0.3, std::hypot(b.box.hu, b.box.hv) + (followed ? gone : 0)};
                way.push_back(next);
            } else {
                way.push_back({b.box, b.box.x, b.box.z, ms, ms, b.unit, b.vehicle, b.driver, false, std::hypot(b.box.hu, b.box.hv)});
            }
        }
        judge(ms);
        if (since_then(ms, tidied_) < 1000) return;
        tidied_ = ms;
        for (auto it = ways_.begin(); it != ways_.end();) {
            while (!it->second.empty() && since_then(ms, it->second.front().until) > kKeepMs) it->second.pop_front();
            it = it->second.empty() ? ways_.erase(it) : std::next(it);
        }
        std::erase_if(known_, [&](const auto& k) { return since_then(ms, k.second.ms) > 1800000; });
        std::erase_if(works_, [&](const auto& w) { return since_then(ms, w.second.back().ms) > kKeepMs; });
        std::erase_if(looked_, [&](const auto& l) { return since_then(ms, l.second) > kKeepMs; });
    }

    // A game says this body (its number as in seen()) has a blade at work, there on it.
    void works(uint64_t key, const Edge& edge, uint64_t ms)
    {
        if (!edge.sound() || !ways_.count(key)) return;
        std::deque<Work>& w = works_[key];
        w.push_back({ms, edge});
        while (since_then(ms, w.front().ms) > kKeepMs || w.size() > 1200) w.pop_front();
    }

    // A tile of the tracks went up by what `from` sent: its cells before and after (kBytes each).
    static Told told_of(uint64_t from, int32_t tx, int32_t tz, const uint8_t* before, const uint8_t* after, uint64_t ms)
    {
        using namespace share;
        Told told{from, tx, tz, ms, {}, {}};
        for (int bz = 0; bz < kBlocks; ++bz)
            for (int bx = 0; bx < kBlocks; ++bx) {
                double much = 0, mx = 0, mz = 0;
                int bare = 0;
                for (int j = 0; j < kSide; ++j) {
                    const size_t row = (size_t(bz * kSide + j) * kTile + size_t(bx * kSide)) * 2;
                    for (int i = 0; i < kSide; ++i) {
                        const uint8_t was = before[row + 2 * i], now = after[row + 2 * i];
                        bare += now >= kCleared;
                        if (now < kCleared || now <= was || after[row + 2 * i + 1] >= kMelted) continue;
                        const double g = std::min(1.0, double(now - std::max(was, kPacked)) / (255 - kPacked)); // (snowed over a little: that much less)
                        much += g, mx += g * (i + 0.5), mz += g * (j + 0.5);
                    }
                }
                told.snow[size_t(bz) * kBlocks + size_t(bx)] = !bare;
                if (much > 0) told.blocks.push_back({(double(tx) * kTile + bx * kSide + mx / much) * kCellMetres, (double(tz) * kTile + bz * kSide + mz / much) * kCellMetres, much * kCellMetres * kCellMetres, ms, tx * kBlocks + bx, tz * kBlocks + bz});
            }
        return told;
    }
    void add(Told&& told)
    {
        if (!told.blocks.empty()) told_.push_back(std::move(told));
        if (told_.size() > 2000) judge(told_.back().ms, true);
    }

    // What was found out since the last time.
    std::vector<Plowed> take() { return std::exchange(events_, {}); }
    // Another world: nobody has been anywhere.
    void clear() { ways_.clear(), known_.clear(), told_.clear(), looked_.clear(), works_.clear(); }
    double somebody() const { return somebody_; } // square metres credited, and not (for the log)
    double nobody() const { return nobody_; }

private:
    static constexpr double kReachStep = 0.1, kSurely = 0.7, kHardly = 0.25;
    struct Pose {                         // it went from there to here, and stood here
        Box box;
        double from_x, from_z;
        uint64_t since, until;
        uint32_t unit, vehicle;
        int driver;
        bool moved;                       // (what never moved is parked)
        double span;                      // nothing it passed over is farther from where it is
    };
    struct Work {
        uint64_t ms;
        Edge edge;
    };
    struct Pass {                         // a blade's way from one look to the next
        Pose way;                         // (its box: the blade, a hand thick)
        double reach2;                    // from where it came to, squared: farther than that it is nowhere near
    };
    struct Candidate {
        uint32_t unit = 0;
        const Pose* pose = nullptr;       // when it was there first
        double away = 0;                  // from its way, metres
    };
    struct Known {                        // of a unit, lately
        double gone = 0, left = 0;        // square metres only it drove over that are gone, those it drove over that aren't
        uint64_t ms = 0;
        std::array<double, size_t(kAround / kReachStep) + 2> reach{}; // how far from its boxes what it clears is
        void fade(double by) { gone *= by, left *= by; }
        void count(double m2, bool is_gone, uint64_t now)
        {
            fade(std::exp2(-m2 / 20 - double(since_then(now, ms)) / 15000)), ms = now;
            (is_gone ? gone : left) += m2;
        }
        // How likely it clears what it drives over (nothing known: half).
        double clears(uint64_t now) const
        {
            const double f = std::exp2(-double(since_then(now, ms)) / 15000);
            return (gone * f + 0.5) / ((gone + left) * f + 1);
        }
    };
    double clears(uint32_t unit, uint64_t ms) const { const Known* const k = known(unit); return k ? k->clears(ms) : 0.5; }

    const Known* known(uint32_t unit) const { const auto k = known_.find(unit); return k == known_.end() ? nullptr : &k->second; }
    double reach(uint32_t unit) const
    {
        const Known* const k = known(unit);
        double all = 0, beyond = 0;
        if (k) for (double r : k->reach) all += r;
        if (all < 5) return 0.15;
        for (size_t i = k->reach.size(); i-- > 1;)
            if ((beyond += k->reach[i]) > all * 0.03) return std::max(0.15, double(i) * kReachStep);
        return 0.15;
    }
    // How far a place is from all that a body passed over from one look to the next (inside by `in`: 0).
    static double away_from(const Pose& p, double x, double z, double in = 0)
    {
        const double dx = p.box.x - p.from_x, dz = p.box.z - p.from_z, d2 = dx * dx + dz * dz, px = x - p.from_x, pz = z - p.from_z;
        const double vx = -p.box.uz, vz = p.box.ux, hu = p.box.hu - in, hv = p.box.hv - std::min(in, p.box.hv);
        if (hu <= 0) return 1e9;
        double best = std::numeric_limits<double>::max();
        const auto look = [&](double s) {
            s = std::clamp(s, 0.0, 1.0);
            const double rx = px - dx * s, rz = pz - dz * s;
            best = std::min(best, std::hypot(std::max(std::fabs(rx * p.box.ux + rz * p.box.uz) - hu, 0.0), std::max(std::fabs(rx * vx + rz * vz) - hv, 0.0)));
        };
        look(1);
        if (d2 < 1e-6 || best <= 0) return best;
        look((px * dx + pz * dz) / d2);
        // (a thin blade, moving across itself or askew)
        if (const double u = dx * p.box.ux + dz * p.box.uz; std::fabs(u) > 1e-3) look((px * p.box.ux + pz * p.box.uz) / u);
        if (const double v = dx * vx + dz * vz; std::fabs(v) > 1e-3) look((px * vx + pz * vz) / v);
        return best;
    }
    // Every unit that was here of late: how near, and when first.
    static std::vector<Candidate> candidates(const std::vector<const Pose*>& poses, const Block& b)
    {
        std::vector<Candidate> out;
        for (const Pose* p : poses) {
            if (p->since > b.ms || since_then(b.ms, p->until) > kSoonMs) continue;
            const double dx = p->box.x - b.x, dz = p->box.z - b.z, far_ = p->span + kAround;
            if (dx * dx + dz * dz > far_ * far_) continue;
            const double away = away_from(*p, b.x, b.z);
            if (away > kAround) continue;
            Candidate* c = nullptr;
            for (Candidate& o : out) if (o.unit == p->unit) c = &o;
            if (!c) out.push_back({p->unit, p, away});
            else if (away < c->away - 0.05 || (away < c->away + 0.05 && p->since < c->pose->since)) *c = {p->unit, p, away};
        }
        return out;
    }

    // The way of a blade, where somebody saw it at work about when its body was there, as far as that can have got here.
    bool passed(uint64_t key, const Pose& p, uint64_t until, Pass& out) const
    {
        const auto w = works_.find(key);
        if (w == works_.end()) return false;
        const auto t = std::lower_bound(w->second.begin(), w->second.end(), since_then(p.since, 300), [](const Work& a, uint64_t ms) { return a.ms < ms; });
        if (t == w->second.end() || t->ms > until + 400) return false;
        const Edge& e = t->edge;
        const double ux = p.box.ux, uz = p.box.uz, long_ = std::hypot(e.bu - e.au, e.bv - e.av), mu = (e.au + e.bu) / 2, mv = (e.av + e.bv) / 2;
        const double du = long_ > 0.01 ? (e.bu - e.au) / long_ : 1, dv = long_ > 0.01 ? (e.bv - e.av) / long_ : 0;
        out.way = p;
        const double ox = mu * ux - mv * uz, oz = mu * uz + mv * ux;
        out.way.box = {p.box.x + ox, p.box.z + oz, p.box.y, du * ux - dv * uz, du * uz + dv * ux, long_ / 2, 0.1};
        out.way.from_x += ox, out.way.from_z += oz;
        const double far_ = std::hypot(p.box.x - p.from_x, p.box.z - p.from_z) + long_ / 2 + kBeside + 0.2;
        out.reach2 = far_ * far_;
        return true;
    }
    // Whose blade it was: the first that went over it; else, close beside one, the nearest one's.
    static const Pose* under_a_blade(const std::vector<Pass>& passes, const Block& b)
    {
        const Pass* first = nullptr;
        const Pass* near_one = nullptr;
        double nearest = kBeside;
        for (const Pass& p : passes) {
            if (p.way.since > b.ms) continue;
            const double dx = p.way.box.x - b.x, dz = p.way.box.z - b.z;
            if (dx * dx + dz * dz > p.reach2) continue;
            const double away = away_from(p.way, b.x, b.z);
            if (away <= 0.04) { if (!first || p.way.since < first->way.since) first = &p; }
            else if (away < nearest) nearest = away, near_one = &p;
        }
        return first ? &first->way : near_one ? &near_one->way : nullptr;
    }
    // Not who flew over somebody else (nor who drove on a bridge over the snow, where the one under it is known not to clear any).
    void on_the_ground(std::vector<Candidate>& who, uint64_t ms) const
    {
        double lowest = 1e9;
        for (const Candidate& c : who)
            if (clears(c.unit, ms) > kHardly) lowest = std::min(lowest, c.pose->box.y);
        std::erase_if(who, [&](const Candidate& c) { return c.pose->box.y > lowest + 4; });
    }

    // Judges what is due.
    void judge(uint64_t ms, bool at_once = false)
    {
        while (!told_.empty() && (at_once || since_then(ms, told_.front().ms) >= kTogetherMs)) {
            // The first one and all that lies around it, one tile to the next, from the same game.
            std::vector<Told> group;
            group.push_back(std::move(told_.front())), told_.pop_front();
            for (size_t i = 0; i < group.size() && group.size() < 64; ++i)
                for (auto it = told_.begin(); it != told_.end();)
                    if (it->from == group[0].from && std::abs(it->x - group[i].x) <= 1 && std::abs(it->z - group[i].z) <= 1) group.push_back(std::move(*it)), it = told_.erase(it);
                    else ++it;
            judge(group, ms);
        }
    }
    void judge(const std::vector<Told>& group, uint64_t ms)
    {
        using namespace share;
        std::vector<Block> blocks;
        std::vector<std::vector<Candidate>> who;
        struct Share { double area = 0, x = 0, z = 0, y = 0; };
        std::map<std::pair<int, uint32_t>, Share> shares;
        const auto give = [&](const Pose& p, const Block& b) {
            Share& s = shares[{p.driver, p.vehicle}];
            s.area += b.area, s.x += b.x * b.area, s.z += b.z * b.area, s.y += p.box.y * b.area;
        };
        for (const Told& tile : group) {
            // Which of all ways lead past here.
            const double cx = (tile.x + 0.5) * kTileMetres, cz = (tile.z + 0.5) * kTileMetres;
            std::vector<const Pose*> near_ones;
            std::vector<Pass> passes;
            for (const auto& [key, way] : ways_)
                for (const Pose& p : way)
                    if (p.moved && p.since <= tile.ms && since_then(tile.ms, p.until) <= kSoonMs &&
                        std::hypot(p.box.x - cx, p.box.z - cz) < kTileMetres * 0.71 + kAround + p.span) {
                        near_ones.push_back(&p);
                        if (Pass pass; passed(key, p, tile.ms, pass)) passes.push_back(pass);
                    }
            uint64_t newest = 0;                   // what was driven over until then is told of here
            for (const Block& b : tile.blocks) {
                if (const Pose* const p = under_a_blade(passes, b)) { give(*p, b); continue; }
                blocks.push_back(b), who.push_back(candidates(near_ones, b));
                // (whose blade is known cleared what is under that, so this is somebody else's, if anybody else was here)
                const auto known_one = [&](const Candidate& c) { return std::any_of(passes.begin(), passes.end(), [&](const Pass& p) { return p.way.unit == c.unit; }); };
                if (!passes.empty() && !std::all_of(who.back().begin(), who.back().end(), known_one)) std::erase_if(who.back(), known_one);
                on_the_ground(who.back(), ms);
                uint64_t first = 0;
                for (const Candidate& c : who.back()) if (c.away < 0.3 && (!first || c.pose->since < first)) first = c.pose->since;
                newest = std::max(newest, first);
            }
            // Snow that lies there still, and who drove over it.
            uint64_t& before = looked_[uint64_t(uint32_t(tile.x)) << 32 | uint32_t(tile.z)];
            if (newest > before + 200) {
                std::map<uint32_t, double> left;
                for (int z = 0; z < kBlocks; z += 4)
                    for (int x = 0; x < kBlocks; x += 4) {
                        if (!tile.snow[size_t(z) * kBlocks + size_t(x)]) continue;
                        const double px = (double(tile.x) * kTile + (x + 0.5) * kSide) * kCellMetres, pz = (double(tile.z) * kTile + (z + 0.5) * kSide) * kCellMetres;
                        std::vector<uint32_t> units;
                        for (const Pose* p : near_ones)
                            if (p->since > before && p->since + 200 < newest && !std::count(units.begin(), units.end(), p->unit) && away_from(*p, px, pz, 0.3) <= 0) units.push_back(p->unit), left[p->unit] += 16 * kSide * kSide * kCellMetres * kCellMetres;
                    }
                for (const auto& [unit, m2] : left) known_[unit].count(m2, false, ms);
                before = newest;
            }
        }
        // Where a good part of a patch lies where nobody was, all of it is news from long ago (a player who was away tells of a road plowed
        // before). Whoever drives there now didn't do it.
        const std::vector<char> old = old_patches(blocks, who);
        // Snow gone where only one was: it clears. That tells as well how far beyond its box a blade reaches.
        std::map<uint32_t, std::array<double, 2>> only; // in its way, beside it
        std::vector<int> alone(blocks.size(), -1);
        for (size_t i = 0; i < blocks.size(); ++i) {
            if (old[i]) continue;
            // (the nearest, and how far beyond the others' reach it is)
            int best = -1;
            for (size_t c = 0; c < who[i].size(); ++c) if (best < 0 || who[i][c].away < who[i][size_t(best)].away) best = int(c);
            if (best < 0) continue;
            const Candidate& c = who[i][size_t(best)];
            const bool in = c.away <= reach(c.unit) + 0.05;
            double next = 1e9;
            for (const Candidate& o : who[i]) if (&o != &c) next = std::min(next, o.away - reach(o.unit) + 0.15);
            if (next < (in ? 0.2 : c.away + 1)) continue;
            alone[i] = best, only[c.unit][in ? 0 : 1] += blocks[i].area;
        }
        for (const auto& [unit, m2] : only) {
            if (m2[0] < m2[1]) continue;           // (mostly beside it: that was somebody else)
            Known& k = known_[unit];
            k.count(m2[0] + m2[1], true, ms);
            for (double& r : k.reach) r *= std::exp2(-(m2[0] + m2[1]) / 200);
            for (size_t i = 0; i < blocks.size(); ++i)
                if (alone[i] >= 0 && who[i][size_t(alone[i])].unit == unit) {
                    const Candidate& c = who[i][size_t(alone[i])];
                    k.reach[std::min(size_t(c.away / kReachStep + 0.9), k.reach.size() - 1)] += blocks[i].area;
                }
        }

        for (size_t i = 0; i < blocks.size(); ++i) {
            const Candidate* c = choose(who[i], old[i], ms);
            if (!c) { nobody_ += blocks[i].area; continue; }
            give(*c->pose, blocks[i]);
        }
        for (const auto& [to, s] : shares) {
            events_.push_back({to.first, to.second, s.x / s.area, s.y / s.area, s.z / s.area, s.area});
            somebody_ += s.area;
        }
    }

    static std::vector<char> old_patches(const std::vector<Block>& blocks, const std::vector<std::vector<Candidate>>& who)
    {
        std::vector<char> old(blocks.size(), 0), seen(blocks.size(), 0);
        std::unordered_multimap<uint64_t, uint32_t> at;
        const auto key = [](int32_t x, int32_t z) { return uint64_t(uint32_t(x)) << 32 | uint32_t(z); };
        for (uint32_t i = 0; i < blocks.size(); ++i) at.emplace(key(blocks[i].ix, blocks[i].iz), i);
        std::vector<uint32_t> patch;
        for (uint32_t i = 0; i < blocks.size(); ++i) {
            if (seen[i]) continue;
            patch.assign(1, i), seen[i] = 1;
            double all = 0, nowhere = 0;
            for (size_t n = 0; n < patch.size(); ++n) {
                const Block& b = blocks[patch[n]];
                all += b.area, nowhere += who[patch[n]].empty() ? b.area : 0;
                for (int dz = -1; dz <= 1; ++dz)
                    for (int dx = -1; dx <= 1; ++dx)
                        for (auto [o, end] = at.equal_range(key(b.ix + dx, b.iz + dz)); o != end; ++o)
                            if (!seen[o->second]) seen[o->second] = 1, patch.push_back(o->second);
            }
            if (nowhere > all * 0.25) for (uint32_t n : patch) old[n] = 1;
        }
        return old;
    }

    const Candidate* choose(std::vector<Candidate>& who, bool old, uint64_t ms) const
    {
        const auto drop = [&](auto&& which) { std::erase_if(who, which); };
        const auto in = [&](const Candidate& c) { return c.away <= reach(c.unit) + 0.05; };
        double here = 0, most = 0;
        for (const Candidate& c : who) if (in(c)) here = std::max(here, clears(c.unit, ms));
        // Old news is only believed of who is at it. Beside someone's way: theirs if they surely clear and nobody here does, or nobody was here.
        drop([&](const Candidate& c) {
            const double k = clears(c.unit, ms);
            return k < (old ? kSurely : 0.1) || (!in(c) && here > 0 && (k < kSurely || here > 0.6 * k));
        });
        for (const Candidate& c : who) most = std::max(most, clears(c.unit, ms));
        drop([&](const Candidate& c) { return clears(c.unit, ms) < 0.7 * most; });
        const bool on_it = std::any_of(who.begin(), who.end(), [](const Candidate& c) { return c.away <= 0.05; });
        if (on_it) drop([](const Candidate& c) { return c.away > 0.05; });
        // The same to all appearances: who came first, for behind that one there is nothing left.
        const Candidate* best = nullptr;
        for (const Candidate& c : who) {
            if (!best) { best = &c; continue; }
            if (!on_it && std::fabs(c.away - best->away) > 0.1) { if (c.away < best->away) best = &c; continue; }
            if (c.pose->since < best->pose->since) best = &c;
        }
        return best;
    }

    std::unordered_map<uint64_t, std::deque<Pose>> ways_;
    std::unordered_map<uint32_t, Known> known_;
    std::unordered_map<uint64_t, uint64_t> looked_; // tile -> until when what was driven over there was looked at
    std::unordered_map<uint64_t, std::deque<Work>> works_; // body -> its blade, as somebody saw it
    std::deque<Told> told_;
    std::vector<Plowed> events_;
    uint64_t tidied_ = 0;
    double somebody_ = 0, nobody_ = 0;
};

} // namespace xmas::credit
