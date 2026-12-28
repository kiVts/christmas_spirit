// Christmas Spirit: what of all that is drawn throws snow: from the meshes, how they move (snow_ground.h) and their shapes to the wheels,
// blades, rotors, sleds and bumpers snow_throw.h works with. No GL and no game here.
#pragma once
#include "snow_ground.h"
#include "snow_marks.h"
#include "snow_throw.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace xmas {

inline Placed placed_of(const MeshDraw& d, V3 offset) // (in the world)
{
    Placed p;
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r) p.turn[c * 3 + r] = d.world[c * 4 + r];
    p.at = V3{d.world[12], d.world[13], d.world[14]} - offset;
    return p;
}
// A mesh drawn so many times as long as it is made: its shape's name. (1, 1, 1 but for parts edited by hand.)
inline uint64_t shape_name(const MeshDraw& d, V3 stretch)
{
    const uint64_t how = uint64_t(stretch.x) | uint64_t(stretch.y) << 8 | uint64_t(stretch.z) << 16;
    return (uint64_t(d.vertices) << 32 | d.indices) ^ uint64_t(uint32_t(d.first)) * 0x9e3779b97f4a7c15ull ^ uint64_t(uint32_t(d.count)) << 17 ^ (how ^ 0x010101) * 0xd6e8feb86659fd93ull;
}
struct PartShape {
    MeshShape mesh;
    WheelShape wheel;
    int round = -1;                    // 1: a wheel; less: not known yet, or none (how often it was looked at)
    int link = -1;                     // 1: a link of a tank's track, 0: not; -1: not known yet
};

class Gather {
public:
    static constexpr double kBlades = 40; // metres: as far as blades (and what drives into a pile) are looked at
    // What there is in this frame.
    std::vector<Thrower::Wheel> wheels;
    static uint64_t mesh_name(unsigned vertices, unsigned indices) { return uint64_t(vertices) << 32 | indices; }
    std::unordered_set<uint64_t> wheel_meshes, link_meshes; // (as the surfaces know them, for the marks they get there)
    float mark(unsigned vertices, unsigned indices) const { const uint64_t k = mesh_name(vertices, indices); return wheel_meshes.count(k) ? kWheelMark : link_meshes.count(k) ? kLinkMark : kVehicleMark; }
    std::vector<LinkPose> links;          // of tanks' tracks, wherever they are drawn
    std::vector<Thrower::Blade> blades;   // (joined)
    std::vector<Thrower::Rotor> rotors;
    std::vector<Thrower::Glider> gliders;
    std::vector<Thrower::Body> bodies;
    size_t sliding = 0, looked = 0;       // for the log: parts that slide, and those looked at
    size_t no_wheels = 0;                 // ... and those that roll and aren't taken for wheels

    // Map: GroundMap (or its Movers); shape_for(draw, placed, state, wanted) gives its PartShape (mesh.known: false until it is; not wanted: only if it is).
    template <class Map, class ShapeFor>
    void look(const std::vector<MeshDraw>& draws, V3 offset, V3 eye, double now, Map& map, ShapeFor&& shape_for, const SnowGround& ground, const Piles& piles)
    {
        wheels.clear(), blades.clear(), rotors.clear(), gliders.clear(), bodies.clear(), sliders_.clear(), others_going_.clear(), parts_.clear(), links.clear(), no_wheels = 0;
        wheel_meshes.clear(), link_meshes.clear();
        for (const MeshDraw& d : draws) {
            if (!map.moves_with(d.vertices)) continue;
            const Placed p = placed_of(d, offset);
            const Movers::State state = map.state(d, &p.at);
            if (!state.mover) continue;
            const double away = len(p.at - eye);
            if (!(away < 60) || !p.seen()) continue;
            // (what is known to be a wheel stays one, whatever a crash makes it do)
            PartShape* const shape = &shape_for(d, p, state, away < kBlades || state.roller || std::fabs(state.whirl) > 4);
            if (shape->link < 0 && shape->mesh.known) shape->link = track_link(shape->mesh);
            if (shape->link > 0) {                 // (it is no blade either, however it scrapes along)
                links.push_back(link_as_drawn(shape->mesh, p)), link_meshes.insert(mesh_name(d.vertices, d.indices)), map.set_link(d);
                continue;
            }
            if (shape->round > 0 || (state.roller && std::fabs(state.whirl) <= 4)) {
                Thrower::Wheel w;
                if (as_wheel(shape->mesh, shape->round, shape->wheel, p, state, shape_name(d, p.stretch()), w)) wheels.push_back(w), wheel_meshes.insert(mesh_name(d.vertices, d.indices));
                else ++no_wheels;
                continue;
            }
            if (std::fabs(state.whirl) > 4) {
                if (shape->mesh.known) rotor(shape->mesh, p, state.whirl);
                continue;
            }
            if (!(away < kBlades)) continue;
            // (its own number; one of hundreds alike has none: they share what is known of them)
            const Slider s{&d, p, state, state.part ? state.part + 16ull : shape_name(d, p.stretch()) | 1ull << 63, shape, away};
            if (!piles.empty() && std::hypot(state.speed.x, state.speed.z) > 0.3) others_going_.push_back(s);
            if (state.drags) sliders_.push_back(s);
        }
        // A wheel in a track stands on its links.
        for (Thrower::Wheel& w : wheels)
            for (const LinkPose& l : links)
                if (const V3 d = l.middle - w.at; std::fabs(dot(d, w.axle)) < w.half_width + 0.15 && std::fabs(dot(l.y, w.axle)) > 0.9 && len(d) < w.radius + 2.5 * l.half[2]) { w.under = 2 * l.half[2]; break; }
        slide(now, map, ground);
        go_into(now, ground, piles);
        if (now - tidied_ > 5) tidied_ = now, std::erase_if(memory_, [&](const auto& m) { return now - m.second.seen > 30; });
    }

private:
    struct Slider {
        const MeshDraw* draw;
        Placed placed;
        Movers::State state;
        uint64_t part;
        PartShape* shape;
        double away;
    };
    struct Memory {                       // of one part
        double seen = 0, worked = -1e9;   // worked: when it last had a line, or was on the snow as a sled is
        bool up = false;                  // it worked, and is off the ground now
        V3 heading;                       // the way it last went
        Gliding gliding;
        // Where it is low, looked at now and then; in between that goes along with it.
        BladeLine line;
        V3 at, line_heading;
        double when = -1e9;
    };

    void rotor(const MeshShape& mesh, const Placed& p, double whirl)
    {
        // As far as its blades reach from the mast (its own upright axis: the one nearest the world's).
        const V3 up = p.along({0, 1, 0});
        const double w[3] = {std::fabs(up.x), std::fabs(up.y), std::fabs(up.z)};
        const int k = w[0] > w[1] && w[0] > w[2] ? 0 : w[1] > w[2] ? 1 : 2;
        const double reach[3] = {std::max(-mesh.lo.x, mesh.hi.x) * p.size(0), std::max(-mesh.lo.y, mesh.hi.y) * p.size(1), std::max(-mesh.lo.z, mesh.hi.z) * p.size(2)};
        const double thick[3] = {(mesh.hi.x - mesh.lo.x) * p.size(0), (mesh.hi.y - mesh.lo.y) * p.size(1), (mesh.hi.z - mesh.lo.z) * p.size(2)};
        const double radius = std::max(reach[(k + 1) % 3], reach[(k + 2) % 3]);
        if (thick[k] < radius * 0.6 && radius < 40) rotors.push_back({p.at, radius, whirl}); // (flat: not a turret)
    }

    // Whether what is low there rides on wheels that are seen: the bottom of a car, no sled (those have wheels nobody sees, or none).
    bool rides(const Runner& r, V3 speed) const
    {
        const V3 cross_way = {-r.axis.z, 0, r.axis.x};
        for (const Thrower::Wheel& w : wheels) {
            const V3 d = w.at - r.middle;
            if (std::fabs(dot(d, r.axis)) < r.length / 2 + 0.5 && std::fabs(dot(d, cross_way)) < r.width / 2 + 0.6 && d.y - w.radius < 0.25 && d.y > 0 && len(w.speed - speed) < 3) return true;
        }
        return false;
    }

    // Blades: those at work every time, some of the others in turn (a vehicle has many parts that slide along with it).
    template <class Map>
    void slide(double now, Map& map, const SnowGround& ground)
    {
        for (Slider& s : sliders_) memory_[s.part].seen = now;
        const auto worked = [&](const Slider& s) { return now - memory_[s.part].worked < 1.5; };
        std::vector<std::pair<bool, size_t>> order;
        for (size_t i = 0; i < sliders_.size(); ++i) order.push_back({worked(sliders_[i]), i});
        std::sort(order.begin(), order.end(), [&](const auto& a, const auto& b) { return a.first != b.first ? a.first : sliders_[a.second].away < sliders_[b.second].away; });
        size_t busy = 0;
        while (busy < order.size() && order[busy].first) ++busy;
        constexpr size_t kInTurn = 3;      // others looked at in a frame
        const size_t others = order.size() - busy, first_other = others ? size_t((turn_of_ += kInTurn) % others) : 0;
        sliding = order.size(), looked = 0;
        for (size_t i = 0; i < order.size(); ++i) {
            const Slider& l = sliders_[order[i].second];
            const bool at_work = order[i].first, look = (i < 24 && at_work) || (i >= busy && (i - busy + others - first_other) % others < kInTurn);
            if (!look && !at_work) continue;
            Memory& m = memory_[l.part];
            Thrower::Blade b;
            b.mesh = l.part, b.at = l.placed.at, b.speed = l.state.speed, b.parts = {{b.mesh, l.placed}};
            // Standing it is still there, with its heap before it: seen the way it last went.
            const double flat = std::hypot(b.speed.x, b.speed.z);
            if (flat > 0.12) m.heading = {b.speed.x / flat, 0, b.speed.z / flat};
            b.heading = m.heading;
            if (look && len(m.heading) > 0.5 && l.shape->mesh.known) {
                ++looked;
                std::vector<Runner> on = runners(l.shape->mesh, l.placed, m.heading, ground);
                bool floor = false;                // the bottom of something on wheels: no sled, and no blade unless it is in the snow
                for (Runner& r : on)
                    if ((r.glides || r.along > 1.2) && rides(r, b.speed)) floor = floor || r.along > 1.2, r.glides = false;
                const bool glides = flat > 0.12 ? m.gliding.look(on) : m.gliding.sure >= 3;
                map.set_glides(*l.draw, l.state.part, glides);
                if (glides) {                      // (looked at every frame, as a blade at work is)
                    m.worked = now, m.up = false;
                    if (!on.empty()) gliders.push_back({b.speed, std::move(on)});
                    continue;
                }
                b.line = blade_now(l.shape->mesh, l.placed, m.heading, ground, at_work, floor), b.here = true;
                map.set_works(*l.draw, l.state.part, !b.line.places.empty(), b.line.thin);
                m.up = b.line.places.empty();
                if (!m.up) m.worked = now;
            }
            parts_.push_back(std::move(b));
        }
        // A blade's own side plates and skids are not runners.
        blades = joined(parts_);
        std::erase_if(gliders, [&](const Thrower::Glider& g) {
            for (const Runner& r : g.runners)
                for (const auto& b : blades)
                    for (size_t i = 0; i < b.line.places.size(); i += 2)
                        if (const V3 d = b.line.places[i].foot - r.middle; std::hypot(d.x, d.z) < 0.5 * r.length + 0.8) return true;
            return false;
        });
    }

    // Bumpers, hulls, the bottoms of cars: a pile higher than them goes on before them.
    void go_into(double now, const SnowGround& ground, const Piles& piles)
    {
        struct Going {
            const Slider* s;
            Memory* m;
            V3 heading;
            double due;                    // how long it has waited, by its size
        };
        std::vector<Going> going;
        for (const Slider& l : others_going_) {
            Memory& m = memory_[l.part];
            m.seen = now;
            if ((now - m.worked < 1.5 && !m.up) || !l.shape->mesh.known) continue; // (a blade; one that was lifted a moment ago goes into what is higher)
            const MeshShape& mesh = l.shape->mesh;
            const V3 middle = l.placed.point((mesh.lo + mesh.hi) * 0.5), v = l.state.speed;
            const double reach = len(l.placed.point(mesh.hi) - l.placed.point(mesh.lo)) * 0.5 + 0.5, flat = std::hypot(v.x, v.z);
            if (reach > 60 || !piles.any(middle.x - reach, middle.z - reach, middle.x + reach, middle.z + reach)) continue;
            const V3 heading = {v.x / flat, 0, v.z / flat};
            const bool old = now - m.when > 0.12 || dot(m.line_heading, heading) < 0.999 || len(l.placed.at - m.at) > 3;
            going.push_back({&l, &m, heading, old ? std::min(now - m.when, 10.0) * reach * reach : -1.0});
        }
        // The two that have waited longest, the bigger ones sooner: whatever else is drawn before them, a car's body gets its turn.
        constexpr size_t kLooks = 2;
        const size_t first = std::min(kLooks, going.size());
        std::partial_sort(going.begin(), going.begin() + ptrdiff_t(first), going.end(), [](const Going& a, const Going& b) { return a.due > b.due; });
        for (size_t i = 0; i < first; ++i)
            if (Going& g = going[i]; g.due > 0) g.m->line = body_line(g.s->shape->mesh, g.s->placed, g.heading, ground, Piles::kHighest), g.m->at = g.s->placed.at, g.m->line_heading = g.heading, g.m->when = now;
        for (const Going& g : going) {
            if (now - g.m->when > 0.5 || g.m->line.places.size() < 2) continue;
            BladeLine line = g.m->line;
            for (auto& q : line.places) q.foot = q.foot + V3{g.s->placed.at.x - g.m->at.x, 0, g.s->placed.at.z - g.m->at.z};
            bodies.push_back({std::move(line), g.s->state.speed});
        }
    }

    std::vector<Slider> sliders_, others_going_; // (others_going_: what else moves, for the piles in its way)
    std::vector<Thrower::Blade> parts_;
    std::unordered_map<uint64_t, Memory> memory_;
    uint64_t turn_of_ = 0;                // which sliding part is looked at next
    double tidied_ = 0;
};

} // namespace xmas
