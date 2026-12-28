// Christmas Spirit: who plowed the snow, in the game (see snow_who.h).
//
// Before each physics step the vehicles' bodies and the seats are looked at (the game thread, ten times a second, only while a
// script asks, here or on the server this game is on), and copied; a thread of its own works out the rest, so a busy road never holds
// the game up. Nothing is changed. Where the game keeps them: vehicles and bodies through the port data, seats from the game's own
// code (snow_seats.h), Bullet's by its own structure; whatever can't be found switches this off and scripts are told "unavailable".
#include "snow_who.h"

#include "addon_lua.h"
#include "snow_credit.h"
#include "snow_seats.h"

#include "game.h"
#include "hooks.h"
#include "log.h"
#include "resolve.h"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace xmas::credit {
namespace {

constexpr uintptr_t kPreStep = 0x1405ec4b0; // (world, tick): before the vehicles are stepped, physics idle
constexpr uintptr_t kIsHost = 0x140ceb6ff;
constexpr uint64_t kEveryMs = 100, kAskedMs = 2 * 3600000; // (a script that pays now and then asks now and then)
constexpr size_t kVehicleId = 4, kVehicleBodies = 8, kVehicleKind = 0x10;
// Scene object: its Bullet body. Body: basis (rows), origin, box in the world (proxy), shape, back to the scene object, constraints.
constexpr size_t kSoBody = 0xb8, kBasis = 0x10, kOrigin = 0x70, kProxy = 0x180, kShape = 0x188, kUser = 0x1f8, kJoints = 0x4f4, kJoint = 0x500;
constexpr size_t kProxyMin = 0x20, kProxyMax = 0x40, kShapeKind = 8, kLocalMin = 0x40, kLocalMax = 0x60, kJointA = 0x28, kJointB = 0x30;
constexpr int kCompound = 31;
constexpr size_t kMostBodies = 20000, kMostSeated = 512;

Seats g_seats;
size_t g_vehicles = 0, g_body_so = 0;
const volatile uint8_t* g_is_host = nullptr;
std::atomic<bool> g_ready{false};

std::atomic<uint64_t> g_asked{0};
std::atomic<uint64_t> g_blades{0};  // when this game last looked for whose blades it sees
uint64_t g_looked = 0;              // (the game thread's)
int g_faults = 0;                   // ... how often in a row

using PreStep_t = void(__fastcall*)(uint8_t* world, double tick);
PreStep_t g_step = nullptr;

template <class T> T at(const uint8_t* p, size_t off)
{
    T v;
    std::memcpy(&v, p + off, sizeof v);
    return v;
}
struct Ring {
    const uint8_t* const* data;
    uint32_t size, first, count;
    bool ok(uint32_t most) const { return count <= most && (!count || (data && size && count <= size)); }
    const uint8_t* operator[](uint32_t i) const { return data[(uint64_t(first) + i) % size]; }
};
Ring ring_at(const uint8_t* p) { return {at<const uint8_t* const*>(p, 0), at<uint32_t>(p, 8), at<uint32_t>(p, 0xc), at<uint32_t>(p, 0x10)}; }

struct RawBody {
    const uint8_t* body;
    uint32_t vehicle, number;
    double lo[3], hi[3], turn[9], place[3]; // its own box (corners in it), how it is turned (rows), where
    bool odd;
};
struct RawSeat {
    int player;
    uint32_t vehicle;
    bool steers;
};
struct Raw {
    std::vector<RawBody> bodies;
    std::vector<RawSeat> seats;
    std::vector<std::pair<const uint8_t*, const uint8_t*>> joints;
    size_t nbodies = 0, nseats = 0, njoints = 0;
} g_raw;

// Never let go of: the thread may still be there when the program ends.
struct Office {
    std::mutex lock;                      // jobs, and `seen`
    std::condition_variable more;
    std::deque<std::function<void()>> jobs;
    size_t looks = 0;                     // of them: looks at the vehicles
    bool open = false;
    std::vector<RawBody> seen;            // the bodies now (for whose blades this game sees)
    std::mutex told;                      // the ledger
    Ledger ledger;
    // The thread's own.
    Credit credit;
    Drivers drivers;
    const void* world = nullptr;
    uint64_t log = 0;
    double log_somebody = 0, log_nobody = 0;
};
Office& office()
{
    static Office* const o = new Office;
    return *o;
}
void work()
{
    Office& o = office();
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock guard(o.lock);
            o.more.wait(guard, [&] { return !o.jobs.empty(); });
            job = std::move(o.jobs.front()), o.jobs.pop_front();
        }
        try {
            job();
        } catch (const std::exception&) { // (no memory: that one is lost)
        }
    }
}
void give(std::function<void()>&& job)
{
    Office& o = office();
    std::lock_guard guard(o.lock);
    if (!o.open) std::thread(&work).detach(), o.open = true;
    if (o.jobs.size() > 5000) return;     // (hopelessly behind)
    o.jobs.push_back(std::move(job)), o.more.notify_one();
}

// The box of a body: its shape's own where that is one of many parts and agrees with the one in the world, else that one.
bool take_box(const uint8_t* body, RawBody& r)
{
    const uint8_t *const proxy = at<const uint8_t*>(body, kProxy), *const shape = at<const uint8_t*>(body, kShape);
    if (!proxy) return false;
    double lo[3], hi[3], rows[12];
    std::memcpy(lo, proxy + kProxyMin, 24), std::memcpy(hi, proxy + kProxyMax, 24);
    std::memcpy(rows, body + kBasis, sizeof rows), std::memcpy(r.place, body + kOrigin, 24);
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(lo[i]) || !std::isfinite(hi[i]) || !std::isfinite(r.place[i]) || hi[i] < lo[i] || hi[i] - lo[i] > 1000) return false;
        for (int c = 0; c < 3; ++c) if (r.turn[i * 3 + c] = rows[i * 4 + c]; !std::isfinite(rows[i * 4 + c])) return false;
    }
    r.odd = true;
    if (shape && at<int>(shape, kShapeKind) == kCompound) {
        std::memcpy(r.lo, shape + kLocalMin, 24), std::memcpy(r.hi, shape + kLocalMax, 24);
        r.odd = false;
        for (int i = 0; i < 3 && !r.odd; ++i) {
            double middle = r.place[i], half = 0;
            for (int c = 0; c < 3; ++c) middle += r.turn[i * 3 + c] * (r.lo[c] + r.hi[c]) / 2, half += std::fabs(r.turn[i * 3 + c]) * (r.hi[c] - r.lo[c]) / 2;
            r.odd = !(half >= 0) || std::fabs(middle - (lo[i] + hi[i]) / 2) > 0.6 || std::fabs(half - (hi[i] - lo[i]) / 2) > 0.6; // (the world's has a margin, and is a step old)
        }
    }
    if (r.odd) {
        for (int i = 0; i < 9; ++i) r.turn[i] = i % 4 == 0;
        for (int i = 0; i < 3; ++i) r.lo[i] = lo[i] - r.place[i], r.hi[i] = hi[i] - r.place[i];
    }
    return true;
}

void look(const uint8_t* world)
{
    Raw& raw = g_raw;
    raw.nbodies = raw.nseats = raw.njoints = 0;
    const Ring vehicles = ring_at(world + g_vehicles);
    if (!vehicles.ok(100000)) return;
    for (uint32_t i = 0; i < vehicles.count; ++i) {
        const uint8_t* const v = vehicles[i];
        if (!v || at<uint32_t>(v, kVehicleKind) != 5 || *v) continue;
        const uint8_t* const ring = at<const uint8_t*>(v, kVehicleBodies);
        if (!ring) continue;
        const Ring bodies = ring_at(ring);
        if (!bodies.ok(100000)) continue;
        for (uint32_t b = 0; b < bodies.count && raw.nbodies < raw.bodies.size(); ++b) {
            const uint8_t *const record = bodies[b], *const so = record ? at<const uint8_t*>(record, g_body_so) : nullptr, *const body = so ? at<const uint8_t*>(so, kSoBody) : nullptr;
            if (!body || at<const uint8_t*>(body, kUser) != so) continue;
            RawBody& r = raw.bodies[raw.nbodies];
            r.body = body, r.vehicle = at<uint32_t>(v, kVehicleId), r.number = b;
            if (!take_box(body, r)) continue;
            ++raw.nbodies;
            const int joints = at<int>(body, kJoints);
            const uint8_t* const* const list = at<const uint8_t* const*>(body, kJoint);
            if (joints > 0 && joints < 10000 && list)
                for (int j = 0; j < joints && raw.njoints < raw.joints.size(); ++j)
                    if (const uint8_t* const joint = list[j]) raw.joints[raw.njoints++] = {at<const uint8_t*>(joint, kJointA), at<const uint8_t*>(joint, kJointB)};
        }
    }
    const Ring objects = ring_at(world + g_seats.objects);
    if (!objects.ok(1000000)) return;
    for (uint32_t i = 0; i < objects.count && raw.nseats < raw.seats.size(); ++i) {
        const uint8_t *const o = objects[i], *const handle = o ? at<const uint8_t*>(o, g_seats.handle) : nullptr, *const character = handle ? at<const uint8_t*>(handle, 0) : nullptr;
        const uint8_t* const seat = character ? at<const uint8_t*>(character, g_seats.seat) : nullptr;
        if (!seat) continue;
        const uint16_t player = at<uint16_t>(seat, g_seats.player);
        if (player == 0xffff) continue;
        RawSeat& r = raw.seats[raw.nseats++];
        r = {int(player), at<uint32_t>(seat, g_seats.vehicle), false};
        for (uint32_t c : g_seats.controls) if (const float f = at<float>(seat, c); std::isfinite(f) && std::fabs(f) > 0.05f) r.steers = true;
    }
}
bool look_safe(const uint8_t* world)
{
    __try {
        look(world);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// What it covers of the ground: its box seen from above, turned as it is.
Box from_above(const RawBody& r)
{
    Box b;
    double ux = r.turn[0], uz = r.turn[6]; // (its first side: how that goes over the ground; standing on end: its third)
    if (std::hypot(ux, uz) < 0.5) ux = r.turn[2], uz = r.turn[8];
    const double n = std::hypot(ux, uz);
    b.ux = n > 1e-6 ? ux / n : 1, b.uz = n > 1e-6 ? uz / n : 0;
    double lo[2] = {1e18, 1e18}, hi[2] = {-1e18, -1e18};
    b.y = 1e18;
    for (int c = 0; c < 8; ++c) {
        double p[3], w[3];
        for (int i = 0; i < 3; ++i) p[i] = c >> i & 1 ? r.hi[i] : r.lo[i];
        for (int i = 0; i < 3; ++i) w[i] = r.place[i] + r.turn[i * 3] * p[0] + r.turn[i * 3 + 1] * p[1] + r.turn[i * 3 + 2] * p[2];
        const double u = w[0] * b.ux + w[2] * b.uz, v = -w[0] * b.uz + w[2] * b.ux;
        lo[0] = std::min(lo[0], u), hi[0] = std::max(hi[0], u), lo[1] = std::min(lo[1], v), hi[1] = std::max(hi[1], v), b.y = std::min(b.y, w[1]);
    }
    const double u = (lo[0] + hi[0]) / 2, v = (lo[1] + hi[1]) / 2;
    b.x = u * b.ux - v * b.uz, b.z = u * b.uz + v * b.ux, b.hu = (hi[0] - lo[0]) / 2, b.hv = (hi[1] - lo[1]) / 2;
    return b;
}

// One look at the vehicles and seats, worked out (the office's thread).
struct Look {
    const void* world;
    uint64_t ms;
    std::vector<RawBody> bodies;
    std::vector<RawSeat> seats;
    std::vector<std::pair<const uint8_t*, const uint8_t*>> joints;
};
void work_out(const Look& look)
{
    Office& o = office();
    // Vehicles joined to each other are one: a plow on a truck.
    std::unordered_map<const uint8_t*, uint32_t> vehicle_of;
    std::unordered_map<uint32_t, uint32_t> parent;
    std::unordered_map<uint32_t, double> lowest;
    std::vector<Box> boxes;
    size_t odd = 0;
    for (const RawBody& r : look.bodies) {
        vehicle_of[r.body] = r.vehicle, parent.emplace(r.vehicle, r.vehicle);
        boxes.push_back(from_above(r)), odd += r.odd;
        const auto [low, fresh] = lowest.emplace(r.vehicle, boxes.back().y);
        if (!fresh) low->second = std::min(low->second, boxes.back().y);
    }
    const auto unit_of = [&](uint32_t v) {
        for (auto p = parent.find(v); p != parent.end() && p->second != v; p = parent.find(v)) v = p->second;
        return v;
    };
    for (const auto& [one, other] : look.joints) {
        const auto a = vehicle_of.find(one), b = vehicle_of.find(other);
        if (a == vehicle_of.end() || b == vehicle_of.end()) continue;
        const uint32_t x = unit_of(a->second), y = unit_of(b->second);
        if (x != y) parent[std::max(x, y)] = std::min(x, y);
    }
    if (look.world != o.world) {
        o.world = look.world, o.credit.clear(), o.drivers = {};
        std::lock_guard guard(o.told);
        o.ledger.clear();
    }
    std::vector<Drivers::Seated> seated;
    for (const RawSeat& r : look.seats) seated.push_back({r.player, r.vehicle, r.steers});
    o.drivers.look(seated, look.ms);
    const auto drivers = o.drivers.of_units(unit_of);
    std::vector<Body> bodies;
    for (size_t i = 0; i < boxes.size(); ++i) {
        const RawBody& r = look.bodies[i];
        if (boxes[i].y > lowest[r.vehicle] + 1.5) continue; // (a crane's arm clears no snow)
        const uint32_t unit = unit_of(r.vehicle);
        const auto d = drivers.find(unit);
        bodies.push_back({uint64_t(r.vehicle) << 32 | r.number, unit, d == drivers.end() ? r.vehicle : d->second.second, d == drivers.end() ? kNobody : d->second.first, boxes[i]});
    }
    o.credit.seen(bodies, look.ms);
    if (const std::vector<Plowed> found = o.credit.take(); !found.empty()) {
        std::lock_guard guard(o.told);
        o.ledger.add(found);
    }
    if (since_then(look.ms, o.log) < 60000) return;
    o.log = look.ms;
    char who[200] = "", *end = who;
    for (const auto& [unit, driver] : drivers)
        if (end - who < 120) end += snprintf(end, size_t(who + sizeof who - end), ", player %d in vehicle %u", driver.first, driver.second);
    if (!bodies.empty()) {
        const Body& b = bodies.front();
        snprintf(end, size_t(who + sizeof who - end), "; the first: vehicle %u, %.1f x %.1f m at %.1f, %.1f", b.vehicle, 2 * b.box.hu, 2 * b.box.hv, b.box.x, b.box.z);
    }
    swlog("snow credit: %.0f m2 of snow plowed by someone known, %.0f m2 not, in the last minute (%zu bodies, %zu of them by their outer box, %zu players in seats%s)",
          o.credit.somebody() - o.log_somebody, o.credit.nobody() - o.log_nobody, look.bodies.size(), odd, look.seats.size(), who);
    o.log_somebody = o.credit.somebody(), o.log_nobody = o.credit.nobody();
}

void step(const uint8_t* world)
{
    const uint64_t ms = GetTickCount64();
    if (!world || since_then(ms, g_looked) < kEveryMs) return;
    g_looked = ms;
    if (g_raw.bodies.empty()) g_raw.bodies.resize(kMostBodies), g_raw.seats.resize(kMostSeated), g_raw.joints.resize(kMostBodies * 4);
    if (!look_safe(world)) {
        if (++g_faults == 20) g_ready = false, swlog("snow credit: the game's vehicles or seats aren't as expected: off");
        return;
    }
    g_faults = 0;
    Office& o = office();
    const auto part = [](const auto& all, size_t n) { return std::vector(all.begin(), all.begin() + ptrdiff_t(n)); };
    auto look = std::make_shared<Look>(Look{world, ms, part(g_raw.bodies, g_raw.nbodies), part(g_raw.seats, g_raw.nseats), part(g_raw.joints, g_raw.njoints)});
    if (!wanted() || !*g_is_host) {
        std::lock_guard guard(o.lock);
        o.seen = std::move(look->bodies);
        return;
    }
    {
        std::lock_guard guard(o.lock);
        o.seen = look->bodies;
        if (o.looks > 20) return;         // (it can't keep up: fewer looks)
        ++o.looks;
    }
    give([look] {
        {
            std::lock_guard guard(office().lock);
            --office().looks;
        }
        work_out(*look);
    });
}

bool seeing() { return g_ready && since_then(GetTickCount64(), g_blades.load(std::memory_order_relaxed)) < 3000; }
void __fastcall step_detour(uint8_t* world, double tick)
{
    if ((wanted() && *g_is_host) || seeing()) {
        try {
            step(world);
        } catch (const std::exception&) { // (no memory: another time)
        }
    }
    g_step(world, tick);
}

// swml.christmas_spirit.getPlowed(): what was plowed since this script asked last, a table of {peer_id, vehicle_id, square_metres,
// x, y, z}. peer_id -1: nobody at the controls. The first time it is empty: from then on it is counted.
int __cdecl get_plowed(uintptr_t L)
{
    if (!g_ready) return addon_lua::fail_logged(L, "getPlowed", "unavailable");
    const uint64_t ms = GetTickCount64();
    std::vector<Plowed> all;
    try {
        Office& o = office();
        std::lock_guard guard(o.told);
        all = o.ledger.ask(addon_lua::detail::at<uintptr_t>(L, addon_lua::kG), ms);
    } catch (const std::exception&) {
        return addon_lua::fail_logged(L, "getPlowed", "no_memory");
    }
    g_asked = ms;
    addon_lua::push_table(L);
    int n = 0;
    double sum = 0;
    for (const Plowed& p : all) {
        addon_lua::push_table(L);
        addon_lua::push_integer(L, p.driver), addon_lua::set_field(L, "peer_id");
        addon_lua::push_integer(L, p.vehicle), addon_lua::set_field(L, "vehicle_id");
        addon_lua::push_number(L, p.square_metres), addon_lua::set_field(L, "square_metres");
        addon_lua::push_number(L, p.x), addon_lua::set_field(L, "x");
        addon_lua::push_number(L, p.y), addon_lua::set_field(L, "y");
        addon_lua::push_number(L, p.z), addon_lua::set_field(L, "z");
        char key[16];
        snprintf(key, sizeof key, "%d", ++n);
        addon_lua::set_field(L, key);
        sum += p.square_metres;
    }
    if (n) addon_lua::log_call("getPlowed", "%d entries, %.1f m2 (the first: player %d, vehicle %u, %.1f m2)", n, sum, all[0].driver, all[0].vehicle, all[0].square_metres);
    return 1;
}
const addon_lua::Entry kFunctions[] = {{"getPlowed", &get_plowed}};

// A class's virtual functions, for snow_seats.h.
struct Slots {
    uintptr_t table;
    const uint8_t* operator()(int i, size_t& size) const
    {
        if (!table) return nullptr;
        const uintptr_t f = reinterpret_cast<const uintptr_t*>(table)[i];
        MEMORY_BASIC_INFORMATION m{};
        if (!f || !VirtualQuery(reinterpret_cast<const void*>(f), &m, sizeof m) || m.State != MEM_COMMIT || !(m.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return nullptr;
        size = std::min<size_t>(0x200, reinterpret_cast<uintptr_t>(m.BaseAddress) + m.RegionSize - f);
        return reinterpret_cast<const uint8_t*>(f);
    }
};
bool find_seats()
{
    __try {
        g_seats = read_seats(Slots{native_find_vtable("c_script_operators")}, Slots{native_find_vtable("c_scene_vehicle_component_seat")});
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return g_seats.known();
}

} // namespace

bool wanted()
{
    const uint64_t asked = g_asked.load(std::memory_order_relaxed);
    return g_ready && asked && since_then(GetTickCount64(), asked) < kAskedMs;
}

void went_up(uint64_t from, int32_t x, int32_t z, const uint8_t* before, const uint8_t* after)
{
    auto told = std::make_shared<Credit::Told>(Credit::told_of(from, x, z, before, after, GetTickCount64()));
    if (!told->blocks.empty()) give([told] { office().credit.add(std::move(*told)); });
}

void at_work(const share::BladeSeen& b)
{
    const Edge edge{b.au / 100.0, b.av / 100.0, b.bu / 100.0, b.bv / 100.0};
    give([key = uint64_t(b.vehicle) << 32 | b.body, edge, ms = GetTickCount64()] { office().credit.works(key, edge, ms); });
}

std::vector<share::BladeSeen> whose(const std::vector<std::vector<std::array<double, 3>>>& blades)
{
    std::vector<share::BladeSeen> out;
    const uint64_t ms = GetTickCount64(), last = g_blades.exchange(ms);
    if (!g_ready || since_then(ms, last) > 1000) return out;
    std::vector<RawBody> bodies;
    {
        std::lock_guard guard(office().lock);
        bodies = office().seen;
    }
    for (const auto& blade : blades) {
        // Every place of it: the body it is in, or nearest to. Most of them say.
        std::vector<std::pair<const RawBody*, int>> votes;
        for (size_t i = 0; i < blade.size(); i += std::max<size_t>(blade.size() / 6, 1)) {
            double nearest = 1.2;
            const RawBody* body = nullptr;
            for (const RawBody& b : bodies) {
                const double d[3] = {blade[i][0] - b.place[0], blade[i][1] + 0.3 - b.place[1], blade[i][2] - b.place[2]};
                double away2 = 0;
                for (int c = 0; c < 3 && away2 < nearest * nearest; ++c) {
                    const double p = d[0] * b.turn[c] + d[1] * b.turn[3 + c] + d[2] * b.turn[6 + c], off = std::max({b.lo[c] - p, p - b.hi[c], 0.0});
                    away2 += off * off;
                }
                if (away2 < nearest * nearest) nearest = std::sqrt(away2), body = &b;
                if (nearest <= 0) break;
            }
            if (!body) continue;
            const auto v = std::find_if(votes.begin(), votes.end(), [&](const auto& x) { return x.first == body; });
            v == votes.end() ? votes.push_back({body, 1}) : void(++v->second);
        }
        const auto most = std::max_element(votes.begin(), votes.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
        if (most == votes.end()) continue;
        // From one end to the other, on that body.
        const auto &a = blade.front(), &b = blade.back();
        const double dx = b[0] - a[0], dz = b[2] - a[2], n = std::hypot(dx, dz), wx = n > 0.01 ? dx / n * 0.06 : 0, wz = n > 0.01 ? dz / n * 0.06 : 0; // (each place stands for as much to both sides)
        const Box box = from_above(*most->first);
        const auto on = [&](double x, double z, int16_t& u, int16_t& v) {
            x -= box.x, z -= box.z;
            u = int16_t(std::clamp((x * box.ux + z * box.uz) * 100, -30000.0, 30000.0)), v = int16_t(std::clamp((-x * box.uz + z * box.ux) * 100, -30000.0, 30000.0));
        };
        share::BladeSeen s;
        s.vehicle = most->first->vehicle, s.body = uint16_t(most->first->number);
        on(a[0] - wx, a[2] - wz, s.au, s.av), on(b[0] + wx, b[2] + wz, s.bu, s.bv);
        out.push_back(s);
    }
    return out;
}

bool install_who()
{
    g_vehicles = game_field("world", 0x4ca8), g_body_so = game_field("body", 0x718);
    g_is_host = game_ptr<const volatile uint8_t*>(kIsHost);
    const char* missing = !g_vehicles || !g_body_so || !g_is_host ? "the world's vehicles" : !find_seats() ? "the seats" : game_build() < kGameBuild_1_15_28 || !game_live_if_mapped(kPreStep) ? "the physics step" : nullptr;
    if (!missing && !hook_game(kPreStep, reinterpret_cast<void*>(&step_detour), reinterpret_cast<void**>(&g_step))) missing = "the physics step";
    g_ready = !missing;
    if (missing) swlog("snow credit: off (%s can't be found in this game's code)", missing);
    return addon_lua::install("christmas_spirit", kFunctions, sizeof kFunctions / sizeof kFunctions[0]) && g_ready;
}

} // namespace xmas::credit
