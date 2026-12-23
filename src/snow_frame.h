// Christmas Spirit: turns the camera, the motion and the game's light into the renderer's Frame.
#pragma once
#include "snow_math.h"
#include "snow_render.h"

namespace xmas {

// The camera part of a frame from the view-projection matrix (graphics space) and, when there is one, the game's
// roof-map matrix (graphics space -> its orthographic clip). cam_g: the camera in graphics space.
inline bool set_camera(Frame& f, const double* vp, const double* weather, V3& cam_g)
{
    if (!solve_eye(vp, cam_g)) return false;
    double w;
    const V3 c = transform_point(vp, cam_g, w);
    f.c0[0] = float(c.x), f.c0[1] = float(c.y), f.c0[2] = float(c.z), f.c0[3] = float(w);
    double a[16];
    for (int i = 0; i < 16; ++i) a[i] = vp[i];
    a[12] = a[13] = a[14] = a[15] = 0; // translation column out
    for (int i = 0; i < 16; ++i) f.vp3[i] = float(a[i]);
    a[12] = c.x, a[13] = c.y, a[14] = c.z, a[15] = w; // [vp3 | c0]: camera-relative point -> clip
    double inv[16];
    if (!invert4(a, inv)) return false;
    for (int i = 0; i < 16; ++i) f.inv_a[i] = float(inv[i]);
    double rays[9];
    if (!sight_lines_of(vp, rays)) return false;
    for (int i = 0; i < 9; ++i) f.rays[i] = float(rays[i]);
    // Row 3 gives the view depth; rows 0 and 1 the projection's scales (view rows are unit vectors).
    const double r3n = std::sqrt(el(vp, 3, 0) * el(vp, 3, 0) + el(vp, 3, 1) * el(vp, 3, 1) + el(vp, 3, 2) * el(vp, 3, 2));
    if (!(r3n > 1e-6)) return false;
    for (int k = 0; k < 3; ++k) f.row3[k] = float(el(vp, 3, k) / r3n);
    for (int r = 0; r < 2; ++r)
        f.proj_scale[r] = float(std::sqrt(el(vp, r, 0) * el(vp, r, 0) + el(vp, r, 1) * el(vp, r, 1) + el(vp, r, 2) * el(vp, r, 2)) / r3n);
    if (weather) {
        const V3 wc = transform_point(weather, cam_g, w);
        f.w0[0] = float(wc.x), f.w0[1] = float(wc.y), f.w0[2] = float(wc.z), f.w0[3] = float(w);
        for (int i = 0; i < 16; ++i) f.wm3[i] = float(weather[i]);
        f.wm3[12] = f.wm3[13] = f.wm3[14] = f.wm3[15] = 0;
    }
    return true;
}

// The motion part: offsets of every class in every shell, velocities relative to the camera.
inline void set_motion(Frame& f, const Motion& m, V3 eye_world, V3 eye_velocity, V3 wind, double fall)
{
    for (int s = 0; s < kShells; ++s)
        for (int c = 0; c < kClasses; ++c) {
            const V3 o = m.shell_offset(s, c, eye_world);
            f.shell_off[s][c][0] = float(o.x), f.shell_off[s][c][1] = float(o.y), f.shell_off[s][c][2] = float(o.z);
        }
    for (int c = 0; c < kClasses; ++c) {
        const V3 v = Motion::velocity(c, wind, fall) - eye_velocity;
        f.rel_vel[c][0] = float(v.x), f.rel_vel[c][1] = float(v.y), f.rel_vel[c][2] = float(v.z);
    }
    f.clock = float(m.clock);
}

} // namespace xmas
