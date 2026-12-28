// Christmas Spirit: everything around the flakes.
//
// - settle(): called while the game's surfaces (colour, normals, depth) are drawn and not lit yet. Paints snow on
//   whatever faces the open sky; the game then lights it like any other surface.
// - air(): on the lit image, before the flakes: snow streams over the ground, curtains of snow in the air, beams and halos
//   of lamps, glitter on the settled snow.
// Each part switches itself off (logged once) when something it needs isn't there; the flakes never depend on them.
#pragma once
#include "snow_ground.h"
#include "snow_math.h"
#include "snow_render.h"

#include <cstdint>
#include <functional>
#include <future>
#include <vector>

namespace xmas {

// The track_minutes setting. A server's config file was written with the default of its time in it: 60 and 120 there are what
// used to be the default and count as today's. A player's settings hold only what the player changed: 60 is 60.
constexpr float kTrackMinutes = 150, kTrackMinutesBefore[2] = {60, 120};
inline float track_minutes(float set, bool server) { return server && (set == kTrackMinutesBefore[0] || set == kTrackMinutesBefore[1]) ? kTrackMinutes : set; }

// How much snow lies. It is there when the player comes to a place where it snows; when it starts to snow around them the
// ground whitens over some minutes, and it melts over some minutes after. How hard it snows doesn't change it: once the
// ground is white it stays as it is.
struct Settled {
    double level = 0;         // 0..1: how long it has been snowing here, in terms of what covers everything
    double fallen = 0;        // ... and everywhere: what another place has
    double here = 0;          // seconds in this world, up to kArriving
    bool lay = false;         // snow lay here to be seen (until thawed())
    static constexpr double kBare = 0.03; // less than this can't be seen (lying() 0.004)
    static constexpr double kArriving = 4; // a world where it already snows lies in snow; the weather comes in a moment after the player
    // How much of its full depth the snow has: a dusting for long, then more and more.
    double lying() const { return std::pow(level, 1.6); }
    // snowfall 0..1; moved: metres the camera travelled since the last step; minutes: the heaviest snowfall takes to cover
    // everything; melt_minutes: all of it takes to melt.
    void step(double dt, double snowfall, double moved, double minutes = 12, double melt_minutes = 5)
    {
        const double target = snowfall > 0.02 ? 1 : 0;
        if (here < kArriving) {
            here += dt;
            level = fallen = target;
            lay = lay || level > kBare;
            return;
        }
        // (never past the target: at rest it doesn't move at all)
        const double grow = dt * std::pow(std::clamp(snowfall, 0.0, 1.0), 0.7) / (60 * std::fmax(minutes, 0.1)), melt = dt / (60 * std::fmax(melt_minutes, 0.1));
        for (double* v : {&level, &fallen}) *v = target > *v ? std::fmin(*v + grow, 1.0) : target < *v ? std::fmax(*v - melt, 0.0) : *v;
        level += (fallen - level) * (1.0 - std::exp(-moved / 1500.0)); // other places have their own snow
        lay = lay || level > kBare;
    }
    // True once when the last of the snow that lay is gone, here and everywhere: the tracks go with it, wherever they are (what
    // falls next lies on bare ground).
    bool thawed()
    {
        if (!lay || std::fmax(level, fallen) > kBare) return false;
        lay = false;
        return true;
    }
    // Joined a game, or it snows there: as much lies as with the host.
    void at_least(double lies) { level = std::fmax(level, lies), fallen = std::fmax(fallen, lies), lay = lay || level > kBare; }
    // Joined a game where it snows and others have been for a while: as much as they have, not the snow of a world where it always snowed.
    void as_there(double lies) { level = fallen = lies, lay = level > kBare; }
    // It snows here, and somebody has this much: so have other places, and here it is on the way (whoever stands where it only
    // just began to snow sees the ground whiten).
    void others_have(double lies) { fallen = std::fmax(fallen, lies); }
    void elsewhere() { level = fallen; }
};

// The snow streams' pattern under the camera, carried by the wind. Kept as a running position, so that a turning wind
// turns the pattern around the camera instead of swinging it around the world's origin.
struct Streams {
    static constexpr double kScale[2] = {24, 40};  // metres per pattern unit (the shader's)
    double along[2] = {}, across[2] = {};
    void step(V3 eye_moved, V3 wind, double dt)
    {
        const double speed = std::sqrt(wind.x * wind.x + wind.z * wind.z);
        const double dx = speed > 1e-6 ? wind.x / speed : 1, dz = speed > 1e-6 ? wind.z / speed : 0;
        for (int i = 0; i < 2; ++i) {
            const double carried = speed * (i ? 1.0 : 0.7) * dt; // the lowest layer is the slower one
            along[i] = wrap(along[i] + (eye_moved.x * dx + eye_moved.z * dz - carried) / kScale[i], 1024);
            across[i] = wrap(across[i] + (-eye_moved.x * dz + eye_moved.z * dx) / kScale[i], 1024);
        }
    }
};

// The game's lamps of one view, as it draws them, in graphics space.
struct GameLamp {
    float pos[3] = {}, range = 0, color[3] = {};
    bool spot = false;
    float beam[16] = {};      // spot: graphics space -> the beam's clip space
};
// The lamps that matter most around the camera, into the frame.
void pick_lamps(Frame& frame, const std::vector<GameLamp>& lamps, V3 cam_g, float strength);

// The game's surfaces as bound while it draws them.
struct Surfaces {
    unsigned color = 0, normal = 0, velocity = 0, depth = 0; // textures (velocity may be 0)
    int samples = 0;                                         // 0: plain textures
    int width = 0, height = 0;
    int normal_at = -1;                                      // which draw buffer the normals are
    // The game's framebuffer and its draw buffers (put back after), and the attachment of the normals.
    unsigned framebuffer = 0, normal_attachment = 0, color_attachment = 0, draw_buffers[8] = {};
    int draw_count = 0;
};

struct SettleFrame {
    Frame view;                                 // camera, light, depth constants
    MapView map;
    float world[3] = {};                        // camera: x, z wrapped at 1024 m; y height above the sea
    float settled = 0;
    float depth = 1;                            // strength of mounds and tracks
    float see = 0.33f;                          // dark ground shows through this much (main view)
    float thin = 0.19f;         // how much of any ground shows through the snow, 0..0.9
    bool main_view = false;                     // keep the cover for air()
    // People: places all over each body, relative to the camera, and a ball around them all. Nothing settles within kSkinReach.
    static constexpr size_t kPeople = 12;
    static constexpr int kPlaces = 12;
    static constexpr float kSkinReach = 0.26f;
    struct Person {
        float around[4], at[kPlaces][4] = {};
    };
    std::vector<Person> people;
};

struct AirFrame {
    float world[3] = {};
    float wind[2] = {1, 0};                     // unit vector
    float wind_speed = 0;                       // m/s
    float veil_drift[2] = {};
    float stream_phase[2][2] = {};
    float snowfall = 0;
    MapView map;
};

// The third channel of Extras::noise() at a quarter of its size, 64 x 64, 0..1: what the lumps of pushed snow are made of.
std::vector<float> lump_noise();

class Extras {
public:
    using Log = void (*)(const char*);
    explicit Extras(Log log);
    SnowClock* clock = nullptr; // the parts of settle() are timed with it
    bool onto_game = true;      // settled snow straight onto the game's surfaces, where the driver can (else by way of the mod's own)
    // Builds the shaders ahead of the first snow (a few hundredths of a second, once).
    void prepare();
    unsigned noise() const { return noise_; } // for the snow map; 0 before prepare()
    // The surfaces the game is drawing now, from its current program and framebuffer. False when they can't be used.
    bool surfaces(Surfaces& out);
    // Whether the game's surfaces store distances (snow_depth_kind.h), from the program drawing them now. Looked up again when
    // that changes, after forget_depth() (a new world: its shaders may be a mod's) and now and then.
    void read_depth_kind();
    void forget_depth() { depth_program_ = 0; }
    bool depth_ray() const { return depth_ray_; }
    // The caller keeps a SavedState around it.
    void settle(const Surfaces& s, const SettleFrame& f);
    // Leaves GL state as Renderer::draw does (the scene event's contract). True: the haze is drawn with it (the renderer then
    // draws without: one pass over the whole picture instead of two).
    bool air(const Frame& f, const AirFrame& a, const Look& look);
    // The game's framebuffer of the picture for the flakes (and the air): true with everything to draw on it. The depth copy
    // is made once a frame (`frame`, counted by the caller).
    bool game_target(const Frame& f, GameTarget& out);
    uint64_t frame = 0;

private:
    bool init();
    bool build_settle(int samples, bool onto);
    void size_surface(int w, int h, bool own); // own: the mod's own colour and tilt as well
    bool settle_onto(const Surfaces& s, const std::function<void(unsigned)>& paint);
    void size_glow(int w, int h);
    void size_veil(int w, int h);
    void fail(bool& part, const char* why);

    Log log_;
    bool init_ = false, broken_ = false, settle_off_ = false, onto_off_ = false, onto_logged_ = false, air_off_ = false, logged_surfaces_ = false;
    unsigned vao_ = 0, fb_ = 0, noise_ = 0, surface_tex_ = 0;
    std::future<std::vector<uint16_t>> surface_px_; // worked out in the background from the start
    unsigned settle_onto_ = 0, settle_single_ = 0, settle_first_ = 0, settle_each_ = 0, tilt_ = 0, glow_ = 0, air_ = 0, air_all_ = 0, veil_ = 0;
    unsigned tilt_tex_ = 0, cover_tex_ = 0, glow_tex_ = 0, veil_tex_ = 0, snow_color_ = 0, blend_on_ = 0;
    // The game's own framebuffer with the picture as a colour attachment (and not its depth): the air is drawn on it.
    unsigned game_fb_ = 0, game_attachment_ = 0, game_for_ = 0;
    bool game_logged_ = false, game_has_depth_ = false;
    // A copy of the depth when the game's framebuffer has it (the air reads it): made as that texture is.
    unsigned depth_copy_ = 0, depth_copy_of_ = 0;
    uint32_t depth_copy_for_[2] = {}; // the picture's size it was made for
    int depth_copy_w_ = 0, depth_copy_h_ = 0;
    bool copy_depth(unsigned depth, uint32_t width, uint32_t height);
    uint64_t copied_frame_ = ~0ull;
    void find_game_target(unsigned color, unsigned depth);
    int veil_w_ = 0, veil_h_ = 0;
    int surface_w_ = 0, surface_h_ = 0, glow_w_ = 0, glow_h_ = 0;
    uint64_t surface_ms_ = 0;                   // when the surface was drawn
    unsigned depth_program_ = 0;                // looked at for the depth's meaning
    int depth_checks_ = 0;
    bool depth_ray_ = false;
};

} // namespace xmas
