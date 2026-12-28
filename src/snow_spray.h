// Christmas Spirit: snow thrown up by what drives through it, plows it or blows it about: sheets of grains and chunks that fly in
// arcs, streak with their speed and drop, single grains that glint, and a little dust; and snow packed into the tyres of wheels.
//
// Nothing is simulated: whatever throws snow leaves an event a few times a second (where, how fast, how much), and the graphics
// card works out from its age where each of its flakes is by now. The cost follows the number of events, which has a limit.
#pragma once
#include "snow_math.h"
#include "snow_render.h"

#include <cmath>
#include <cstdint>
#include <vector>

namespace xmas {

struct SprayEvent {
    V3 at, velocity;          // world; metres a second
    V3 across;                // half of the line it is thrown from (a tyre's width, a blade)
    float age = 0;            // seconds
    float strength = 1;       // 0..1
    float ground = 0;         // height of the ground there
    uint32_t seed = 0;
};

// How it looks (one for each kind of thing that throws snow).
struct SprayStyle {
    float powder = 1, powder_size = 0.6f, powder_life = 1.2f; // how thick, how far it grows (metres), how long it hangs (seconds)
    float rise = 0.3f;        // powder drifts up, metres a second
    float drag = 3.0f;        // how fast the air stops it
    float flat = 1;           // under 1: low sheets along the ground
    float stretch = 1;        // over 1: drawn out along its way, streamers
    float sheet = 0, sheet_size = 0.2f; // bunches of grains: how dense, how wide (metres)
    float clumps = 1, clump_size = 0.03f;
    float grains = 1;
    float spread = 0.25f;     // of the throw, sideways and up
};

// The spray of a wheel by its speed: nothing at a crawl, a low spray at town speed, grains and lumps flying at road speed (and no
// more than that however fast it goes).
struct WheelSpray {
    SprayStyle style;
    double up = 0, side = 0, fan = 0; // of the throw: metres a second to the sides, share of a quarter turn the tread carries it
    float force = 0;
};
inline WheelSpray wheel_spray(double speed)
{
    static constexpr double kNone = 1.5, kLight = 6.5, kFull = 15; // metres a second
    auto ease = [](double t) { t = std::fmin(std::fmax(t, 0.0), 1.0); return t * t * (3 - 2 * t); };
    const float from = float(ease((speed - kNone) / (kLight - kNone))), k = float(ease((speed - kLight) / (kFull - kLight)));
    auto mix = [k](float a, float b) { return a + (b - a) * k; };
    WheelSpray w;
    SprayStyle& s = w.style;
    s.powder = mix(0.12f, 0.18f) * from, s.powder_size = mix(0.45f, 0.60f), s.powder_life = mix(0.6f, 0.8f), s.rise = 0.05f, s.drag = mix(3.2f, 2.6f), s.flat = mix(0.7f, 0.8f);
    s.sheet = mix(0.80f, 1.1f), s.sheet_size = mix(0.13f, 0.17f), s.clumps = mix(0.15f, 0.25f) * from, s.clump_size = mix(0.018f, 0.030f), s.grains = from, s.spread = mix(0.10f, 0.12f);
    w.up = mix(0.9f, 1.5f), w.side = mix(0.9f, 1.5f), w.fan = mix(0.26f, 0.38f), w.force = mix(0.8f, 1.0f) * from;
    return w;
}

// The snow a blade rolls before it: a line of places along it, each with the size of the heap there.
struct PileRow {
    V3 at, out;               // world: the foot of the blade; unit vector the heap lies toward
    float width = 0, height = 0;
    float along = 0;          // where along the blade, metres (its lumps go with the blade)
};

struct WheelPose {
    V3 at, axle;              // middle, world; unit vector
    float radius = 0.45f, half_width = 0.16f, turned = 0;
    float packed = 0.5f;      // how much snow sticks, 0..1
};

// A link of a tank's track. All links of one track carry the same snow in the same places: the game moves each by half a step and then puts it
// back where the one before it was, so whatever is a link's own would jump.
struct LinkPose {
    V3 middle, x, y, z;       // of its box, world; unit vectors: along the track, across it, inward (where its tooth is)
    float half[3] = {};       // metres
    float packed = 0.5f;
};

// How much snow a wheel carries: more with every metre through snow, first between the lugs, in the end rim and all; bare ground
// takes it off again.
struct TyreSnow {
    double metres = 0; // through deep snow, as if in one go
    static constexpr double kMost = 1500;
    void roll(double way, double snow) // way: metres rolled; snow: how much lies there, 0..1
    {
        if (snow > 0.05) metres = std::fmin(metres + way * std::fmin(snow, 1.0), kMost);
        else metres *= std::exp(-way / 60);
    }
    float packed() const { return metres < 0.5 ? 0.0f : float(1.0 - std::exp(-std::pow(metres / 110, 0.6))); } // 40 m 0.42, 150 m 0.70, 500 m 0.92
};

unsigned clods_texture(); // the shapes of clods (snow_clods.h), bound where it is made

class Spray {
public:
    using Log = void (*)(const char*);
    explicit Spray(Log log) : log_(log) {}
    static constexpr int kMostEvents = 1024, kPowder = 3, kSheet = 5, kClumps = 7, kGrains = 16; // of each event
    bool init();
    // Into `framebuffer` (its draw buffers as they are), over the lit picture. depth: the scene's. The powder is worked out at a
    // quarter of the size, and put over the picture without spilling over the edges of what stands in front.
    void draw(unsigned framebuffer, const Frame& f, const Look& look, V3 eye, const std::vector<SprayEvent>& events, const SprayStyle& style, V3 wind, unsigned noise,
              unsigned depth);
    // The heap, into the surfaces before they are lit: draw buffers 0 colour, 1 normals; the depth is tested and written. Its lumps
    // go with the blade and roll over as it is pushed on (rolled: how far, radians).
    static constexpr int kMostRows = 256;
    void pile(const Frame& f, V3 eye, const std::vector<PileRow>& rows, float rolled, unsigned noise);
    // Snow in the tyres, onto the surfaces' colour (the only draw buffer) before they are lit.
    void wheels(const Frame& f, V3 eye, const std::vector<WheelPose>& wheels, unsigned noise, unsigned depth, unsigned normal);
    // ... and on the links of a track. (at most kMostLinks: the first of them)
    static constexpr size_t kMostLinks = 384;
    void links(const Frame& f, V3 eye, const std::vector<LinkPose>& links, unsigned noise, unsigned depth, unsigned normal);

private:
    Log log_;
    bool init_ = false, ready_ = false;
    unsigned spray_ = 0, tyre_ = 0, link_ = 0, over_ = 0, pile_ = 0, pile_clods_ = 0, pile_shade_ = 0, vao_ = 0, events_ = 0, rows_ = 0, grains_ = 0, small_ = 0, small_fb_ = 0;
    int small_w_ = 0, small_h_ = 0;
};

} // namespace xmas
