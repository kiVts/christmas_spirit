// Christmas Spirit: where feet really come down (see snow_feet.h).
#include "snow_feet.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace xmas {

namespace {
constexpr size_t kVertex = 52, kWeights = 36;

V3 skinned(const SkinDraw& d, const Sole::Point& p, V3 offset)
{
    const double v[4] = {p.at[0], p.at[1], p.at[2], 1};
    double s[3] = {};
    for (int k = 0; k < 2; ++k) {
        const size_t b = size_t(std::max(p.bone[k] + 0.1f, 0.0f)) * 16;
        if (b + 16 > d.bones.size()) continue;
        for (int r = 0; r < 3; ++r) {
            double x = 0;
            for (int c = 0; c < 4; ++c) x += double(d.bones[b + c * 4 + r]) * v[c];
            s[r] += x * p.weight[k];
        }
    }
    double w = 1;
    double m[16];
    to_double(d.world, m);
    return transform_point(m, {s[0], s[1], s[2]}, w) - offset;
}
} // namespace

static Soles find_feet(const uint8_t* data, size_t count);

V3 skin_point(const SkinDraw& d, const Sole::Point& p, V3 offset) { return skinned(d, p, offset); }

Soles find_soles(const uint8_t* data, size_t count)
{
    Soles out = find_feet(data, count);
    out.sampled = false;
    if (!data || count < 24) return out;
    // Places all over the mesh: each the one furthest from those before it.
    std::vector<Sole::Point> all(count);
    std::vector<float> far_off(count, 1e9f);
    for (size_t i = 0; i < count; ++i) {
        std::memcpy(all[i].at, data + i * kVertex, 12);
        std::memcpy(all[i].bone, data + i * kVertex + kWeights, 8);
        std::memcpy(all[i].weight, data + i * kVertex + kWeights + 8, 8);
        if (!std::isfinite(all[i].at[0] + all[i].at[1] + all[i].at[2])) return out;
    }
    size_t next = 0;
    for (Sole::Point& s : out.skin) {
        s = all[next];
        for (size_t i = 0; i < count; ++i) {
            float d = 0;
            for (int k = 0; k < 3; ++k) d += (all[i].at[k] - s.at[k]) * (all[i].at[k] - s.at[k]);
            far_off[i] = std::min(far_off[i], d);
        }
        next = size_t(std::max_element(far_off.begin(), far_off.end()) - far_off.begin());
    }
    out.sampled = true;
    return out;
}

static Soles find_feet(const uint8_t* data, size_t count)
{
    Soles out;
    if (!data || count < 24) return out;
    std::vector<Sole::Point> low;
    float bottom = 1e9f, top = -1e9f;
    auto read = [&](size_t i) {
        Sole::Point p;
        std::memcpy(p.at, data + i * kVertex, 12);
        std::memcpy(p.bone, data + i * kVertex + kWeights, 8);
        std::memcpy(p.weight, data + i * kVertex + kWeights + 8, 8);
        return p;
    };
    for (size_t i = 0; i < count; ++i) {
        const Sole::Point p = read(i);
        if (!std::isfinite(p.at[0] + p.at[1] + p.at[2])) return out;
        if (p.at[1] > top) out.top = p;
        bottom = std::min(bottom, p.at[1]), top = std::max(top, p.at[1]);
    }
    if (!(top - bottom > 0.25f && top - bottom < 3.0f)) return out;
    for (size_t i = 0; i < count; ++i) {
        const Sole::Point p = read(i);
        if (p.at[1] < bottom + 0.035f) low.push_back(p);
    }
    float middle = 0;
    {
        float lo = 1e9f, hi = -1e9f;
        for (const auto& p : low) lo = std::min(lo, p.at[0]), hi = std::max(hi, p.at[0]);
        middle = (lo + hi) * 0.5f;
    }
    for (int f = 0; f < 2; ++f) {
        std::vector<Sole::Point> mine;
        float x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
        for (const auto& p : low)
            if ((p.at[0] > middle) == (f == 0)) {
                mine.push_back(p);
                x0 = std::min(x0, p.at[0]), x1 = std::max(x1, p.at[0]), z0 = std::min(z0, p.at[2]), z1 = std::max(z1, p.at[2]);
            }
        // The outline of the boot: what is a little higher belongs to it too.
        for (size_t i = 0; i < count; ++i) {
            const Sole::Point p = read(i);
            if (p.at[1] < bottom + 0.09f && (p.at[0] > middle) == (f == 0) && !mine.empty() && p.bone[0] == mine[0].bone[0])
                x0 = std::min(x0, p.at[0]), x1 = std::max(x1, p.at[0]), z0 = std::min(z0, p.at[2]), z1 = std::max(z1, p.at[2]);
        }
        Sole& s = out.foot[f];
        s.length = z1 - z0, s.width = x1 - x0;
        // A foot: longer than wide, of a person's size.
        if (mine.size() < 3 || s.length < 0.10f || s.length > 0.45f || s.width < 0.03f || s.width > 0.22f || s.length < s.width) return {};
        for (int i = 0; i < 8; ++i) { // the point furthest out in each of eight directions
            const double a = i * 0.78539816339;
            double best = -1e9;
            for (const auto& p : mine) {
                const double d = (p.at[0] - (x0 + x1) * 0.5) * std::sin(a) + (p.at[2] - (z0 + z1) * 0.5) * std::cos(a);
                if (d > best) best = d, s.points[i] = p;
            }
        }
        s.toe = 0, s.heel = 4;
    }
    const float gap = std::fabs((out.foot[0].points[2].at[0] + out.foot[0].points[6].at[0]) - (out.foot[1].points[2].at[0] + out.foot[1].points[6].at[0])) * 0.5f;
    out.tall = top - bottom;
    out.found = gap > 0.06f && gap < 0.8f;
    return out;
}

void FootTracker::step(const std::vector<SkinDraw>& draws, const std::vector<const Soles*>& soles, V3 offset, double dt, const Ground& ground,
                       std::vector<Plant>& out)
{
    for (Walker& w : walkers_) w.seen = false, w.age += dt;
    for (size_t i = 0; i < draws.size() && dt > 1e-4; ++i) {
        if (i >= soles.size() || !soles[i] || !soles[i]->found) continue;
        V3 foot[2], toe[2], heel[2];
        bool fine = true;
        for (int f = 0; f < 2; ++f) {
            const Sole& s = soles[i]->foot[f];
            V3 sum;
            for (const auto& p : s.points) sum = sum + skinned(draws[i], p, offset);
            foot[f] = sum * (1.0 / double(s.points.size()));
            toe[f] = skinned(draws[i], s.points[s.toe], offset), heel[f] = skinned(draws[i], s.points[s.heel], offset);
            fine = fine && std::isfinite(len(foot[f]));
        }
        if (!fine) continue;
        const V3 at = (foot[0] + foot[1]) * 0.5;
        Walker* who = nullptr;
        double nearest = 1.2;
        for (Walker& w : walkers_) {
            const double d = len(w.at - at);
            if (d < nearest && (!w.seen || d < 0.01)) nearest = d, who = &w;
        }
        if (who && who->seen) continue; // the same legs drawn twice
        V3 origin = {double(draws[i].world[12]) - offset.x, double(draws[i].world[13]) - offset.y, double(draws[i].world[14]) - offset.z};
        const V3 from = at - origin;
        const bool by_body = from.x * from.x + from.z * from.z < 1.5 * 1.5 && std::fabs(from.y) < 2.5;
        const V3 body = by_body ? origin : at;
        if (!who || who->by_body != by_body) {
            if (!who) {
                if (walkers_.size() >= 64) continue;
                who = &walkers_.emplace_back();
            }
            *who = {};
            who->at = at, who->body = who->stepped = body, who->by_body = by_body, who->seen = true;
            continue;
        }
        const V3 moved = body - who->body;
        who->seen = true, who->age = 0, who->at = at, who->body = body, who->down = false;
        if (len(moved) > 3) who->stepped = body, who->going = {};
        else who->going = who->going + (moved * (1 / dt) - who->going) * (1 - std::exp(-dt / 0.06));
        double over[2];                                   // the ground, which is only roughly known
        bool known = true;
        for (int f = 0; f < 2; ++f) {
            double height = 0;
            known = known && ground(foot[f], height);
            over[f] = foot[f].y - height;
        }
        if (!known) continue;
        const double gap = std::min(over[0], over[1]), pace = std::sqrt(who->going.x * who->going.x + who->going.z * who->going.z);
        auto print = [&](int f, double force) {
            Foot& w = who->foot[f];
            Plant p;
            p.at = foot[f];
            const V3 ahead = toe[f] - heel[f];
            const double flat = std::sqrt(ahead.x * ahead.x + ahead.z * ahead.z);
            if (flat > 1e-3) p.forward[0] = float(ahead.x / flat), p.forward[1] = float(ahead.z / flat);
            // A foot comes down on the side one is going to, whatever way the animation plays (backwards it is the forward one).
            if (pace > 0.3) {
                const double gx = who->going.x / pace, gz = who->going.z / pace, along = (p.at.x - at.x) * gx + (p.at.z - at.z) * gz;
                if (along < 0) {
                    p.at.x -= 2 * along * gx, p.at.z -= 2 * along * gz;
                    double height = 0, here = 0;
                    if (ground(p.at, height) && ground(foot[f], here)) p.at.y += std::clamp(height - here, -0.5, 0.5);
                }
            }
            // The print points where one is going; standing, where one looks. Which way that is in the mesh the walk tells.
            double way = facing_ < 0 ? -1 : 1;
            if (pace > 0.3) {
                const double along = (p.forward[0] * who->going.x + p.forward[1] * who->going.z) / pace;
                if (std::fabs(along) > 0.35) way = along < 0 ? -1 : 1;
                if (std::fabs(along) > 0.8 && pace > 1) facing_ = std::clamp(facing_ + (along < 0 ? -1 : 1), -12, 12);
            }
            p.forward[0] = float(p.forward[0] * way), p.forward[1] = float(p.forward[1] * way);
            const V3 other = foot[1 - f];
            p.side = (foot[f].x - other.x) * p.forward[1] - (foot[f].z - other.z) * p.forward[0] > 0 ? 1.0f : -1.0f;
            p.length = std::clamp(soles[i]->foot[f].length, 0.22f, 0.36f), p.width = std::clamp(soles[i]->foot[f].width, 0.085f, 0.14f);
            p.force = float(force);
            out.push_back(p);
            w.print = foot[f], w.printed = true;
            who->stepped = body;
        };
        auto flat_from = [](V3 a, V3 b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z)); };

        // Off the ground: a jump, a fall, a deck, a house. Back on it: both feet at once.
        const bool off = gap > (who->air > 0 ? 0.16 : 0.30);
        if (off) {
            who->air += dt, who->highest = std::max(who->highest, gap);
            for (Foot& w : who->foot) w.lifted = false, w.peak = 0;
            continue;
        }
        if (gap < -0.9) continue;
        who->down = true;
        // Sitting (in a vehicle, low over the ground it drives on): no steps at all. Crouching: only those the feet really make.
        const double tall = (skinned(draws[i], soles[i]->top, offset).y - std::min(foot[0].y, foot[1].y)) / std::max(double(soles[i]->tall), 0.1);
        const bool upright = tall > 0.8;
        if (tall < 0.62 || (!upright && pace > 2.5)) {
            who->stepped = body, who->air = who->highest = who->rest = 0, who->grounded = false;
            for (Foot& w : who->foot) w = {}, w.print = foot[&w - who->foot], w.printed = true;
            continue;
        }
        if (who->air > 0) {
            if (who->going.y < -0.9 && gap > 0.05) continue;  // not quite yet
            if (who->air > 0.08)
                for (int f = 0; f < 2; ++f) print(f, std::clamp(1.1 + who->highest * 0.35, 1.1, 1.6));
            who->air = who->highest = 0, who->grounded = false, who->shuffled = false;
        }
        // How high the soles are. The lower one tells how high a standing sole is; it follows down at once and up slowly.
        double high[2];
        for (int f = 0; f < 2; ++f) high[f] = by_body ? foot[f].y - body.y : over[f];
        const double lower = std::min(high[0], high[1]);
        if (!who->grounded) who->floor = lower, who->grounded = true;
        const bool standing = !who->foot[0].lifted || !who->foot[1].lifted; // (with both feet up, what is lowest says nothing)
        who->floor = lower < who->floor ? lower : standing ? std::min(lower, who->floor + 0.12 * dt) : std::min(lower, who->floor + 0.02 * dt);
        for (int f = 0; f < 2; ++f) {
            Foot& w = who->foot[f];
            const double up = high[f] - who->floor;
            if (!w.lifted) {
                w.lifted = up > 0.022;
                w.peak = up;
                continue;
            }
            w.peak = std::max(w.peak, up);
            if (up > std::clamp(w.peak * 0.18, 0.006, 0.016)) continue;
            w.lifted = false;
            // (a foot shifted on the spot is no step)
            if (w.peak < 0.026 || (w.printed && flat_from(w.print, foot[f]) < 0.10)) continue;
            print(f, std::clamp(0.85 + w.peak * 0.9, 0.85, 1.5));
            who->shuffled = false;
        }
        // Getting along without lifting a foot (a nudge of the key, or an animation that can't be read): by the way made.
        const bool swinging = who->foot[0].lifted || who->foot[1].lifted;
        const double far_enough = swinging ? 0.55 + pace * 0.6 : 0.34;
        const int next = !who->foot[0].printed ? 0 : !who->foot[1].printed ? 1 : flat_from(who->foot[0].print, foot[0]) > flat_from(who->foot[1].print, foot[1]) ? 0 : 1;
        // (faster than a nudge with both feet still: carried by what they stand on)
        if (upright && flat_from(body, who->stepped) > far_enough) {
            if (swinging || pace < 1.5) print(next, 0.85), who->shuffled = true;
            else who->stepped = body;
        }
        // Come to rest where no foot has been set down yet: they stand there now.
        who->rest = pace < 0.10 ? who->rest + dt : 0;
        if (upright && who->rest > 0.12 && !swinging) {
            bool heard = false;
            for (int f = 0; f < 2; ++f)
                if (!who->foot[f].printed || flat_from(who->foot[f].print, foot[f]) > 0.11) {
                    const bool first = !who->foot[f].printed;
                    print(f, first || heard ? 0 : 0.7);
                    heard = true;
                }
        }
    }
    std::erase_if(walkers_, [](const Walker& w) { return w.age > 0.5; });
}

std::vector<FootTracker::Place> FootTracker::places() const
{
    std::vector<Place> out;
    for (const Walker& w : walkers_) out.push_back({w.at, w.down});
    return out;
}

bool FootTracker::follows(V3 at) const
{
    for (const Walker& w : walkers_) {
        const double x = w.at.x - at.x, y = w.at.y - at.y, z = w.at.z - at.z;
        if (x * x + z * z < 1.5 * 1.5 && std::fabs(y) < 2.5) return true;
    }
    return false;
}

} // namespace xmas
