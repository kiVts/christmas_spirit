// Christmas Spirit: the snow map, a sharp picture of the ground around the camera that stays fixed to the world.
//
// - ground: the height of the highest standing thing at each place (terrain, buildings), 3.5 cm apart over 72 m. What is
//   below it is under a roof.
// - far: the same, 28 cm apart over 287 m: roofs of large and distant buildings.
// - movers: the top and the underside of everything that moves (vehicles, wheels, crates, cargo), every frame, and of what
//   rolls or spins by itself (no snow stays on that).
// - lay: how deep the snow lies at each place when there is most of it, 7 cm apart: drifts against walls and in hollows,
//   thin patches the wind keeps bare; and how much open sky is above.
// - tracks: where an underside or a foot pressed into the snow, 1.75 cm apart: feet a little, wheels packed flat (up to
//   0.6), dragged and plowing things cleared (1); and the ridges those push up beside and in front of them. Snowfall
//   fills them up again, slowly.
// - wide tracks: the same, 11 cm apart over 459 m, so that they are still there further away and on the way back.
// All drawn from the meshes the game itself draws from above each frame for its own map of roofs.
#pragma once
#include "snow_clock.h"
#include "snow_math.h"
#include "snow_tracks.h"

#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace xmas {

// One mesh as the game draws it: positions (three floats) first in a vertex of 28 bytes, 16-bit indices.
struct MeshDraw {
    unsigned vertices = 0, indices = 0; // buffers
    int first = 0, count = 0;
    float world[16] = {};               // into graphics space
};

// Tells what moves from what stands: the same mesh in another place than a frame ago. What has moved once stays a mover
// (a parked vehicle isn't ground). A mover that rolls (turns more than its way allows a body to) or spins is a roller.
class Movers {
public:
    enum Kind : char { stands, moves, rolls };
    // offset: graphics space minus the world. Fills `kind` (one per draw); true when the set of movers grew.
    struct Way {                  // since the frame before
        V3 moved;
        bool scrapes = false;     // slides over the ground: moves and doesn't roll
    };
    bool sort(const std::vector<MeshDraw>& draws, V3 offset, double dt, std::vector<char>& kind, std::vector<Way>* ways = nullptr);
    bool is_mover(const MeshDraw& d) const;
    size_t count() const { return movers_; }
    // Whether a vertex buffer belongs to something that moves (or has moved): a vehicle's, wherever it is drawn.
    bool moves_with(unsigned vertices) const { return moving_.count(vertices) != 0; }
    struct State { V3 speed; double spin = 0, rolled = 0; bool mover = false, roller = false, rolling = false; };
    State state(const MeshDraw& d) const;
    int take_shifts() { return std::exchange(shifts_, 0); }
    // For the log: what has just been told to be a wheel or something that scrapes.
    struct Change { unsigned mesh; size_t count; V3 at; double speed, spin, rolled, dragged; const char* to; };
    std::vector<Change> take_changes() { return std::exchange(changes_, {}); }

private:
    struct Pose {
        double at[3];
        float turn[9];
    };
    static constexpr size_t kInstances = 256;
    struct Mesh {
        std::vector<Pose> now, before;
        std::vector<Pose> first;  // where they were when they came into sight
        uint64_t frame = 0;
        double seen = 0;          // seconds, as clock_
        unsigned vertices = 0;
        size_t count = 0;         // of them in this frame
        int moves = 0;            // frames in which it moved, less those in which it didn't
        V3 way, turned;           // since the last frame, the average of them
        V3 speed, spin, rolled;   // smoothed; turns added up, as an axis
        double slid = 0;          // metres a wheel went without turning
        double dragged = 0;       // metres along the ground since it last turned noticeably
        V3 tilted;                // its turns since then, also those too slow to be rolling
        bool drags = false;       // goes along without turning: a shovel, a blade, a hull
        bool rolling = false;     // just now
        bool stepped = false, drifted = false, watched = false;
        bool mover = false, roller = false;
    };
    std::vector<Mesh*> seen_;
    std::vector<Change> changes_;
    int astray_ = 0;
    static uint64_t key(const MeshDraw& d);
    std::unordered_map<uint64_t, Mesh> meshes_;
    std::unordered_set<unsigned> moving_; // vertex buffers
    uint64_t frame_ = 0;
    double clock_ = 0;        // seconds of frames so far
    size_t movers_ = 0;
    int shifts_ = 0;
    uint64_t stood_ = 0;      // the last frame with something standing still
};

// A footprint to press.
struct Footprint {
    V3 at;                      // world
    float forward[2] = {0, 1};  // unit vector, x and z
    float side = 1;             // 1 right, -1 left
    float length = 0.27f, width = 0.10f;
    float apart = 0;            // metres to its side of `at` (when only the middle of the body is known)
};

// What the passes need to look something up in the map (camera-relative metres in, see kMapLookup).
struct MapView {
    unsigned ground = 0, movers = 0, tracks = 0, lay = 0, far_ground = 0, wide_tracks = 0; // textures; 0: not there
    float wide_eye[2] = {}, wide_torus[2] = {}; // as eye and torus, in the wide tracks
    float far_eye[2] = {};   // the camera's place in the far map, 0..1
    float far_top = 0;       // height above the camera of its depth 0
    float lay_at[3][2] = {};  // where the three patterns of the snow's depth start at the map's corner
    float eye[2] = {};       // the camera's place in the map, 0..1
    float torus[2] = {};     // where the tracks' texture starts
    float ground_top = 0;    // height above the camera of ground depth 0
    float movers_at = 0;     // height above the camera of mover height 0
};

// Why the things around leave tracks or don't (the `timings` setting): one part a row.
struct TrackReport {
    struct Part {
        bool wheel = false;                // else the lowest of what doesn't roll
        unsigned mesh = 0;                 // its vertex buffer
        V3 at;                             // the wheel's middle; where the other one is lowest
        double speed = 0, spin = 0, rolled = 0;
        bool mover = false, roller = false, rolling = false, scrapes = false;
        bool ground = false;               // known below it
        double gap = 99;                   // its lowest point over the ground, metres; 99: not in the map
        double track = 0, behind = 0;      // pressed below it, and where it was a second ago: 0..1
        const char* why = "";
    };
    std::vector<Part> parts;
    std::vector<Movers::Change> changes;
    bool fresh = false;                    // the heights are from the last moments
    int meshes = 0, stand = 0, move = 0, wheels = 0, scrape = 0, slow = 0, turning = 0;
    int frames = 0, shifts = 0, redraws = 0, jumps = 0, presses = 0; // since the last report
    double land = 0, map_off = 0;          // share of the map with ground; the camera from the map's middle, metres
};
const char* why_track(const TrackReport::Part& p);

class GroundMap {
public:
    using Log = void (*)(const char*);
    explicit GroundMap(Log log) : log_(log) {}
    // For the log (the caller resets them): glass meshes offered for the far map, those of the part drawn, far maps made.
    int glass_offered = 0, glass_drawn = 0, far_made = 0;
    SnowClock* clock = nullptr; // the parts of frame() are timed with it

    static constexpr int kCells = 2048, kTrackCells = 4096, kSnap = 64;
    static constexpr int kSharpCells = 2048; // the sharp tracks: 3.5 cm, the snow map's own cells (the wide ones: kTrackCells)
    static constexpr double kCell = 0.035, kSize = kCells * kCell;        // metres
    static constexpr double kGroundAbove = 200, kGroundRange = 400;       // heights the ground map covers, around the camera
    static constexpr int kLayCells = 1024, kFarCells = 1024;
    static constexpr double kFarCell = 0.28, kFarSize = kFarCells * kFarCell;
    static constexpr double kWideCell = 0.112, kWideSize = kTrackCells * kWideCell;

    // One frame, in the middle of the game's drawing (every GL state is put back by the caller's SavedState).
    // lying: how much of its full depth the snow has, 0..1; refill: how fast tracks fill up, share per second; noise: a
    // tiling 256 x 256 noise (R, G). False: no map.
    // wide: what the game drew into its shadow maps, for the far map. It is built a part at a time: frame() takes the meshes
    // of wide_part() (-1: none for now); empty: no shadow maps were seen.
    static constexpr int kFarParts = FarParts::kParts;
    int wide_part() const { return far_parts_.recording(); }
    static int part_of(const MeshDraw& d) { return FarParts::part_of(d.vertices, d.first); }
    bool frame(const std::vector<MeshDraw>& draws, const std::vector<MeshDraw>& wide, V3 eye, V3 offset, unsigned noise, double lying, double dt, double refill, const std::vector<Footprint>& feet,
               bool press);
    MapView view(V3 eye) const;
    // After the main view's glass, in the same frame (its buffers are gone with the world): the glass of the part frame()
    // drew goes into the far map too; the shadow maps have none. Then the far map made over the last frames takes the old
    // one's place, if it is complete. Every frame; GL only when wants_glass() (the caller saves the state).
    bool wants_glass() const { return init_ && !off_ && far_parts_.glass() >= 0; }
    void glass(const std::vector<MeshDraw>& glass, V3 offset);
    void prepare() { init(); }
    void new_world(); // forgets everything, tracks far away too
    void melt();      // the tracks are gone, here and far away; what is a vehicle stays known
    bool moves_with(unsigned vertices) const { return movers_.moves_with(vertices); }
    // A few times a second, right after frame(), with its draws and offset. Never waits: the heights are a moment old.
    void report(const std::vector<MeshDraw>& draws, V3 offset, V3 eye, TrackReport& out);
    struct Around { size_t meshes = 0, movers = 0, wheels = 0, scraping = 0; };
    Around around() const // in the last frame
    {
        Around a;
        a.meshes = mover_.size();
        for (size_t i = 0; i < mover_.size(); ++i)
            a.movers += mover_[i] != Movers::stands, a.wheels += mover_[i] == Movers::rolls, a.scraping += i < ways_.size() && ways_[i].scrapes;
        return a;
    }
    size_t kept_tiles() const { return store_.count() + kept_.size(); }

    // Any thread: whether there is snow under someone's feet at this place (world; heights from the last second or so).
    bool open_ground(V3 at) const;
    bool height(V3 at, double& y) const; // of the ground there; false: not known
    bool cleared(V3 at) const;           // plowed or scraped: next to no snow left there (from a fraction of a second ago)
    bool high_up(V3 eye) const { return known_ground_ && eye.y - ground_y_ > 30; } // over the last ground seen
    float land() const { return land_; } // share of the map with anything in it

private:
    bool init();
    void draw_meshes(const std::vector<MeshDraw>& draws, bool movers, V3 offset, long long cx, long long cz, double top, double range,
                     double half_size, bool sweep = false);
    bool target(unsigned color, unsigned depth);
    bool redraw(const std::vector<MeshDraw>& draws, V3 eye, V3 offset); // the next ground map
    bool bake(unsigned noise, int from, int rows);                      // ... and how the snow lies on it
    void read_back();
    void take_heights();
    void read_tracks(double dt);
    static void lay_start(long long cx, long long cz, float (&at)[3][2]);
    void follow_tiles(V3 eye);
    void collect_tiles(bool wait);
    void fail(const char* why);
    void far_complete(); // the far map just made takes the old one's place

    Log log_;
    bool init_ = false, off_ = false, valid_ = false, have_movers_ = false, logged_ = false, far_valid_ = false;
    float land_ = 1;
    bool known_ground_ = false; // where the camera has been without a jump
    double ground_y_ = 0;
    V3 last_eye_;
    unsigned vao_ = 0, empty_vao_ = 0, fb_ = 0, heights_ = 0, press_ = 0, clear_ = 0, fill_ = 0, shrink_ = 0, bake_ = 0, widen_ = 0;
    unsigned ground_ = 0, movers_tex_ = 0, tracks_ = 0, wide_tracks_ = 0, lay_ = 0, far_ = 0, small_ = 0, pack_ = 0;
    unsigned next_ground_ = 0, next_lay_ = 0, next_far_ = 0; // being made, a little every frame
    long long cx_ = 0, cz_ = 0;       // the map's centre, in cells
    double ground_base_ = 0;          // world height of the ground map's top
    double movers_base_ = 0;          // world height of mover height 0
    double ground_age_ = 0, fill_due_ = 0, far_age_ = 0, far_base_ = 0;
    long long far_cx_ = 0, far_cz_ = 0;
    static constexpr int kBakeSteps = 8;
    int next_step_ = -1;              // rows of next_lay_ done, in steps; -1: nothing being made
    bool again_ = false;              // something turned out to be a mover meanwhile
    long long next_cx_ = 0, next_cz_ = 0, next_far_cx_ = 0, next_far_cz_ = 0;
    double next_base_ = 0, next_far_base_ = 0;
    FarParts far_parts_;
    int far_drawing_ = -1;            // the part of the far map other lists than the frame's draws are drawn for

    // The wide tracks are tiles; what goes out of reach is kept in the store.
    static constexpr int kTiles = kTrackCells / TrackStore::kTile; // a side
    static constexpr double kTileSize = TrackStore::kTile * kWideCell;
    struct Slot {
        long long x = 0, z = 0;
        bool used = false, pressed = false;
    };
    Slot slots_[kTiles][kTiles];
    long long tile_x_ = 0, tile_z_ = 0;
    bool tiles_valid_ = false;
    uint64_t filled_ = 0;             // in 1/255, since the start
    TrackStore store_;
    struct Kept {                     // on its way from the graphics card
        long long x, z;
        size_t at;
        unsigned buffer;
        void* fence;
        uint64_t filled;
    };
    std::vector<Kept> kept_;
    Movers movers_;
    std::vector<char> mover_;
    std::vector<Movers::Way> ways_;
    const std::vector<MeshDraw>* sorted_ = nullptr; // this frame's draws (mover_ and ways_ belong to them), while drawing

    static constexpr int kSmall = 256;
    void* fence_ = nullptr;
    long long fence_cx_ = 0, fence_cz_ = 0;
    double fence_base_ = 0;
    mutable std::mutex lock_;
    std::vector<float> coarse_;       // ground heights (world), kSmall x kSmall
    long long coarse_cx_ = 0, coarse_cz_ = 0;
    unsigned gaps_ = 0, small_gaps_ = 0, pack_gaps_ = 0;
    void* gaps_fence_ = nullptr;
    long long gaps_cx_ = 0, gaps_cz_ = 0, coarse_gaps_cx_ = 0, coarse_gaps_cz_ = 0;
    double gaps_at_ = 0, coarse_gaps_at_ = 0; // when they were drawn, seconds
    std::vector<float> coarse_gaps_;  // wheels, what slides, anything that moves: lowest over the ground
    bool gaps_drawn_ = false;
    int frames_ = 0, redraws_ = 0, jumps_ = 0, presses_ = 0;
    unsigned shrink_tracks_ = 0, small_tracks_ = 0, pack_tracks_ = 0;
    void* tracks_fence_ = nullptr;
    long long tracks_cx_ = 0, tracks_cz_ = 0, coarse_tracks_cx_ = 0, coarse_tracks_cz_ = 0;
    double tracks_age_ = 0;
    bool tracks_changed_ = true;
    // What the tracks were last pressed from. The press only ever deepens (a maximum), so pressing again from the same
    // movers, ground and depth of snow changes nothing: then it is left out.
    uint64_t press_key_ = 0;
    int press_redraws_ = -1;
    float press_lying_ = -1;
    bool press_due_ = true;
    std::vector<uint8_t> coarse_tracks_; // how much is pressed or cleared, kSmall x kSmall
};

// GLSL: looking things up in the snow map.
#define XMAS_MAP R"(
uniform sampler2D map_ground;   // depth: 0 highest .. 1 lowest or nothing
uniform sampler2D map_movers;   // top, minus underside; top of what rolls; minus underside of what scrapes
uniform sampler2D map_tracks;
uniform sampler2D map_far;      // as map_ground, coarse and wide
uniform int use_far;
uniform vec3 map_far_eye;       // the camera's place in it, height above the camera of its depth 0
uniform int use_map, use_movers;
uniform vec4 map_eye;           // the camera's place in the map (0..1), the tracks' start
uniform vec2 map_heights;       // above the camera: ground depth 0, mover height 0
const float MAP_SIZE = 71.68, MAP_RANGE = 400.0;
vec2 map_uv(vec3 rel) { return map_eye.xy + rel.xz / MAP_SIZE; }
// 1 in the map, fading to 0 at its edge.
float in_map(vec2 uv) { vec2 d = abs(uv - 0.5); return use_map == 0 ? 0.0 : 1.0 - smoothstep(0.43, 0.465, max(d.x, d.y)); }
float ground_at(vec2 uv) {      // height above the camera of the highest standing thing
    float d = textureLod(map_ground, uv, 0.0).r;
    return d >= 1.0 ? -1e5 : map_heights.x - d * MAP_RANGE;
}
float mover_top(vec2 uv) { return use_movers == 0 ? -1e5 : textureLod(map_movers, uv, 0.0).r + map_heights.y; }
// Share of open sky as far as the coarse map knows: for what is beyond the sharp one.
// slope: how the surface there rises along x and z; uphill is no roof.
float far_open(vec3 rel, vec2 slope) {
    if (use_far == 0) return 1.0;
    vec2 uv = map_far_eye.xy + rel.xz / 286.72;
    if (any(lessThan(uv, vec2(0.004))) || any(greaterThan(uv, vec2(0.996)))) return 1.0;
    float open = 0.0;
    for (int i = 0; i < 4; ++i) {
        vec2 at = (floor(uv * 1024.0 + vec2(i < 2 ? -0.5 : 0.5, (i & 1) == 0 ? -0.5 : 0.5)) + 0.5) / 1024.0;
        float d = textureLod(map_far, at, 0.0).r, up = dot(slope, (at - uv) * 286.72);
        open += d >= 1.0 ? 0.25 : 0.25 - 0.25 * smoothstep(0.6, 1.1, map_far_eye.z - d * MAP_RANGE - rel.y - up);
    }
    return open;
}
vec2 track_at(vec2 uv) { return textureLod(map_tracks, uv + map_eye.zw, 0.0).rg; } // pressed, ridge
float pressed(vec2 uv) { return track_at(uv).r; }
)"

// GLSL: how deep the snow lies in the open when there is most of it, metres: three patterns of unrelated sizes (about 16,
// 5 and 2 m across), turned against each other, so nothing repeats in sight. m: metres from the map's corner.
#define XMAS_DEPTH R"(
uniform sampler2D depth_noise;
uniform vec2 lay_at[3];
float depth_in_the_open(vec2 m) {
    float a = texture(depth_noise, lay_at[0] + vec2(0.9211 * m.x - 0.3894 * m.y, 0.3894 * m.x + 0.9211 * m.y) / 131.0).r;
    float b = texture(depth_noise, lay_at[1] + vec2(0.5403 * m.x + 0.8415 * m.y, -0.8415 * m.x + 0.5403 * m.y) / 43.0 + (a - 0.5) * 0.25).g;
    float c = texture(depth_noise, lay_at[2] + vec2(-0.2272 * m.x + 0.9738 * m.y, -0.9738 * m.x - 0.2272 * m.y) / 13.7 + (b - 0.5) * 0.2).r;
    float n = smoothstep(0.22, 0.80, a * 0.45 + b * 0.35 + c * 0.20);
    return mix(0.014, 0.115, n * n * (1.6 - 0.6 * n));
}
)"

void set_map(unsigned program, const MapView& view, int first_unit, int far_unit); // three texture units and one; program current
void set_wide_tracks(unsigned program, const MapView& view, int unit);
void set_depth(unsigned program, const MapView& view, unsigned noise, int noise_unit);

} // namespace xmas
