#pragma once
#include "snow_math.h"

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace xmas {

// One skinned mesh as the game draws it: vertices of 52 bytes (position first, at 36 two bones and their two weights).
struct SkinDraw {
    unsigned vertices = 0;            // buffer
    int indices = 0;                  // how many (tells meshes apart when a buffer's name is used again)
    float world[16] = {};             // into graphics space
    std::vector<float> bones;         // 4x4 each
};

struct Sole {
    struct Point {
        float at[3], bone[2], weight[2];
    };
    std::array<Point, 8> points{};    // spread over the sole
    float length = 0, width = 0;      // metres
    int toe = 0, heel = 0;            // the points furthest to the front and the back
};
struct Soles {
    bool found = false;
    Sole foot[2];
    Sole::Point top{};                // the highest point of the mesh, and how high it is over the soles when standing
    float tall = 0;
    static constexpr int kSkin = 12;
    std::array<Sole::Point, kSkin> skin{}; // places spread over the whole mesh, feet or not
    bool sampled = false;
};
// Looks for two soles at the bottom of a mesh standing upright. found = false: not a character's legs.
Soles find_soles(const uint8_t* vertices, size_t count);

// Where a point of the mesh is, less `offset`.
V3 skin_point(const SkinDraw& d, const Sole::Point& p, V3 offset);

// A step.
struct Plant {
    V3 at;                            // world: the middle of the sole
    float forward[2] = {0, 1};        // unit vector, x and z
    float side = 1;                   // 1 right, -1 left
    float length = 0.27f, width = 0.10f;
    float force = 1;                  // 1 walking, more after a fall
};

class FootTracker {
public:
    using Ground = std::function<bool(V3 at, double& height)>; // the ground's height there; false: not known
    // One frame: the characters' meshes with the soles found in each. Steps are added to `out`.
    void step(const std::vector<SkinDraw>& draws, const std::vector<const Soles*>& soles, V3 offset, double dt, const Ground& ground,
              std::vector<Plant>& out);
    // Whether someone within reach of this place is being followed (their steps come from here).
    bool follows(V3 at) const;
    struct Place {
        V3 at;
        bool down = false;            // the feet on the ground the tracker knows: not in the air, not on a deck over it
    };
    std::vector<Place> places() const; // of everyone being followed
    size_t by_body() const
    {
        size_t n = 0;
        for (const Walker& w : walkers_) n += w.by_body;
        return n;
    }

private:
    struct Foot {
        V3 print;                     // where it last left one
        bool printed = false;
        double peak = 0;              // how high it went since it left the ground
        bool lifted = false;
    };
    struct Walker {
        Foot foot[2];
        V3 at, body;
        V3 going;                     // the body's speed, smoothed
        V3 stepped;                   // where the body was at the last step
        double floor = 0;             // how high a standing sole is (over the body's origin, or over the known ground)
        double air = 0, highest = 0;  // seconds and metres off the ground
        double rest = 0;              // seconds without going anywhere
        bool seen = false, grounded = false, by_body = false, shuffled = false, down = false;
        double age = 0;
    };
    std::vector<Walker> walkers_;
    int facing_ = -3; // which way the meshes look, from how people walk: below 0 against their z
};

} // namespace xmas
