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
#include "snow_melt.h"
#include "snow_share.h"
#include "snow_share_store.h"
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
    int total = 0;                      // indices of the whole mesh (0: not known)
    float world[16] = {};               // into graphics space
};

// Tells what moves from what stands: the same mesh in another place than a frame ago. What has moved once stays a mover
// (a parked vehicle isn't ground). A mover that rolls (turns more than its way allows a body to) or spins is a roller.
class Movers {
public:
    enum Kind : char { stands, moves, rolls };
    // offset: graphics space minus the world. Fills `kind` (one per draw); true when the set of movers grew.
    struct Way {                  // since the frame before
        V3 moved, turned;         // (turned: about this axis, so many radians)
        bool scrapes = false;     // slides over the ground: moves and doesn't roll
        bool glides = false;      // a board, a ski, a sled: it packs the snow under it as a wheel does, it doesn't clear it
        bool works = false;       // a blade with snow before it: it trembles and hops, and clears all the same
        bool thin = false;        // ... a sheet: seen from above it has next to no area, its edges are drawn as well
    };
    bool sort(const std::vector<MeshDraw>& draws, V3 offset, double dt, std::vector<char>& kind, std::vector<Way>* ways = nullptr);
    bool is_mover(const MeshDraw& d) const;
    size_t count() const { return movers_; }
    // Whether a vertex buffer belongs to something that moves (or has moved): a vehicle's, wherever it is drawn.
    bool moves_with(unsigned vertices) const { return moving_.count(vertices) != 0; }
    // The game itself says where it was a tick ago and where it is now, for all it draws, however far away: what isn't in the same
    // place moves, from its first frame on (a ship's far end, that this map never sees, included).
    struct Name {
        unsigned vertices = 0, indices = 0;
        int total = 0;
        uint64_t key() const { return (uint64_t(vertices) << 32 | indices) ^ uint64_t(uint32_t(total)) * 0x9e3779b97f4a7c15ull; }
    };
    static float elsewhere(const float* before, const float* now); // (4 x 4 each) how far it went, metres; 0: nowhere
    void told(const Name& mesh, float far_); // it moves
    bool known(const Name& mesh);       // it has moved (asked for all that is drawn: what isn't for long is forgotten)
    size_t told_count() const { return told_.size(); }
    bool believes() const { return astray_told_ < kMostAstray; } // (else what the game said didn't hold: only what is seen counts)
    void forget() { *this = Movers{}; }
    // turns: about which axis it rolls and how fast (world; radians a second); whirl: the same about an upright axis, + or -.
    // part: a number of its own for each thing drawn, for as long as it is (0: none); came: goes up when nothing of this mesh was drawn for a
    // moment (its buffers' names may be another mesh's since).
    struct State { V3 speed, turns; double spin = 0, rolled = 0, whirl = 0; bool mover = false, roller = false, rolling = false, drags = false; uint32_t part = 0; uint64_t came = 0; };
    State state(const MeshDraw& d, const V3* at = nullptr) const; // at: where it is in the world (of several alike, that one's own speed, whirl and number)
    // Told by whoever looks at shapes (snow_gather.h). part: State::part; 0: all of this mesh.
    void set_glides(const MeshDraw& d, uint32_t part, bool glides);
    void set_works(const MeshDraw& d, uint32_t part, bool works, bool thin = false);
    void set_link(const MeshDraw& d); // a link of a tank's track: presses the snow as a wheel does, however it goes (towed, or sliding with its tracks locked)
    void later(double dt) { since_ += dt; } // a frame in which sort() isn't asked
    int take_shifts() { return std::exchange(shifts_, 0); }
    // For the log: what has just been told to be a wheel or something that scrapes.
    struct Change { unsigned mesh; size_t count; V3 at; double speed, spin, rolled, dragged; const char* to; };
    std::vector<Change> take_changes() { return std::exchange(changes_, {}); }

private:
    struct Pose {
        double at[3];
        float turn[9];
        double whirl = 0;         // how fast it goes round about an upright axis, smoothed: radians a second, + or -
        // Its own, whatever others of its mesh do: a second plow of the same make, the same block as a side plate or on the roof.
        uint32_t part = 0;
        V3 way, speed;            // since the last frame; smoothed
        double dragged = 0;       // metres along the ground since it last turned noticeably
        V3 tilted;                // its turns since then, also those too slow to be rolling
        bool drags = false;       // goes along without turning: a shovel, a blade, a hull
        bool glides = false, works = false, thin = false; // see Way
        mutable bool taken = false; // (it is one of this frame's already)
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
        double whirled = 0, whirl = 0; // about an upright axis since the last frame; smoothed, a second
        double slid = 0;          // metres a wheel went without turning
        double dragged = 0;       // the most any of them has
        bool drags = false;       // one of them does: a new one is taken for the same
        uint64_t came = 0;        // the frame it came into sight in, after one without it
        mutable size_t asked = 0; // (where state() found the last one)
        bool rolling = false;     // just now
        bool stepped = false, drifted = false, watched = false;
        bool mover = false, roller = false, link = false;
        bool by_word = false, said_far = false; // a mover because the game said so; said to have gone some way just now
        int stood = 0;            // frames in which it was said to go some way and was where it had been
    };
    std::vector<Mesh*> seen_;
    std::vector<Change> changes_;
    int astray_ = 0;
    static uint64_t key(const MeshDraw& d);
    std::unordered_map<uint64_t, Mesh> meshes_;
    std::unordered_set<unsigned> moving_; // vertex buffers
    struct Told {
        double drawn = 0, far_at = -1e9;  // when it was last drawn, and last went more than a little in a tick
        unsigned vertices = 0;
    };
    std::unordered_map<uint64_t, Told> told_; // Name::key()
    static constexpr int kMostAstray = 6;
    int astray_told_ = 0;                 // things said to move all the time that stood in one place
    uint64_t frame_ = 0;
    uint32_t parts_ = 0;      // numbers given so far
    double since_ = 0;        // seconds since sort()
    std::vector<int> pose_of_; // by draw: which of its mesh's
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
    unsigned water = 0;      // water on the ground, laid out as the tracks: depth, melted, wet, warmth
    float wide_eye[2] = {}, wide_torus[2] = {}; // as eye and torus, in the wide tracks
    unsigned distant = 0;    // the distant tracks; 0: not there
    float distant_eye[2] = {}, distant_torus[2] = {};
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
    // What lands on the snow in the next frame() and melts it (taken by it).
    std::vector<MeltSpot> poured;

    static constexpr int kCells = 2048, kTrackCells = 4096, kSnap = 64;
    static constexpr int kSharpCells = 2048; // the sharp tracks: 3.5 cm, the snow map's own cells (the wide ones: kTrackCells)
    static constexpr double kCell = 0.035, kSize = kCells * kCell;        // metres
    static constexpr double kGroundAbove = 200, kGroundRange = 400;       // heights the ground map covers, around the camera
    static constexpr int kLayCells = 1024, kFarCells = 1024;
    static constexpr double kFarCell = 0.28, kFarSize = kFarCells * kFarCell;
    static constexpr double kWideCell = 0.112, kWideSize = kTrackCells * kWideCell;
    // The distant tracks: what was cleared, as far as it is seen from a hill or from the air (some 860 m to each side).
    static constexpr int kDistantCells = 4096;
    static constexpr double kDistantSize = kDistantCells * kWideCell * kDistantOf;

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
    bool stepped() const { return stepped_; } // the last frame() was one for what moves (see kQuickFrame)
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
    // For each mesh of the main view: what the game says of it (see Movers::Name). True: it is one that moves, or has moved.
    bool vehicle(const Movers::Name& mesh, const float* before, const float* now)
    {
        if (movers_.believes() && before && now)
            if (const float apart = Movers::elsewhere(before, now); apart > 0) return movers_.told(mesh, apart), true;
        return movers_.moves_with(mesh.vertices) || movers_.known(mesh);
    }
    Movers::State state(const MeshDraw& d, const V3* at = nullptr) const { return movers_.state(d, at); }
    void set_glides(const MeshDraw& d, uint32_t part, bool glides) { movers_.set_glides(d, part, glides); }
    void set_works(const MeshDraw& d, uint32_t part, bool works, bool thin = false) { movers_.set_works(d, part, works, thin); }
    void set_link(const MeshDraw& d) { movers_.set_link(d); }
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

    // --- tracks shared through the server (snow_share.h: tiles of 256 x 256 sharp cells on a world-fixed grid) ---
    // With `sharing` on, tiles pressed here are read back (a few times a second at most, never waited for) and handed over by
    // take_pressed(); cells from elsewhere go into the maps with put_shared() (the higher value of each cell, as the press).
    bool sharing = false;
    struct PressedTile {
        int32_t x = 0, z = 0;
        std::vector<uint8_t> cells; // share::kBytes: pressed, ridge (at this map's snow count)
    };
    void take_pressed(std::vector<PressedTile>& out);
    // What was pressed here until now is handed over as well (this game was alone, and hosts others from now on): around the camera as it is,
    // farther away as the wide tracks have it, the nearest first, some a second.
    void share_all();
    // The shared tiles come from somewhere else from now on, with versions of their own: each goes in again.
    void share_anew();
    // Whether cells of `version` still have to go into the sharp or the wide tracks here (the tile is in reach of one and
    // what is there is another version, or the map moved over it since).
    bool wants_shared(int32_t x, int32_t z, uint32_t version) const;
    void put_shared(int32_t x, int32_t z, const uint8_t* cells, uint32_t version) { put_shared(x, z, cells, nullptr, version); }
    // The same for a tile's far form (snow_share.h wide_of()): only for the wide map, with versions of its own.
    bool wants_wide(int32_t x, int32_t z, uint32_t version) const;
    void put_wide(int32_t x, int32_t z, const uint8_t* wide, uint32_t version) { put_shared(x, z, nullptr, wide, version); }
    // A tile's far form for the distant tracks: wanted where the wide ones don't reach (or soon won't). Changes with distant_epoch().
    bool wants_distant(int32_t x, int32_t z, uint32_t version) const;
    void put_distant(int32_t x, int32_t z, const uint8_t* wide, uint32_t version);
    uint64_t distant_epoch() const { return distant_epoch_; }
    // This game's own cells (read back from its map) made the tile's version `after` from `before`: where a map held `before`
    // (or nothing, for 0), it holds `after` now; where it held another version, that one still has to go in.
    void shared_is(int32_t x, int32_t z, uint32_t before, uint32_t after);
    // Snow that fell (steps of 1/255) taken off the tracks as the refill does; in multiplayer the host's count drives it.
    void fill_by(uint64_t steps) { fill_due_ += double(steps); }
    uint64_t filled() const { return filled_; }
    // Sharp tiles within `radius` metres of `eye` (world), nearest first.
    static void tiles_near(V3 eye, double radius, std::vector<std::pair<int32_t, int32_t>>& out, bool square = false); // (square: as far to each side)
    void centre(long long& x, long long& z) const { x = cx_, z = cz_; } // of the sharp map, in its cells
    // Changes whenever a shared tile may have to go in again (a map moved, or forgot what it had): unchanged, and nothing
    // new came in, nothing new is wanted.
    uint64_t share_epoch() const { return share_epoch_; }
    unsigned own_tracks() const { return own_; }                       // (for the checks)
    bool sharing_all() const { return all_due_ || all_look_ || !all_.empty(); } // (as well: share_all() isn't done yet)
    size_t shared_counts(size_t& reads, size_t& dirty) const { reads = reads_.size(), dirty = dirty_.size(); return sharp_put_.size() + wide_put_.size(); }

    // Any thread: whether there is snow under someone's feet at this place (world; heights from the last second or so).
    bool open_ground(V3 at) const;
    bool height(V3 at, double& y) const; // of the ground there; false: not known
    bool lane(V3 at) const;              // looks clear, though some may have fallen into it since
    double pressed(V3 at) const;         // 0 untouched (or not known), about 0.6 a wheel's track, 1 cleared (from a fraction of a second ago)
    bool cleared(V3 at) const;           // plowed or scraped: next to no snow left there (from a fraction of a second ago)
    int snow_seen(V3 at) const;          // where a tyre stands: 1 on snow, 0 not (looks clear, under a roof, on something over the ground), -1 too far away to know
    bool high_up(V3 eye) const { return known_ground_ && eye.y - ground_y_ > 30; } // over the last ground seen
    float land() const { return land_; } // share of the map with anything in it

private:
    void put_shared(int32_t x, int32_t z, const uint8_t* cells, const uint8_t* wide, uint32_t version);
    static constexpr double kQuickFrame = 1.0 / 70; // seconds: shorter frames take turns, see frame()
    bool step(const std::vector<MeshDraw>& draws, const std::vector<MeshDraw>& wide, V3 eye, V3 offset, unsigned noise, double lying, double dt, double refill, bool press);
    bool between(const std::vector<MeshDraw>& draws, const std::vector<MeshDraw>& wide, V3 eye, V3 offset, unsigned noise, double lying, double dt, double refill, bool press);
    bool tracks(V3 eye, unsigned noise, double lying, double refill, bool press);
    static double corner_of(long long centre) { return double(centre) * kCell - kSize * 0.5; } // of the map, world metres
    bool standing(const std::vector<MeshDraw>& draws, V3 eye, V3 offset, unsigned noise);
    bool far_away(const std::vector<MeshDraw>& draws, const std::vector<MeshDraw>& wide, V3 eye, V3 offset, bool ok);
    bool draw_movers(const std::vector<MeshDraw>& draws, V3 offset, bool sweep);
    bool out_of_map(V3 eye) const;
    void drawing_state();
    bool init();
    void draw_meshes(const std::vector<MeshDraw>& draws, bool movers, V3 offset, long long cx, long long cz, double top, double range,
                     double half_size, bool sweep = false);
    bool target(unsigned color, unsigned depth);
    // With tracks shared, after target(tracks_, 0): draws go into own_ too (only: own_only), until the next target().
    void with_own(bool own_only);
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
    // Shared tracks: which tiles were pressed (lo/hi: metres from the sharp map's corner), reading them back, and forgetting what
    // was put where the maps moved on (sharp: the map's centre was old_cx/old_cz; wide: one of its tiles changed).
    void mark_pressed(const double (&lo)[2], const double (&hi)[2]);
    // Tiles pressed here go out (as many as pace allows, those whole in the map first); leaving: the map moves from (wx, wz) on
    // this frame: every tile pressed there that won't stay whole in it goes now, before its cells are emptied.
    void read_pressed(long long wx, long long wz, bool leaving);
    void forget_sharp(long long old_cx, long long old_cz, bool all);
    void forget_wide(long long x, long long z);
    void forget_shared();
    void tell_more(std::vector<PressedTile>& out);
    void follow_distant(V3 eye);
    void add_distant(const uint8_t* cells, int n, long long a, long long b); // n x n cells from (a, b) on, in its cells
    // Water and warmth: what was poured spreads, runs downhill, melts snow into the tracks as it goes, and dries.
    bool pour(double dt, double lying, double snowed, unsigned noise, const float (&torus)[2], double (&lo)[2], double (&hi)[2]);
    void pour_far(const std::vector<MeltSpot>& beyond, const float (&wide_torus)[2]);
    void water_moved(double dx, double dz, bool whole, const float (&torus)[2]);
    bool clear_water();
    void mark_slots(double x0, double z0, double x1, double z1);

    Log log_;
    bool init_ = false, off_ = false, valid_ = false, have_movers_ = false, logged_ = false, far_valid_ = false;
    float land_ = 1;
    bool turns_ = false, stepped_ = false; // steps and the frames between take turns; the last frame was a step
    double held_dt_ = 0, tracks_dt_ = 0;   // seconds since the last step, and since the last tracks()
    double fastest_ = 0;                   // metres a second of what is fastest
    std::vector<Footprint> held_feet_;     // for the next tracks()
    std::vector<MeltSpot> held_poured_;
    struct ToPress {                       // what a step leaves for tracks()
        bool due = false, shifted = false, scrapers = false;
        long long old_x = 0, old_z = 0;    // the map's centre before it
        double lo[2] = {1e9, 1e9}, hi[2] = {-1e9, -1e9}; // around what moves, metres from the map's corner
        uint64_t key = 1469598103934665603ull;           // of what moves, see press_key_
        void include(double x, double z, double r)
        {
            const double at[2] = {x, z};
            if (at[0] < -r || at[1] < -r || at[0] > kSize + r || at[1] > kSize + r) return;
            for (int k = 0; k < 2; ++k) lo[k] = std::min(lo[k], at[k] - r), hi[k] = std::max(hi[k], at[k] + r);
        }
    } to_press_;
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
    struct FromSlot { long long x, z; int at[2]; }; // a tile and where it is in the wide tracks
    void keep_slots(const std::vector<FromSlot>& tiles); // on their way into the store
    long long tile_x_ = 0, tile_z_ = 0;
    bool tiles_valid_ = false;
    uint64_t filled_ = 0;             // in 1/255, since the start
    // The distant tracks lie on the same tiles, more of them. What this game pressed comes into them out of the store, as it leaves the wide ones.
    static constexpr int kDistantTile = TrackStore::kTile / kDistantOf, kDistantTiles = kDistantCells / kDistantTile;
    unsigned distant_ = 0, distant_part_ = 0;
    long long distant_x_ = 0, distant_z_ = 0; // the tile in its middle
    bool distant_valid_ = false;
    std::vector<std::pair<long long, long long>> distant_due_; // tiles to take from the store (the last first)
    std::unordered_map<uint64_t, uint32_t> distant_put_;       // the version of each shared tile in it
    uint64_t distant_epoch_ = 0;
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
    static constexpr int kWaterCells = 1024;      // over the sharp map: 7 cm
    static constexpr double kWaterStays = 85;     // seconds after the last drop until it is all dry
    unsigned water_[2] = {}, pour_ = 0, run_ = 0, melted_ = 0, far_melt_ = 0;
    int water_now_ = 0;
    double water_left_ = 0, water_lo_[2] = {}, water_hi_[2] = {}; // the part with water in it, world metres
    double water_told_ = 0, water_dry_ = 0;
    std::vector<MeltSpot> far_heat_;
    double far_heat_due_ = 0;
    bool tracks_changed_ = true;
    struct SharedRead {
        int32_t x, z;
        int ox, oz, w, h; // the part read, in the tile's cells
        unsigned buffer;
        void* fence;
    };
    std::vector<SharedRead> reads_;                       // on their way from the graphics card
    std::unordered_map<uint64_t, double> dirty_;          // tiles pressed since they were last read back
    std::unordered_map<uint64_t, double> read_at_;        // when a tile may be read back again (seconds)
    struct LastRead {
        std::vector<uint8_t> cells;
        double at;
    };
    std::unordered_map<uint64_t, LastRead> last_read_;    // what the last read of a tile found (the same again: not handed on)
    std::vector<unsigned> free_reads_;                    // buffers for reads, kept for the next ones
    std::unordered_map<uint64_t, uint32_t> sharp_put_, wide_put_; // the version of the shared cells each map holds
    std::unordered_map<uint64_t, uint32_t> form_put_; // ... and of the far form the wide one holds
    static constexpr int kShareWide = share::kWideCells; // wide cells a shared tile spans (8.96 m / 11.2 cm)
    unsigned share_put_ = 0, share_tile_ = 0, share_wide_ = 0; // its program; a tile's cells; a tile's wide cells
    unsigned own_ = 0;  // the sharp tracks pressed here, as tracks_ (filled in as it, emptied where the map moves on): what is sent
    bool own_attached_ = false; // own_ is fb_'s second colour attachment now (target() takes it off)
    double share_clock_ = 0;
    // For share_all(): asked for; the tiles still to be handed over (the nearest last), once all is in the store; where the sharp map was then.
    bool all_due_ = false, all_look_ = false;
    std::vector<std::pair<int32_t, int32_t>> all_;
    long long all_x_ = 0, all_z_ = 0;
    double all_at_ = 0;
    uint64_t share_epoch_ = 0;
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
void set_water(unsigned program, const MapView& view, int unit);
void set_wide_tracks(unsigned program, const MapView& view, int unit);
void set_distant_tracks(unsigned program, const MapView& view, int unit);
void set_depth(unsigned program, const MapView& view, unsigned noise, int noise_unit);

} // namespace xmas
