// Christmas Spirit: the game's light and camera values (see snow_light.h).
#include "snow_light.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace xmas {
using namespace gl;

namespace {
struct LightProgram {
    GLuint program = 0;
    GLint sun_dir = -1, sun_col = -1, sun_int = -1, moon_dir = -1, moon_col = -1, moon_int = -1, amb_lo = -1, amb_hi = -1,
          sky_h = -1, sky_z = -1, fog = -1, underwater = -1, cam = -1, cam_world = -1, inv_vp = -1;
};

// Whether this name is a light program now, and where its values are.
bool find_light(GLuint p, LightProgram& l)
{
    if (!glIsProgram(p)) return false;
    GLint linked = 0;
    glGetProgramiv(p, LINK_STATUS, &linked);
    if (!linked) return false;
    l.sun_int = glGetUniformLocation(p, "sun_light_intensity_global");
    if (l.sun_int < 0) return false;
    l.program = p;
    l.sun_dir = glGetUniformLocation(p, "sun_light_direction");
    l.sun_col = glGetUniformLocation(p, "sun_light_color");
    l.moon_dir = glGetUniformLocation(p, "moon_light_direction");
    l.moon_col = glGetUniformLocation(p, "moon_light_color");
    l.moon_int = glGetUniformLocation(p, "moon_light_intensity_global");
    l.amb_lo = glGetUniformLocation(p, "ambient_color_low");
    l.amb_hi = glGetUniformLocation(p, "ambient_color_high");
    l.sky_h = glGetUniformLocation(p, "sky_color_horizon");
    l.sky_z = glGetUniformLocation(p, "sky_color_zenith");
    l.fog = glGetUniformLocation(p, "fog_density");
    l.underwater = glGetUniformLocation(p, "is_underwater");
    l.cam = glGetUniformLocation(p, "camera_position");
    l.cam_world = glGetUniformLocation(p, "camera_position_world");
    l.inv_vp = glGetUniformLocation(p, "mat_view_proj_inverse");
    return l.sun_dir >= 0 && l.sun_col >= 0 && l.amb_lo >= 0 && l.amb_hi >= 0 && l.cam >= 0;
}

V3 camera_of(const LightProgram& l)
{
    float cam[3] = {};
    uniform(l.program, l.cam, cam);
    return {cam[0], cam[1], cam[2]};
}
} // namespace

bool read_weather_program(GLuint program, float (&view_proj)[16], float (&weather)[16], bool& has_weather)
{
    const GLint vp = glGetUniformLocation(program, "mat_view_proj");
    if (vp < 0) return false;
    uniform(program, vp, view_proj);
    const GLint w = glGetUniformLocation(program, "mat_world_to_weather_camera");
    has_weather = w >= 0;
    if (has_weather) uniform(program, w, weather);
    return true;
}

bool read_splash_program(GLuint program, float (&view_proj)[16], float (&roof)[16])
{
    const GLint vp = glGetUniformLocation(program, "mat_view_proj"), r = glGetUniformLocation(program, "mat_world_to_splash_camera");
    if (vp < 0 || r < 0) return false;
    uniform(program, vp, view_proj);
    uniform(program, r, roof);
    return true;
}

void LightReader::scan()
{
    programs_.clear();
    LightProgram l;
    for (GLuint p = 1; p < 16384; ++p)
        if (find_light(p, l)) programs_.push_back(p);
}

bool LightReader::read(Frame& f, V3 cam_g, bool& underwater, double& camera_height, uint64_t now_ms)
{
    LightProgram use;
    for (int attempt = 0; attempt < 2 && !use.program; ++attempt) {
        if (attempt == 1) {
            if (now_ms - scan_ms_ < 250) return false;
            scan_ms_ = now_ms;
            scan();
        }
        int alive = 0;
        LightProgram only;
        double nearest = 1e30;
        for (const GLuint p : programs_) {
            LightProgram l;
            if (!find_light(p, l)) continue;
            ++alive;
            only = l;
            const double d = len(camera_of(l) - cam_g);
            nearest = std::min(nearest, d);
            if (d < 0.05 + 1e-5 * len(cam_g)) {
                use = l;
                break;
            }
        }
        if (!use.program && alive == 1) {
            // One light program and its camera isn't this one: take it anyway (it is the only light there is).
            if (!logged_only_) {
                logged_only_ = true;
                char text[160];
                snprintf(text, sizeof text,
                         "snow: the light pass camera is %.3f m from the weather camera; using the only light program", nearest);
                log_(text);
            }
            use = only;
        }
    }
    if (!use.program) return false;
    const GLuint p = use.program;
    float sun_dir[3] = {}, sun_col[3] = {}, moon_dir[3] = {0, -1, 0}, moon_col[3] = {}, amb_lo[4] = {}, amb_hi[4] = {},
          sky_h[3] = {}, sky_z[3] = {}, sun_int[1] = {1}, moon_int[1] = {}, fog[1] = {}, cam_world[3] = {};
    GLint uw[1] = {};
    uniform(p, use.sun_dir, sun_dir);
    uniform(p, use.sun_col, sun_col);
    uniform(p, use.amb_lo, amb_lo);
    uniform(p, use.amb_hi, amb_hi);
    uniform(p, use.sun_int, sun_int);
    uniform(p, use.moon_dir, moon_dir);
    uniform(p, use.moon_col, moon_col);
    uniform(p, use.moon_int, moon_int);
    uniform(p, use.sky_h, sky_h);
    uniform(p, use.sky_z, sky_z);
    uniform(p, use.fog, fog);
    uniform(p, use.underwater, uw);
    underwater = uw[0] != 0;
    camera_height = 1e9; // unknown here: the caller uses the camera's world height
    if (use.cam_world >= 0) {
        uniform(p, use.cam_world, cam_world);
        camera_height = cam_world[1];
    }
    for (int k = 0; k < 3; ++k) {
        // Flakes are lit like the game's own snow: mid ambient, full sun and moon.
        f.ambient[k] = 0.5f * (amb_lo[k] + amb_hi[k]);
        f.sun[k] = std::max(sun_col[k] * sun_int[0], 0.0f);
        f.moon[k] = std::max(moon_col[k] * moon_int[0], 0.0f);
        f.to_sun[k] = -sun_dir[k];      // the game's direction points from the sun
        f.sky_horizon[k] = sky_h[k];
        f.sky_zenith[k] = sky_z[k];
    }
    f.fog_density = std::max(fog[0], 0.0f);
    const GLint at = glGetUniformLocation(p, "graphics_offset");
    if (at >= 0) {
        float offset[3] = {};
        uniform(p, at, offset);
        offset_ = {offset[0], offset[1], offset[2]};
        has_offset_ = std::isfinite(offset_.x) && std::isfinite(offset_.y) && std::isfinite(offset_.z);
    }
    const double n = std::sqrt(double(f.to_sun[0]) * f.to_sun[0] + double(f.to_sun[1]) * f.to_sun[1] + double(f.to_sun[2]) * f.to_sun[2]);
    if (n > 1e-6)
        for (float& v : f.to_sun) v = float(v / n);
    return true;
}

bool LightReader::camera(V3 near_g, double* vp) const
{
    LightProgram best;
    double best_d = 30.0;
    for (const GLuint p : programs_) {
        LightProgram l;
        if (!find_light(p, l) || l.inv_vp < 0) continue;
        const double d = len(camera_of(l) - near_g);
        if (d < best_d) best_d = d, best = l;
    }
    if (!best.program) return false;
    float inv[16] = {};
    uniform(best.program, best.inv_vp, inv);
    double invd[16];
    to_double(inv, invd);
    return invert4(invd, vp);
}

} // namespace xmas
