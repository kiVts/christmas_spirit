// Christmas Spirit: northern lights. Seldom, on dark nights, everywhere, and the same for every player: when they are there and how
// they look comes from the time of day in the real world (UTC) alone, so nothing has to be sent.
#pragma once
#include "snow_render.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace xmas {

struct AuroraNow {
    float there = 0;              // 0 none .. 1, coming and going over a minute and a half
    int shape = 0;                // 0 an arc over the horizon, 1 curtains high up, 2 rays that meet overhead
    float bright = 2.4f;          // on the scale it was chosen on: 2 soft, 3 bright
    float turn = 0;               // which way it lies, radians
    float shift[2] = {};          // where in the noise it is cut from: no two alike
    float since = 0;              // seconds
};
// Quarters of an hour, each with its own chance. A night of about a quarter of an hour (the game's day of 30 minutes) touches two of
// them on the average: about one night in twenty has some.
struct AuroraTimes {
    static constexpr double kSlot = 900, kFade = 90, kChance = 0.0253;
};
inline uint64_t aurora_mix(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
// The lights of one quarter of an hour, whether or not its chance came up.
inline AuroraNow aurora_of(int64_t slot, double since)
{
    uint64_t h = aurora_mix(uint64_t(slot) ^ 0x6e6f7274686c6967ull);
    auto next = [&h] { h = aurora_mix(h); return double(h >> 11) / 9007199254740992.0; };
    AuroraNow a;
    a.shape = std::min(int(next() * 3), 2);
    a.bright = float(2.3 + 0.2 * next());
    a.turn = float(6.283185307 * next());
    a.shift[0] = float(next()), a.shift[1] = float(next());
    a.since = float(since);
    const double t = std::clamp(std::min(since, AuroraTimes::kSlot - since) / AuroraTimes::kFade, 0.0, 1.0);
    a.there = float(t * t * (3 - 2 * t));
    return a;
}
inline bool aurora_comes(int64_t slot)
{
    return double(aurora_mix(uint64_t(slot) ^ 0x6d69646e69676874ull) >> 11) / 9007199254740992.0 < AuroraTimes::kChance;
}
inline AuroraNow aurora_at(double utc) // seconds since 1970
{
    if (!(utc > 0) || utc > 1e11) return {};
    const int64_t slot = int64_t(std::floor(utc / AuroraTimes::kSlot));
    if (!aurora_comes(slot)) return {};
    return aurora_of(slot, utc - double(slot) * AuroraTimes::kSlot);
}

inline double brightness_of(const float (&c)[3]) { return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]; }
// How much of a night it is, 0..1: the sun gone and the sky dark, both.
inline double night_of(const Frame& f)
{
    auto step = [](double a, double b, double x) { const double t = std::clamp((x - a) / (b - a), 0.0, 1.0); return t * t * (3 - 2 * t); };
    const double sky = 0.5 * (brightness_of(f.sky_horizon) + brightness_of(f.sky_zenith)), sun = brightness_of(f.sun) * std::max(double(f.to_sun[1]), 0.0);
    if (!std::isfinite(sky) || !std::isfinite(sun)) return 0;
    return (1 - step(0.05, 0.13, sky)) * (1 - step(0.05, 0.30, sun));
}

class Aurora {
public:
    using Log = void (*)(const char*);
    explicit Aurora(Log log) : log_(log) {}
    bool init();
    // Onto the sky of the picture in `target` (its draw buffer set to the picture by the caller, and put back). strength 0..1.
    void draw(const Frame& f, const AuroraNow& now, double strength, const GameTarget& target, unsigned noise);

private:
    Log log_;
    bool init_ = false, ready_ = false;
    unsigned lights_ = 0, over_ = 0, vao_ = 0, fb_ = 0, small_ = 0;
    int w_ = 0, h_ = 0;
};

} // namespace xmas
