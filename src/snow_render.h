// Christmas Spirit: the snow renderer. Draws into a scene's HDR colour with the scene's depth (the SDK's
// swml.render.scene event).
#pragma once
#include "snow_math.h"

#include <cstdint>

namespace xmas {

// Everything one frame of snow needs, in the units the shaders take.
struct Frame {
    // the target
    uint32_t width = 0, height = 0, color_texture = 0, depth_texture = 0;
    float far_plane = 20100, depth_log_c = 0.01f;
    // camera (camera-relative: clip = c0 + vp3 * rel)
    float c0[4] = {};
    float vp3[16] = {};
    float inv_a[16] = {};          // inverse of [vp3 | c0]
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
};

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
};

class Renderer {
public:
    using Log = void (*)(const char*);
    explicit Renderer(Log log) : log_(log) {}
    // Needs the GL context current. False (logged) when the shaders don't build or GL lacks an entry point.
    bool init();
    // Draws over frame.color_texture. False (logged) when the target can't be drawn to.
    bool draw(const Frame& frame, const Look& look);
    float gpu_ms() const { return gpu_ms_; }

private:
    unsigned link(const char* vs, const char* fs, const char* name);
    Log log_;
    unsigned flake_ = 0, far_ = 0, haze_ = 0, vao_ = 0, fb_ = 0, attached_ = 0;
    unsigned queries_[4] = {};
    int query_frame_ = 0;
    float gpu_ms_ = 0;
    bool ready_ = false;
};

} // namespace xmas
