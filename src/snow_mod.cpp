// Christmas Spirit: replaces the game's falling snow with the mod's own (client only).
//
// - The game's snow build is shrunk to one flake (its mesh stays valid) and its snow draw is skipped; from that draw
//   the mod takes the camera and the game's map of what is under a roof.
// - At swml.render.scene (the main view's image before the tonemap) the mod draws its own snow (snow_render.cpp), lit
//   with the game's own sun, moon, ambient and fog values.
// Whenever the mod's snow can't be drawn for a while, or its renderer fails, the game's own snow comes back.
#include "snow_frame.h"
#include "snow_gl.h"
#include "snow_render.h"

#include "game.h"
#include "hooks.h"
#include "log.h"
#include "port_table.h"
#include "sdk.h"
#include "sdk_v2.hpp"
#include "sdk_v4.hpp"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>

namespace xmas {
namespace {
using namespace gl;

// Game functions (original-build addresses, ported by the SDK's port table and signatures).
constexpr uintptr_t kSnowBuildFn = 0x1402c9530;   // the game's snow build
constexpr uintptr_t kWeatherDrawFn = 0x140679060; // the game's weather particle draw
constexpr uintptr_t kWeatherTickFn = 0x1402ca180; // the game's weather particle update (must be present)

// The game's weather particle data.
constexpr size_t kWind = 0x00;
constexpr size_t kSnowSize = 0x14;
constexpr size_t kSnowMesh = 0x50;
constexpr size_t kSnowCount = 0x70;
constexpr size_t kTargetDepthTexture = 0x50;
constexpr double kGameMaxFlakes = 16000, kTickRate = 60;
constexpr double kGameFullWind = 48; // the game's particle wind at full wind, m/s

template <typename T> T& at(void* base, size_t off) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(base) + off); }

// --- settings ------------------------------------------------------------------------------------------------------
struct Settings {
    bool enabled = true;
    Look look;
};
Settings g_set;

void load_settings(bool log)
{
    Settings s;
    s.enabled = swml2::boolean(L"snow", L"enabled", true);
    auto num = [](const wchar_t* k, double def, double lo, double hi) { return float(swml2::number(L"snow", k, def, lo, hi)); };
    s.look.amount = num(L"amount", 1, 0, 3);
    s.look.size = num(L"flake_size", 1, 0.3, 3);
    s.look.brightness = num(L"brightness", 1, 0.3, 1.6);
    s.look.fall = num(L"fall_speed", 1, 0.2, 3);
    s.look.flutter = num(L"flutter", 1, 0, 2);
    s.look.sparkle = num(L"sparkle", 1, 0, 2);
    s.look.streaks = num(L"motion_streaks", 1, 0, 2);
    s.look.distant = num(L"distant_snow", 1, 0, 2);
    s.look.haze = num(L"haze", 1, 0, 2);
    s.look.wind = num(L"wind", 1, 0, 2);
    g_set = s;
    if (log)
        swlog("snow: %s; amount %.2f, size %.2f, brightness %.2f, fall %.2f, flutter %.2f, sparkle %.2f, streaks %.2f, "
              "distant %.2f, haze %.2f, wind %.2f",
              s.enabled ? "on" : "off (the game's own snow)", s.look.amount, s.look.size, s.look.brightness, s.look.fall,
              s.look.flutter, s.look.sparkle, s.look.streaks, s.look.distant, s.look.haze, s.look.wind);
}

// --- what the hooks saw --------------------------------------------------------------------------------------------
// The mod draws the snow (the game's is skipped). On from install: the game's snow only comes back when the mod's
// can't be drawn for a while (kGraceMs with snow present), so the game's never flashes up while the mod starts.
std::atomic<bool> g_active{false};
constexpr uint64_t kGraceMs = 1500;
std::atomic<bool> g_failed{false};   // the renderer failed: the game's snow for good (this session)
std::atomic<void*> g_snow_mesh{nullptr};
std::atomic<float> g_amount{0}, g_size{0};
std::atomic<float> g_wind[3];
std::atomic<void*> g_w{nullptr};      // the particle object of the last build (the menu and each world have their own)
std::atomic<uint32_t> g_w_changes{0};

struct Capture {
    bool valid = false;
    float vp[16], world[16], weather[16];
    bool has_weather = false;
    GLuint weather_tex = 0;
    GLint viewport[4] = {};
};
Capture g_cap;
uint64_t g_last_capture_ms = 0; // last snow draw the hook saw
uint64_t g_streak_ms = 0;       // when snow drawing started again after a pause
std::atomic<uint64_t> g_drawn_ms{0}; // last frame the mod drew its snow
struct WeatherProgram {
    GLuint program = 0;
    GLint vp = -1, weather = -1;
};
WeatherProgram g_wprog;

using Build_t = void(__fastcall*)(void*, void*, void*, void*);
using Draw_t = void(__fastcall*)(void*, void*, uint64_t, int, void*, void*);
Build_t g_orig_build = nullptr;
Draw_t g_orig_draw = nullptr;

// Builds that shrank the game's mesh leave the draw hook skipping it for a few more builds after the mod stops, so
// the game never draws a shrunk buffer even when an upload lands a frame late.
std::atomic<int> g_skip{0};
std::atomic<uint32_t> g_builds{0};

void __fastcall build_detour(void* w, void* resources, void* right, void* up)
{
    if (!w) return g_orig_build(w, resources, right, up);
    const uint32_t count = at<uint32_t>(w, kSnowCount);
    g_amount.store(float(std::min(double(count) / kGameMaxFlakes, 1.0)), std::memory_order_relaxed);
    g_size.store(std::clamp((at<float>(w, kSnowSize) - 0.1f) / 0.1f, 0.0f, 1.0f), std::memory_order_relaxed);
    for (int k = 0; k < 3; ++k) g_wind[k].store(at<float>(w, kWind + 4 * k), std::memory_order_relaxed);
    if (g_w.exchange(w, std::memory_order_relaxed) != w) g_w_changes.fetch_add(1, std::memory_order_relaxed);
    void* res = at<void*>(w, kSnowMesh);
    g_snow_mesh.store(res ? at<void*>(res, 8) : nullptr, std::memory_order_relaxed);
    g_builds.fetch_add(1, std::memory_order_relaxed);
    if (!g_active.load(std::memory_order_relaxed) || count == 0) {
        if (g_skip.load(std::memory_order_relaxed) > 0) g_skip.fetch_sub(1, std::memory_order_relaxed);
        return g_orig_build(w, resources, right, up);
    }
    // One flake instead of all of them: the game's mesh stays valid, its draw is skipped.
    g_skip.store(4, std::memory_order_relaxed);
    at<uint32_t>(w, kSnowCount) = 1;
    g_orig_build(w, resources, right, up);
    at<uint32_t>(w, kSnowCount) = count;
}

void capture_draw(void* target, const float* world)
{
    static const bool gl_ok = gl::load(nullptr); // the game's GL thread, its context current
    if (!gl_ok) {
        swlog("snow: an OpenGL entry point is missing");
        g_failed = true;
        return;
    }
    GLint prog = 0;
    glGetIntegerv(CURRENT_PROGRAM, &prog);
    if (prog <= 0) return;
    if (g_wprog.program != GLuint(prog)) {
        g_wprog.program = GLuint(prog);
        g_wprog.vp = glGetUniformLocation(prog, "mat_view_proj");
        g_wprog.weather = glGetUniformLocation(prog, "mat_world_to_weather_camera");
        if (g_wprog.vp < 0) {
            swlog("snow: the weather shader has no camera uniforms (game update?)");
            g_failed = true;
            return;
        }
    }
    // Snow present but the mod hasn't drawn it for a while (the scene event stopped, a view it can't match): the
    // game's own snow again until the mod draws once more.
    const uint64_t now = GetTickCount64();
    if (now - g_last_capture_ms > 500) g_streak_ms = now; // snow (re)starts after a pause: its grace starts now
    g_last_capture_ms = now;
    if (g_active.load(std::memory_order_relaxed) && now - std::max(g_drawn_ms.load(), g_streak_ms) > kGraceMs) {
        g_active = false;
        swlog("snow: not drawn for %.1f s: the game's snow is back until the mod's can be drawn", kGraceMs / 1000.0);
    }
    glGetUniformfv(prog, g_wprog.vp, g_cap.vp);
    // The world matrix comes from the draw's arguments (the draw is skipped).
    if (!world) return;
    std::memcpy(g_cap.world, world, sizeof g_cap.world);
    g_cap.has_weather = false;
    g_cap.weather_tex = 0;
    if (g_wprog.weather >= 0 && target) {
        glGetUniformfv(prog, g_wprog.weather, g_cap.weather);
        const GLuint tex = at<GLuint>(target, kTargetDepthTexture);
        if (tex && glIsTexture(tex)) {
            g_cap.weather_tex = tex;
            g_cap.has_weather = true;
        }
    }
    glGetIntegerv(VIEWPORT, g_cap.viewport);
    g_cap.valid = true;
}

void __fastcall draw_detour(void* material, void* mesh, uint64_t first, int count, void* target, void* world)
{
    if (mesh && mesh == g_snow_mesh.load(std::memory_order_relaxed)) {
        if (!g_failed.load(std::memory_order_relaxed) && g_set.enabled) capture_draw(target, static_cast<const float*>(world));
        if (g_skip.load(std::memory_order_relaxed) > 0) return; // the mod draws the snow (this mesh is shrunk)
    }
    g_orig_draw(material, mesh, first, count, target, world);
}

// --- the game's light pass ---------------------------------------------------------------------------------------
// The game's sun, moon, ambient and fog values, read from its lighting shader program when the scene event comes.
// Several variants may exist (graphics settings): the one whose camera is this view's camera is the one in use.
struct LightProgram {
    GLuint program = 0;
    GLint sun_dir = -1, sun_col = -1, sun_int = -1, moon_dir = -1, moon_col = -1, moon_int = -1, amb_lo = -1, amb_hi = -1,
          sky_h = -1, sky_z = -1, fog = -1, underwater = -1, cam = -1, cam_world = -1, inv_vp = -1;
};
std::vector<LightProgram> g_lights;
uint64_t g_light_scan_ms = 0; // last scan (a miss rescans at once, at most 4 times a second)

void scan_light_programs()
{
    g_lights.clear();
    for (GLuint p = 1; p < 16384; ++p) {
        if (!glIsProgram(p)) continue;
        GLint linked = 0;
        glGetProgramiv(p, LINK_STATUS, &linked);
        if (!linked) continue;
        if (glGetUniformLocation(p, "sun_light_intensity_global") < 0) continue;
        LightProgram l;
        l.program = p;
        l.sun_dir = glGetUniformLocation(p, "sun_light_direction");
        l.sun_col = glGetUniformLocation(p, "sun_light_color");
        l.sun_int = glGetUniformLocation(p, "sun_light_intensity_global");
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
        if (l.sun_dir < 0 || l.sun_col < 0 || l.amb_lo < 0 || l.amb_hi < 0 || l.cam < 0) continue;
        g_lights.push_back(l);
    }
}

// The light of this frame; false when no light program matches this view's camera.
bool read_light(Frame& f, V3 cam_g, bool& underwater, double& camera_height)
{
    const LightProgram* use = nullptr;
    for (int attempt = 0; attempt < 2 && !use; ++attempt) {
        if (attempt == 1) {
            const uint64_t now = GetTickCount64();
            if (now - g_light_scan_ms < 250) return false;
            g_light_scan_ms = now;
            scan_light_programs();
        }
        int alive = 0;
        const LightProgram* only = nullptr;
        double nearest = 1e30;
        for (const auto& l : g_lights) {
            if (!glIsProgram(l.program)) continue;
            ++alive;
            only = &l;
            float cam[3] = {};
            glGetUniformfv(l.program, l.cam, cam);
            const V3 c = {cam[0], cam[1], cam[2]};
            nearest = std::min(nearest, len(c - cam_g));
            if (len(c - cam_g) < 0.05 + 1e-5 * len(cam_g)) {
                use = &l;
                break;
            }
        }
        if (!use && alive == 1) {
            // One light program and its camera isn't this one: take it anyway (it is the only light there is).
            static bool logged = false;
            if (!logged) {
                logged = true;
                swlog("snow: the light pass camera is %.3f m from the weather camera; using the only light program", nearest);
            }
            use = only;
        }
    }
    if (!use) return false;
    float sun_dir[3], sun_col[3], moon_dir[3] = {0, -1, 0}, moon_col[3] = {}, amb_lo[4], amb_hi[4], sky_h[3] = {},
          sky_z[3] = {}, sun_int = 1, moon_int = 0, fog = 0, cam_world[3] = {};
    glGetUniformfv(use->program, use->sun_dir, sun_dir);
    glGetUniformfv(use->program, use->sun_col, sun_col);
    glGetUniformfv(use->program, use->amb_lo, amb_lo);
    glGetUniformfv(use->program, use->amb_hi, amb_hi);
    if (use->sun_int >= 0) glGetUniformfv(use->program, use->sun_int, &sun_int);
    if (use->moon_dir >= 0) glGetUniformfv(use->program, use->moon_dir, moon_dir);
    if (use->moon_col >= 0) glGetUniformfv(use->program, use->moon_col, moon_col);
    if (use->moon_int >= 0) glGetUniformfv(use->program, use->moon_int, &moon_int);
    if (use->sky_h >= 0) glGetUniformfv(use->program, use->sky_h, sky_h);
    if (use->sky_z >= 0) glGetUniformfv(use->program, use->sky_z, sky_z);
    if (use->fog >= 0) glGetUniformfv(use->program, use->fog, &fog);
    GLint uw = 0;
    if (use->underwater >= 0) glGetUniformiv(use->program, use->underwater, &uw);
    underwater = uw != 0;
    camera_height = 1e9; // unknown here: the caller uses the camera's world height
    if (use->cam_world >= 0) {
        glGetUniformfv(use->program, use->cam_world, cam_world);
        camera_height = cam_world[1];
    }
    for (int k = 0; k < 3; ++k) {
        // Flakes are lit like the game's own snow: mid ambient, full sun and moon.
        f.ambient[k] = 0.5f * (amb_lo[k] + amb_hi[k]);
        f.sun[k] = std::max(sun_col[k] * sun_int, 0.0f);
        f.moon[k] = std::max(moon_col[k] * moon_int, 0.0f);
        f.to_sun[k] = -sun_dir[k];      // the game's direction points from the sun
        f.sky_horizon[k] = sky_h[k];
        f.sky_zenith[k] = sky_z[k];
    }
    f.fog_density = std::max(fog, 0.0f);
    const double n = std::sqrt(double(f.to_sun[0]) * f.to_sun[0] + double(f.to_sun[1]) * f.to_sun[1] + double(f.to_sun[2]) * f.to_sun[2]);
    if (n > 1e-6)
        for (float& v : f.to_sun) v = float(v / n);
    return true;
}

// The main view's camera this frame from the light pass (its inverse view-projection), for frames the game drew no snow
// in: the light program whose camera is nearest the last one (within 30 m). False when none.
bool light_camera(V3 near_g, double* vp)
{
    const LightProgram* best = nullptr;
    double best_d = 30.0;
    for (const auto& l : g_lights) {
        if (l.inv_vp < 0 || !glIsProgram(l.program)) continue;
        float cam[3] = {};
        glGetUniformfv(l.program, l.cam, cam);
        const double d = len(V3{cam[0], cam[1], cam[2]} - near_g);
        if (d < best_d) best_d = d, best = &l;
    }
    if (!best) return false;
    float inv[16];
    glGetUniformfv(best->program, best->inv_vp, inv);
    double invd[16];
    to_double(inv, invd);
    return invert4(invd, vp);
}

// --- per frame -----------------------------------------------------------------------------------------------------
Renderer g_renderer([](const char* s) { swlog("%s", s); });
Motion g_motion;
double g_last = 0;
V3 g_prev_eye, g_eye_vel, g_wind_smooth;
bool g_have_prev = false;
double g_logged_at = 0;
bool g_logged_first = false;

// Why a frame with snow wasn't drawn (logged at most once a minute, for troubleshooting).
void skipped(const char* why)
{
    static uint64_t last = 0;
    static const char* last_why = nullptr;
    const uint64_t now = GetTickCount64();
    if (why != last_why || now - last > 60000) {
        last = now;
        last_why = why;
        swlog("snow: a frame with snow not drawn: %s", why);
    }
}

void fail(const char* why)
{
    swlog("snow: %s: the game's own snow from now on", why);
    g_failed = true;
    g_active = false;
}

// The last frame drawn from a capture: frames the game draws no snow in (it skips its weather particles for a frame or
// a few, e.g. on landing) are drawn with it for up to kHoldMs, the camera then from the light pass.
Capture g_good;
uint64_t g_good_ms = 0;
V3 g_good_cam_g;
constexpr uint64_t kHoldMs = 300;
// Frames drawn, drawn from the held capture, and not drawn (logged every 2 s while it happens, for troubleshooting).
struct Counts {
    int drawn = 0, held = 0, no_draw = 0, no_camera = 0, no_light = 0, other = 0;
    uint64_t since = 0;
} g_counts;
void count_flush(uint64_t now)
{
    auto& c = g_counts;
    if (!c.since) c.since = now;
    if (now - c.since < 2000) return;
    if (c.held || c.no_draw || c.no_camera || c.no_light || c.other)
        swlog("snow: last %.1f s: %d frames drawn, %d of them from the held capture; not drawn: %d without the game's snow "
              "draw, %d without a camera, %d without a light program, %d other",
              (now - c.since) / 1000.0, c.drawn, c.held, c.no_draw, c.no_camera, c.no_light, c.other);
    c = Counts{};
    c.since = now;
}

void on_scene(const swml_event* e, void*)
{
    Capture cap = g_cap;
    g_cap.valid = false;
    const uint64_t now_ms = GetTickCount64();
    count_flush(now_ms);
    const bool snow_recent = g_good.valid && now_ms - g_good_ms < 3000;
    // No snow builds for a while (the snow stopped, the world was left): forget the mesh, whose address may be reused.
    static uint32_t seen_builds = 0;
    static int frames_without = 0;
    const uint32_t builds = g_builds.load(std::memory_order_relaxed);
    frames_without = builds == seen_builds ? frames_without + 1 : 0;
    seen_builds = builds;
    if (frames_without > 30) {
        // (no snow draws come without builds: the next build makes the mesh whole again before any draw needs it)
        g_snow_mesh.store(nullptr, std::memory_order_relaxed);
        g_skip.store(0, std::memory_order_relaxed);
    }
    if (g_failed || !g_set.enabled) {
        g_active = false;
        return;
    }
    if (!e->data || e->data_size < sizeof(swml_render_scene)) return;
    bool held = false;
    if (!cap.valid) {
        if (!(g_good.valid && now_ms - g_good_ms < kHoldMs)) {
            if (snow_recent) ++g_counts.no_draw;
            return;
        }
        cap = g_good; // the game drew no snow this frame: the last capture, the camera from the light pass below
        held = true;
    }
    const auto& s = *static_cast<const swml_render_scene*>(e->data);
    if (!s.color_texture || !s.color_framebuffer || !s.depth_texture || s.width < 16 || s.height < 16 ||
        !(s.far_plane > 0) || !(s.depth_log_c > 0))
        return skipped("the scene event has no usable target");
    // The capture must be this view's: same aspect as the scene target.
    if (cap.viewport[2] <= 0 || cap.viewport[3] <= 0) return skipped("no viewport");
    const double aspect_cap = double(cap.viewport[2]) / cap.viewport[3], aspect = double(s.width) / s.height;
    if (std::fabs(aspect_cap / aspect - 1.0) > 0.01) return skipped("the weather pass isn't this view's (aspect)");

    if (!g_renderer.init()) return fail("the renderer couldn't start");

    // Camera, in the world's space and in the renderer's (graphics) space. Matrices composed in double.
    double vp[16], world[16], weather[16], m[16], wm[16];
    to_double(cap.vp, vp);
    to_double(cap.world, world);
    for (double v : world)
        if (!std::isfinite(v)) return skipped("the weather world matrix isn't finite");
    mul4(vp, world, m);
    if (cap.has_weather) {
        to_double(cap.weather, weather);
        mul4(weather, world, wm);
    }
    Frame f;
    V3 eye;   // the camera in world space
    V3 cam_g; // and in graphics space
    V3 offset;
    if (held || translation_only(cap.world, offset)) {
        if (held && !translation_only(cap.world, offset)) { ++g_counts.other; return; }
        // The usual case: solved in graphics space (small numbers, full precision), world = graphics - offset.
        bool ok = !held && set_camera(f, vp, cap.has_weather ? weather : nullptr, cam_g);
        if (!ok && g_good.valid && now_ms - g_good_ms < kHoldMs && light_camera(g_good_cam_g, vp)) {
            // no usable camera in this capture (or none this frame): the light pass's camera, the last roof map
            if (!held) cap.has_weather = g_good.has_weather, cap.weather_tex = g_good.weather_tex,
                       std::memcpy(cap.weather, g_good.weather, sizeof cap.weather);
            if (cap.has_weather) to_double(cap.weather, weather);
            ok = set_camera(f, vp, cap.has_weather ? weather : nullptr, cam_g);
            held = held || ok;
        }
        if (!ok) {
            ++g_counts.no_camera;
            return skipped("no camera in the weather matrix");
        }
        eye = cam_g - offset;
    } else {
        static bool logged = false;
        if (!logged) {
            logged = true;
            swlog("snow: the weather world matrix isn't a plain offset; using it as a general matrix");
        }
        if (!set_camera(f, m, cap.has_weather ? wm : nullptr, eye)) return skipped("no camera in the weather matrix");
        double w1 = 1;
        cam_g = transform_point(world, eye, w1);
    }
    bool underwater = false;
    double camera_height = 1000;
    if (!read_light(f, cam_g, underwater, camera_height)) {
        ++g_counts.no_light;
        return skipped("no light program for this view");
    }
    if (underwater) return;

    // Time and motion.
    LARGE_INTEGER fq, now_c;
    QueryPerformanceFrequency(&fq);
    QueryPerformanceCounter(&now_c);
    const double now = double(now_c.QuadPart) / double(fq.QuadPart);
    // After a pause in the snow, or on another particle object (menu -> world, a new world): nothing carries over.
    static uint32_t seen_w = 0;
    const uint32_t w_changes = g_w_changes.load(std::memory_order_relaxed);
    const bool fresh = g_last <= 0 || now - g_last > 0.5 || w_changes != seen_w;
    seen_w = w_changes;
    const double dt = fresh ? 0.0 : std::clamp(now - g_last, 0.0, 0.1);
    g_last = now;
    if (fresh) g_have_prev = false;
    const Look look = g_set.look;
    if (fresh) g_eye_vel = {};
    if (g_have_prev && dt > 0) {
        V3 v = (eye - g_prev_eye) * (1.0 / dt);
        if (len(v) > 400) v = {}; // a jump (teleport, respawn): no streaks from it
        if (std::fabs(v.y) > 15) v.y = v.y > 0 ? 15 : -15; // a landing's jolt shouldn't stretch every flake
        const double k = 1.0 - std::exp(-dt / 0.2);
        g_eye_vel = g_eye_vel + (v - g_eye_vel) * k;
    }
    g_prev_eye = eye;
    g_have_prev = true;
    // The game's particle wind is very fast at the top (about 48 m/s at 100%), so 50% and 100% both look like a gale.
    // Drift speed on a curve instead: ~16 m/s at the game's full wind, ~5 m/s at half, almost nothing at 5%, ~30 m/s
    // at 200%; the direction stays the game's.
    const V3 wind_game = V3{g_wind[0].load(), g_wind[1].load(), g_wind[2].load()} * (0.5 * kTickRate);
    const double wind_game_speed = len(wind_game);
    const double wind_norm = std::min(wind_game_speed / kGameFullWind, 4.0); // 1 = 100%; servers go past it (200%...)
    const double wind_speed = look.wind * (wind_norm <= 1.0 ? 16.0 * std::pow(wind_norm, 1.6)
                                                            : 16.0 + 25.6 * (wind_norm - 1.0) / (1.0 + 0.9 * (wind_norm - 1.0)));
    // (past 100% the curve keeps its slope at 100% and bends gently: 200% ~30 m/s, 300% ~34 m/s)
    const V3 wind_raw = wind_game_speed > 1e-6 ? wind_game * (wind_speed / wind_game_speed) : V3{};
    const double kw = fresh ? 1.0 : 1.0 - std::exp(-dt / 0.6);
    g_wind_smooth = g_wind_smooth + (wind_raw - g_wind_smooth) * kw;
    const double fall = 1.05 * look.fall;
    g_motion.step(dt, g_wind_smooth, fall);
    set_motion(f, g_motion, eye, g_eye_vel, g_wind_smooth, fall);

    f.width = s.width, f.height = s.height, f.color_texture = s.color_texture, f.depth_texture = s.depth_texture;
    f.far_plane = s.far_plane, f.depth_log_c = s.depth_log_c;
    f.weather_depth = cap.has_weather ? cap.weather_tex : 0;
    f.amount = g_amount.load(), f.size = g_size.load();
    f.sea_y = float(camera_height < 1e8 ? camera_height : eye.y);
    if (!g_renderer.draw(f, look)) return fail("the scene can't be drawn to");
    g_drawn_ms.store(GetTickCount64(), std::memory_order_relaxed);
    ++g_counts.drawn;
    if (held) ++g_counts.held;
    else {
        g_good = cap;
        g_good.valid = true;
        g_good_ms = now_ms;
        g_good_cam_g = cam_g;
    }
    if (!g_active.exchange(true)) swlog("snow: the mod's snow is drawn again");
    if (!g_logged_first) {
        g_logged_first = true;
        swlog("snow: drawing the mod's snow (%ux%u)", s.width, s.height);
    }
    if (now - g_logged_at > 60) {
        g_logged_at = now;
        swlog("snow: snowfall %.2f, size %.2f, wind %.1f m/s (the game's particles: %.1f m/s), GPU %.3f ms", f.amount,
              f.size, len(g_wind_smooth), wind_game_speed, g_renderer.gpu_ms());
    }
}

void reload_task(const swml_event*, void*) { load_settings(false); }

bool setup()
{
    mod_ported_to(kPortToBuild);
    load_settings(true);
    swml_handle timer = 0;
    swml2::task(SWML_LANE_GAME, &reload_task, nullptr, timer, 2000, 2000); // settings changes apply within 2 s
    return true;
}
ModSetup reg_setup{&setup};

bool install()
{
    auto* v4 = swml4::api();
    if (!v4 || !(v4->capabilities() & SWML_V4_CAP_RENDER_SCENE)) {
        swlog("snow: this SWML has no scene render event: the game's own snow");
        return true;
    }
    if (!game_live(kWeatherTickFn) || !game_live(kSnowBuildFn) || !game_live(kWeatherDrawFn)) {
        swlog("snow: the game's weather code changed (game update?): the game's own snow");
        return true;
    }
    // Both hooks or neither: the build hook only shrinks the mesh while the draw hook skips it.
    if (!hook_game(kWeatherDrawFn, reinterpret_cast<void*>(&draw_detour), reinterpret_cast<void**>(&g_orig_draw))) {
        swlog("snow: weather draw hook FAILED");
        return false;
    }
    if (!hook_game(kSnowBuildFn, reinterpret_cast<void*>(&build_detour), reinterpret_cast<void**>(&g_orig_build))) {
        g_failed = true; // the draw hook stays, passing everything through
        swlog("snow: snow build hook FAILED");
        return false;
    }
    swml_handle h = 0;
    if (swml2::on("swml.render.scene", &on_scene, nullptr, h) != SWML_OK) {
        g_failed = true;
        swlog("snow: couldn't subscribe to the scene render event");
        return false;
    }
    g_active = true;
    swlog("snow: ready");
    return true;
}
HookRegistrar reg{{"snow", /*needs_known_build=*/true, &install, HookSide::client}};

} // namespace
} // namespace xmas
