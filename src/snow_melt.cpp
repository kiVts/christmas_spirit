// Christmas Spirit: where water and heat meet the snow, from the game (see snow_melt.h).
#include "snow_melt.h"

#include "game.h"
#include "hooks.h"
#include "log.h"

#include <windows.h>
#include <cstring>
#include <utility>

namespace xmas {
MeltQueue g_melting;

namespace {
using U = uint64_t;
// Steps every water jet of a list (hoses, fluid cannons and nozzles): a vehicle's own, or the world's. Vehicles may be stepped
// on several threads.
constexpr uintptr_t kJetStep = 0x140301940;
// Steps the list of flares (and glow sticks, kept beside them: those are cold).
constexpr uintptr_t kFlareStep = 0x14030b9a0;
// Steps the world's fires and its heaters (boilers and reactors are among them).
constexpr uintptr_t kHeatStep = 0x1404eeaa0;
// Steps what burns in one body of a vehicle. On several threads, as the jets.
constexpr uintptr_t kBodyFire = 0x140491320;
// What a jet sprays: the nozzle takes liquid out of a tank, then gives the jet its next point, at once and on one thread.
constexpr uintptr_t kMoveLiquid = 0x1402ec710, kSpray = 0x140300b80;
// A character's tick: an extinguisher sprays without taking anything out of a tank.
constexpr uintptr_t kCharacter = 0x14076ded0;
// The ray the jets use: physics, from and to, the place hit, what was hit, two masks.
constexpr uintptr_t kRay = 0x1401a4160;
using JetStep_t = U(__fastcall*)(uint8_t*, void*, void*, U);
using FlareStep_t = U(__fastcall*)(uint8_t*, U, U, U);
using Ray_t = char(__fastcall*)(void*, const double*, double*, uint8_t**, int, int);
using HeatStep_t = U(__fastcall*)(uint8_t*, void*, void*, void*, void*);
using BodyFire_t = U(__fastcall*)(uint8_t*, void*, void*, const uint8_t*, const uint8_t*, void*, void*, void*, void*, uint32_t, uint32_t);
using MoveLiquid_t = void(__fastcall*)(uint8_t*, void*, float, float, char, char, uint32_t, void*);
using Spray_t = void(__fastcall*)(uint8_t*, const double*, const float*, float, uint8_t, const uint32_t*);
using Character_t = U(__fastcall*)(void*, void*, void*, void*, void*, void*);
JetStep_t g_orig_jets = nullptr;
FlareStep_t g_orig_flares = nullptr;
Ray_t g_ray = nullptr;
HeatStep_t g_orig_heat = nullptr;
BodyFire_t g_orig_body_fire = nullptr;
MoveLiquid_t g_orig_move = nullptr;
Spray_t g_orig_spray = nullptr;
Character_t g_orig_character = nullptr;

template <typename T>
T at(const uint8_t* p, size_t offset)
{
    T v;
    std::memcpy(&v, p + offset, sizeof v);
    return v;
}

// The game's ring: items, room, first, count.
struct Ring {
    uint8_t* items;
    uint32_t room, first, count;
    explicit Ring(const uint8_t* p) : items(at<uint8_t*>(p, 0)), room(at<uint32_t>(p, 8)), first(at<uint32_t>(p, 12)), count(at<uint32_t>(p, 16)) {}
    bool good(uint32_t most) const { return items && room && count <= room && count <= most; }
    uint32_t index(uint32_t i) const { return uint32_t((uint64_t(first) + i) % room); }
};

constexpr size_t kPoint = 0x48, kPointSpeed = 0x18, kPointState = 0x24;
struct Flying {
    const uint8_t* jet;
    double from[3], to[3]; // the ray the game casts for this point in this step; a point that hits is put at its end
};
constexpr int kMostFlying = 512;
struct Seen {
    Flying points[kMostFlying];
    int count = 0;
};

template <typename F>
void each_point(const uint8_t* list, F&& f)
{
    const Ring jets(list);
    if (!jets.good(4096)) return;
    for (uint32_t j = 0; j < jets.count; ++j) {
        const uint8_t* jet = at<const uint8_t*>(jets.items, size_t(jets.index(j)) * 8);
        if (!jet || !jet[0x19]) continue; // (0: this jet goes through everything)
        const Ring points(jet);
        if (!points.good(65536)) continue;
        for (uint32_t i = 0; i < points.count; ++i)
            if (!f(jet, points.items + size_t(points.index(i)) * kPoint)) return;
    }
}

void look_before(const uint8_t* list, Seen& seen)
{
    __try {
        each_point(list, [&](const uint8_t* jet, const uint8_t* p) {
            if (at<int>(p, kPointState) != 1) return true;
            Flying& f = seen.points[seen.count];
            f.jet = jet;
            for (int k = 0; k < 3; ++k) f.from[k] = at<double>(p, size_t(k) * 8), f.to[k] = f.from[k] + double(at<float>(p, kPointSpeed + size_t(k) * 4) * 4.0f);
            return ++seen.count < kMostFlying;
        });
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        seen.count = 0;
    }
}

// Those that hit in this step: at the end of the ray they were cast along, to the last bit.
void look_after(const uint8_t* list, void* physics, const Seen& seen)
{
    __try {
        each_point(list, [&](const uint8_t*, const uint8_t* p) {
            if (at<int>(p, kPointState) != 2) return true;
            const double where[3] = {at<double>(p, 0), at<double>(p, 8), at<double>(p, 16)};
            for (int i = 0; i < seen.count; ++i) {
                const Flying& f = seen.points[i];
                if (std::memcmp(f.to, where, sizeof where) != 0) continue;
                double place[3] = {};
                uint8_t* object = nullptr;
                if (g_ray(physics, f.from, place, &object, 0x7f, 0xff) && object) {
                    const int* kind = at<const int*>(object, 0xc0);
                    if (kind && *kind == 1) g_melting.on_vehicle();
                    else g_melting.hit({place[0], place[1], place[2]}, g_melting.sea_in(f.jet));
                }
                break;
            }
            return true;
        });
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

U __fastcall jets_detour(uint8_t* list, void* physics, void* hits, U d)
{
    if (!list || !at<uint32_t>(list, 16)) return g_orig_jets(list, physics, hits, d);
    static thread_local Seen seen;
    seen.count = 0;
    look_before(list, seen);
    const U r = g_orig_jets(list, physics, hits, d);
    if (seen.count) look_after(list, physics, seen);
    return r;
}

// Who says what is hot (see MeltQueue::hot; a body's fire says it for itself).
const char kFlares[1] = {}, kSources[1] = {};

struct Burning {
    double at[3];
    const void* flare;
};
int burning(const uint8_t* list, Burning* out, int most)
{
    int n = 0;
    __try {
        const Ring flares(list);
        if (!flares.good(65536)) return 0;
        for (uint32_t i = 0; i < flares.count && n < most; ++i) {
            const uint8_t* held = at<const uint8_t*>(flares.items, size_t(flares.index(i)) * 8);
            const uint8_t* flare = held ? at<const uint8_t*>(held, 0) : nullptr;
            if (!flare || at<int>(flare, 0) != 3) continue; // 2: just fired, 3: burning, 4: burnt out
            out[n].flare = flare;
            std::memcpy(out[n++].at, flare + 8, 24);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return n;
}

U __fastcall flares_detour(uint8_t* list, U b, U c, U d)
{
    const U r = g_orig_flares(list, b, c, d);
    Burning found[64];
    const int n = list ? burning(list, found, 64) : 0;
    // Those that lie still since the last tick.
    static std::mutex lock;
    static std::vector<Burning> before;
    Hot now[64];
    std::lock_guard guard(lock);
    for (int i = 0; i < n; ++i) {
        const double* p = found[i].at;
        now[i] = {{p[0], p[1], p[2]}, kHotReach, kFlareHeat, Hot::flare, false};
        for (const Burning& b4 : before)
            if (b4.flare == found[i].flare) now[i].rests = std::fabs(b4.at[0] - p[0]) + std::fabs(b4.at[1] - p[1]) + std::fabs(b4.at[2] - p[2]) < 0.01;
    }
    before.assign(found, found + n);
    g_melting.hot(kFlares, now, size_t(n), GetTickCount64());
    return r;
}

// The world's fires and heaters.
constexpr int kMostSources = 96;
int sources(const uint8_t* heat, Hot* out, int most)
{
    int n = 0;
    __try {
        const Ring fires(heat + 8);
        for (uint32_t i = 0; fires.good(4096) && i < fires.count && n < most; ++i) {
            const uint8_t* held = at<const uint8_t*>(fires.items, size_t(fires.index(i)) * 8);
            const uint8_t* fire = held ? at<const uint8_t*>(held, 0) : nullptr;
            const float strength = fire ? std::fmin(at<float>(fire, 0), 1.0f) : 0.0f, size = fire ? at<float>(fire, 4) : 0.0f;
            if (!(strength > 0.02f) || !(size >= 0)) continue;
            Hot& h = out[n++];
            h.at = {at<double>(fire, 0x40), at<double>(fire, 0x48), at<double>(fire, 0x50)};
            h.reach = fire_reach(strength, size), h.heat = kFireHeat * strength, h.kind = Hot::fire, h.rests = false;
        }
        const Ring heaters(heat + 0x20);
        for (uint32_t i = 0; heaters.good(65536) && i < heaters.count && n < most; ++i) {
            const uint8_t* held = at<const uint8_t*>(heaters.items, size_t(heaters.index(i)) * 8);
            const uint8_t* source = held ? at<const uint8_t*>(held, 0) : nullptr;
            if (!source || source[0]) continue; // (a heated room of a building: there is no snow in it)
            const float level = std::fmin(at<float>(source, 0x114), 1.0f), degrees = at<float>(source, 0x118), size = at<float>(source, 0x108);
            if (!(level > 0.02f) || !(degrees > 0)) continue;
            const bool heater = degrees == 40 && size > 0.69f && size < 0.71f; // (boilers and reactors: as hot as they are)
            Hot& h = out[n++];
            h.at = {at<double>(source, 0x68), at<double>(source, 0x70), at<double>(source, 0x78)};
            h.reach = heater ? kHeaterReach : kHotReach + std::clamp(size, 0.0f, 5.0f);
            h.heat = heater ? kHeaterHeat * level : kMachineHeat * level * std::clamp(degrees / 40, 0.0f, 3.0f);
            h.kind = heater ? Hot::heater : Hot::machine, h.rests = false;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return n;
}

U __fastcall heat_detour(uint8_t* heat, void* b, void* c, void* d, void* e)
{
    const U r = g_orig_heat(heat, b, c, d, e);
    Hot now[kMostSources];
    const int n = heat ? sources(heat, now, kMostSources) : 0;
    g_melting.hot(kSources, now, size_t(n), GetTickCount64());
    return r;
}

// Where a body burns: it knows every burning cell (a quarter of a metre), those close together become one place.
constexpr int kMostPlaces = 24;
int places(const uint8_t* fire, const uint8_t* place, const uint8_t* offset, Hot* out)
{
    struct Cluster {
        int cell[3], n;
        double sum[3];
    } found[kMostPlaces];
    __try {
        const Ring cells(fire + 0x78);
        if (!cells.good(1 << 20)) return 0;
        const uint32_t step = cells.count / 4096 + 1;
        for (int size = 4;; size *= 2) { // (a metre; more when that makes too many)
            int n = 0;
            bool all = true;
            for (uint32_t i = 0; i < cells.count && all; i += step) {
                const uint8_t* held = at<const uint8_t*>(cells.items, size_t(cells.index(i)) * 8);
                const uint8_t* cell = held ? at<const uint8_t*>(held, 8) : nullptr;
                if (!cell) continue;
                int v[3], c[3];
                std::memcpy(v, cell + 0x18, sizeof v);
                for (int k = 0; k < 3; ++k) c[k] = v[k] >= 0 ? v[k] / size : -((size - 1 - v[k]) / size);
                int j = 0;
                while (j < n && std::memcmp(found[j].cell, c, sizeof c) != 0) ++j;
                if (j == kMostPlaces) {
                    all = false;
                    break;
                }
                if (j == n) ++n, std::memcpy(found[j].cell, c, sizeof c), found[j].n = 0, found[j].sum[0] = found[j].sum[1] = found[j].sum[2] = 0;
                ++found[j].n;
                for (int k = 0; k < 3; ++k) found[j].sum[k] += v[k];
            }
            if (!all && size < 4096) continue;
            double m[4][4];
            std::memcpy(m, place + 0x18, sizeof m);
            for (int j = 0; j < n; ++j) {
                double in[3], p[3];
                for (int k = 0; k < 3; ++k) in[k] = found[j].sum[k] / found[j].n * 0.25 - at<float>(offset, size_t(k) * 4);
                for (int k = 0; k < 3; ++k) p[k] = in[0] * m[0][k] + in[1] * m[1][k] + in[2] * m[2][k] + m[3][k];
                out[j].at = {p[0], p[1], p[2]};
                out[j].reach = std::fmin(burning_reach() + float(size / 4 - 1) * 0.5f, 8.0f), out[j].heat = kFireHeat, out[j].kind = Hot::burning, out[j].rests = false;
            }
            return n;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

U __fastcall body_fire_detour(uint8_t* fire, void* b, void* c, const uint8_t* place, const uint8_t* offset, void* f, void* g, void* h, void* i, uint32_t j, uint32_t k)
{
    const U r = g_orig_body_fire(fire, b, c, place, offset, f, g, h, i, j, k);
    if (fire && place && offset && at<uint32_t>(fire, 0x88)) { // (nothing burns in nearly all of them)
        Hot now[kMostPlaces];
        if (const int n = places(fire, place, offset, now)) g_melting.hot(fire, now, size_t(n), GetTickCount64());
    }
    return r;
}

// What was in the tank the last liquid on this thread came out of, by its kinds.
constexpr int kLiquidKinds = 13, kSea = 6;
thread_local float t_tank[kLiquidKinds];
thread_local bool t_taken = false;

void __fastcall move_detour(uint8_t* pipe, void* to, float a, float b, char c, char d, uint32_t e, void* f)
{
    const uint8_t* tank = at<const uint8_t*>(pipe, 0x20);
    if (tank) std::memcpy(t_tank, tank + 0xc, sizeof t_tank), t_taken = true;
    g_orig_move(pipe, to, a, b, c, d, e, f);
}

void __fastcall spray_detour(uint8_t* jet, const double* from, const float* speed, float size, uint8_t flag, const uint32_t* color)
{
    g_orig_spray(jet, from, speed, size, flag, color);
    float liquid = 0;
    if (std::exchange(t_taken, false))
        for (const int k : {0, 1, 2, 5, 6, 8, 9}) liquid += std::fmax(t_tank[k], 0.0f); // (the others are gases)
    g_melting.sprays(jet, liquid > 0 ? std::fmax(t_tank[kSea], 0.0f) / liquid : 0.0f, GetTickCount64());
}

U __fastcall character_detour(void* a, void* b, void* c, void* d, void* e, void* f)
{
    t_taken = false;
    return g_orig_character(a, b, c, d, e, f);
}
} // namespace

bool install_melting()
{
    auto hook = [](uintptr_t where, auto* detour, auto*& original) {
        return game_live(where) && hook_game(where, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(&original));
    };
    g_ray = game_live(kRay) ? game_ptr<Ray_t>(kRay) : nullptr;
    const bool water = g_ray && hook(kJetStep, &jets_detour, g_orig_jets);
    const bool flares = hook(kFlareStep, &flares_detour, g_orig_flares);
    const bool heat = hook(kHeatStep, &heat_detour, g_orig_heat);
    const bool fires = hook(kBodyFire, &body_fire_detour, g_orig_body_fire);
    // Sea water is told from the rest with all three, or not at all.
    const bool sea = water && game_live(kMoveLiquid) && game_live(kSpray) && game_live(kCharacter) && hook(kSpray, &spray_detour, g_orig_spray) &&
                     hook(kCharacter, &character_detour, g_orig_character) && hook(kMoveLiquid, &move_detour, g_orig_move);
    if (water || flares || heat || fires)
        swlog("snow: melted by%s%s%s%s%s", water ? " water from hoses and cannons;" : "", sea ? " sea water twice as fast;" : "", flares ? " burning flares;" : "",
              heat ? " fires, heaters, boilers and reactors;" : "", fires ? " burning vehicles;" : "");
    if (!(water && sea && flares && heat && fires))
        swlog("snow: not melted by%s%s%s%s%s (that part of the game changed: game update?)", water ? "" : " water;", water && !sea ? " sea water any faster than by other water;" : "",
              flares ? "" : " flares;", heat ? "" : " fires, heaters, boilers and reactors;", fires ? "" : " burning vehicles;");
    return water || flares || heat || fires;
}

} // namespace xmas
