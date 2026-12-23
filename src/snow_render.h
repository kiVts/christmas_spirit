// Christmas Spirit: the snow renderer. Draws into a scene's HDR colour with the scene's depth (the SDK's
// swml.render.scene event).
#pragma once
#include "snow_math.h"

#include <cstdint>

namespace xmas {

// A lamp near the camera, camera-relative.
struct Lamp {
    float pos[4] = {};             // position, range
    float color[4] = {};           // colour, 1 = a spot light (0: shines every way)
    float beam[16] = {};           // spot: camera-relative point -> the beam's clip space
};
inline constexpr int kMaxLamps = 16;

// Everything one frame of snow needs, in the units the shaders take.
struct Frame {
    // the target
    uint32_t width = 0, height = 0, color_texture = 0, depth_texture = 0;
    float far_plane = 20100, depth_log_c = 0.01f;
    bool depth_ray = false;        // the depth is how far away things are, not how far forward (snow_depth_kind.h)
    // camera (camera-relative: clip = c0 + vp3 * rel)
    float c0[4] = {};
    float vp3[16] = {};
    float inv_a[16] = {};          // inverse of [vp3 | c0]
    // The line of sight through a place in the picture (-1..1): rays[0..2] * x + rays[3..5] * y + rays[6..8], one long forward.
    // Worked out here in double: a point on the far plane is a division by next to nothing (the game sees from millimetres to
    // 20 km), and in single precision each corner of the picture gets another length from it: what lies between them bends.
    float rays[9] = {};
    float row3[3] = {};
    float proj_scale[2] = {1, 1};
    // the game's roof map (0: none)
    uint32_t weather_depth = 0;
    float w0[4] = {};
    float wm3[16] = {};
    // snow
    float amount = 0;              // snowfall 0..1
    float size = 1;                // the game's flake size factor (heavier snow, bigger clumps), 0..1
    float sea_y = 100;             // camera height above the sea
    float clock = 0;               // seconds, wraps at kPeriod
    float shell_off[kShells][kClasses][3] = {};
    float rel_vel[kClasses][3] = {};
    // the game's light
    float ambient[3] = {}, sun[3] = {}, moon[3] = {}, to_sun[3] = {0, 1, 0};
    float sky_horizon[3] = {}, sky_zenith[3] = {};
    float fog_density = 0;
    Lamp lamps[kMaxLamps];
    int lamp_count = 0;
};
void set_lamps(unsigned program, const Frame& frame); // the lamps' uniforms, program current
struct Look;
bool set_haze(unsigned program, const Frame& frame, const Look& look); // the haze (XMAS_HAZE), program current; false: there is none
void set_distance(unsigned program, const Frame& frame); // how the depth is read (XMAS_DISTANCE), program current

// The player's settings (settings.ini [snow]).
struct Look {
    float amount = 1;       // flake count multiplier
    float size = 1;
    float brightness = 1;
    float fall = 1;
    float flutter = 1;
    float sparkle = 1;
    float streaks = 1;
    float distant = 1;
    float haze = 1;
    float wind = 1;
    // Around the flakes (snow_extras.h):
    float lamps = 1;        // lamps light the flakes
    float halos = 0;        // beams and halos of lamps in the snowy air (off unless set)
    float settled = 1;      // snow settles on the ground, roofs, trees and vehicles
    float drifting = 0;     // streams of snow blowing over the ground (off unless set)
    float veils = 1;        // curtains of snow moving through the air
    float glitter = 1;      // settled snow glitters
    float tracks = 1;       // tires, feet and dragged things leave tracks
    float depth = 1;        // mounds and tracks look deep
    float see = 0.33f;     // roads and other dark ground show through the snow this much more
    float thin = 0.19f;    // ... and any ground this much
    float refill = 120;     // minutes the heaviest snow takes to fill a track; 0: never
    float steps = 1;        // volume of steps in snow
    float cover = 12;       // minutes the heaviest snowfall takes to cover everything
    float melt = 15;        // minutes all of it takes to melt
};

// The game's own framebuffer of the picture and how to read the depth while drawing on it (Extras::game_target): drawn on
// a framebuffer of the mod's, the game's picture made the game's later passes slower.
struct GameTarget {
    unsigned framebuffer = 0, attachment = 0, depth = 0; // depth: a copy when the game's framebuffer has the depth attached
    int draw_count = 0, buffers[8] = {};                 // its draw buffers, to be put back
};

class Renderer {
public:
    using Log = void (*)(const char*);
    explicit Renderer(Log log) : log_(log) {}
    // Needs the GL context current. False (logged) when the shaders don't build or GL lacks an entry point.
    bool init();
    // Draws over frame.color_texture. False (logged) when the target can't be drawn to.
    bool draw(const Frame& frame, const Look& look, const GameTarget* target = nullptr);
    float gpu_ms() const { return gpu_ms_; }

    static unsigned link(const char* vs, const char* fs, const char* name, Log log);

private:
    Log log_;
    unsigned flake_ = 0, far_ = 0, haze_ = 0, vao_ = 0, corners_ = 0, fb_ = 0, attached_ = 0;
    unsigned queries_[4] = {};
    int query_frame_ = 0;
    float gpu_ms_ = 0;
    bool ready_ = false;
};

} // namespace xmas
