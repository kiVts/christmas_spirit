// Christmas Spirit: what melts the snow: water from hoses and water cannons (sea water better than any other), fires, burning
// vehicles and people, flares, hot machinery, heaters. The game's threads say where (snow_melt.cpp), the drawing thread takes it
// once a frame, the snow map lets it run and melt (GroundMap::pour). No GL here.
#pragma once
#include "snow_math.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace xmas {

// Something that lands on the snow (world metres). water: how deep it lies in the middle, metres; heat: how much snow it can
// melt there (1: about 10 cm of it). high: how far above the ground it may be and still reach it. far_too: also away from the
// camera, where how high it is over the ground isn't known.
struct MeltSpot {
    V3 at;
    float radius = 0.5f, water = 0, heat = 0, high = 0.6f;
    bool far_too = true;
};

// Something hot: how far it melts the snow, metres, and how much of it a second in the middle.
struct Hot {
    enum Kind : uint8_t { flare, fire, burning, machine, heater, kinds };
    V3 at;
    float reach = 0, heat = 0;
    Kind kind = flare;
    bool rests = false; // it lies still (a flare in the air is no use to the ground below)
};

// How far heat reaches. What is hot reaches twice as far as a small flame's glow, a heater half as far again. What burns melts
// all of the snow within which people are burnt, and in no time: the game burns them above 150 degrees, and a fire pulls the air
// (0 degrees where snow lies) towards 400 by a share that has to be more than kBurnShare for that.
constexpr float kGlow = 0.95f, kHotReach = 2 * kGlow, kHeaterReach = 1.5f * kGlow;
constexpr float kBurnShare = 150.0f / 400.0f;
constexpr float kFlareHeat = 0.35f, kMachineHeat = 0.35f, kHeaterHeat = 0.5f, kFireHeat = 8;
// A fire of a strength (0..1) and size: its share falls to nothing 5 m from its edge.
inline float fire_reach(float strength, float radius)
{
    const float burns = strength > kBurnShare ? radius + 5 * (1 - kBurnShare / strength) : 0.0f;
    return std::clamp(burns, kHotReach, 15.0f);
}
// A burning place of a vehicle: its share is 20 / d^2, d in quarters of a metre.
inline float burning_reach() { return 0.25f * std::sqrt(20 / kBurnShare); }
// Fires close together add up: heat falls with the square of the distance, so four of them reach twice as far as one. Those
// kTogether metres away don't count any more, those in between in part.
constexpr double kTogether = 8;
constexpr float kMostTogether = 4; // times as far
inline bool burns(const Hot& h) { return h.kind == Hot::flare || h.kind == Hot::fire || h.kind == Hot::burning; }
inline void add_up(std::vector<Hot>& all)
{
    constexpr size_t kMostOthers = 256;
    std::vector<float> times(all.size(), 1.0f);
    for (size_t i = 0; i < all.size(); ++i) {
        if (!burns(all[i])) continue;
        double fires = 1;
        for (size_t j = 0; j < all.size() && j < kMostOthers; ++j)
            if (j != i && burns(all[j])) fires += std::clamp(1 - len(all[j].at - all[i].at) / kTogether, 0.0, 1.0) * std::clamp(double(all[j].heat) / all[i].heat, 0.0, 1.0);
        times[i] = std::clamp(float(std::sqrt(fires)), 1.0f, kMostTogether);
    }
    for (size_t i = 0; i < all.size(); ++i) all[i].reach = std::clamp(all[i].reach * times[i], all[i].reach, std::max(all[i].reach, 15.0f));
}

class MeltQueue {
public:
    static constexpr size_t kMost = 256; // hits waiting (a frame takes kAFrame of them)
    static constexpr size_t kAFrame = 48, kHotAFrame = 64;
    static constexpr uint64_t kSaidMs = 250; // what is hot is said every tick of the game: else it stands still, or is gone
    // Sea water: this much further, and it melts twice as fast (heat: see the check of both in snow_yard.h).
    static constexpr float kSeaReach = 1.5f, kSeaHeat = 5.0f;
    // A point of a water jet hit something that isn't a vehicle. sea: the share of sea water in it.
    void hit(V3 at, float sea = 0)
    {
        if (!(std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(at.z))) return;
        std::lock_guard guard(lock_);
        ++hits_, sea_hits_ += sea > 0.5f;
        if (waiting_.size() < kMost) waiting_.push_back({at, std::clamp(sea, 0.0f, 1.0f)});
    }
    void on_vehicle()
    {
        std::lock_guard guard(lock_);
        ++vehicles_;
    }
    // What is hot now, all of it that `who` knows of: said again every tick, it takes the place of what they said before.
    void hot(const void* who, const Hot* what, size_t n, uint64_t now_ms)
    {
        std::lock_guard guard(lock_);
        changed_ = true;
        if (!n) return void(hot_.erase(who));
        Said& s = hot_[who];
        s.what.assign(what, what + n), s.ms = now_ms;
    }
    // What a jet sprays now (the share of sea water), and what it sprayed last.
    void sprays(const void* jet, float sea, uint64_t now_ms)
    {
        std::lock_guard guard(lock_);
        if (jets_.size() > 256) std::erase_if(jets_, [&](const auto& j) { return now_ms - j.second.ms > 10000; });
        if (jets_.size() < 4096 || jets_.count(jet)) jets_[jet] = {sea, now_ms};
    }
    float sea_in(const void* jet) const
    {
        std::lock_guard guard(lock_);
        const auto it = jets_.find(jet);
        return it == jets_.end() ? 0.0f : it->second.sea;
    }
    // The drawing thread, once a frame: what landed since, and the heat for this frame (dt seconds).
    void take(std::vector<MeltSpot>& out, double dt, uint64_t now_ms)
    {
        out.clear();
        std::lock_guard guard(lock_);
        const size_t n = std::min(waiting_.size(), kAFrame);
        for (size_t i = 0; i < n; ++i) {
            const Drop& d = waiting_[i];
            out.push_back({d.at, 0.55f * (1 + (kSeaReach - 1) * d.sea), 0.004f, 0.3f * (1 + (kSeaHeat - 1) * d.sea), 0.6f});
        }
        waiting_.erase(waiting_.begin(), waiting_.begin() + std::ptrdiff_t(n));
        if (std::erase_if(hot_, [&](const auto& h) { return now_ms - h.second.ms > kSaidMs; })) changed_ = true;
        if (std::exchange(changed_, false)) {
            all_.clear();
            std::fill(std::begin(now_hot_), std::end(now_hot_), size_t(0));
            for (const auto& [who, s] : hot_)
                for (const Hot& h : s.what)
                    if (std::isfinite(h.at.x) && std::isfinite(h.at.y) && std::isfinite(h.at.z) && h.reach > 0 && h.reach <= 20 && h.heat > 0) all_.push_back(h), ++now_hot_[h.kind];
            add_up(all_);
        }
        // More than a frame takes: every so many of them in turn, with the heat of all those between.
        const size_t every = (all_.size() + kHotAFrame - 1) / kHotAFrame;
        for (size_t i = every ? turn_++ % every : 0; i < all_.size(); i += every) {
            const Hot& h = all_[i];
            out.push_back({h.at, h.reach, 0, float(h.heat * double(every) * std::clamp(dt, 0.0, 0.1)), h.reach + 1, h.rests});
        }
    }
    struct Counts {
        uint64_t hits = 0, sea_hits = 0, vehicles = 0;
        size_t hot[Hot::kinds] = {}; // in the last frame
    };
    Counts counts() const
    {
        std::lock_guard guard(lock_);
        Counts c{hits_, sea_hits_, vehicles_, {}};
        std::copy(std::begin(now_hot_), std::end(now_hot_), c.hot);
        return c;
    }
    void clear()
    {
        std::lock_guard guard(lock_);
        waiting_.clear(), hot_.clear(), jets_.clear(), changed_ = true;
    }

private:
    struct Drop {
        V3 at;
        float sea = 0;
    };
    struct Said {
        std::vector<Hot> what;
        uint64_t ms = 0;
    };
    struct Sprayed {
        float sea = 0;
        uint64_t ms = 0;
    };
    mutable std::mutex lock_;
    std::vector<Drop> waiting_;
    std::unordered_map<const void*, Said> hot_;
    std::vector<Hot> all_; // of hot_, their reach added up
    bool changed_ = false; // hot_ since
    std::unordered_map<const void*, Sprayed> jets_;
    uint64_t hits_ = 0, sea_hits_ = 0, vehicles_ = 0;
    size_t now_hot_[Hot::kinds] = {}, turn_ = 0;
};

extern MeltQueue g_melting;
bool install_melting(); // the game's side; false: nothing melts the snow (logged)

} // namespace xmas
