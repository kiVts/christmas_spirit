// Christmas Spirit: replaces the game's falling snow with the mod's own (client only).
//
// - The game's snow build is shrunk to one flake (its mesh stays valid) and its snow draw is skipped; from that draw
//   the mod takes the camera and the game's map of what is under a roof.
// - At swml.render.scene (the main view's image before the tonemap) the mod draws its own snow (snow_render.cpp), lit
//   with the game's own sun, moon, ambient and fog values, and by the lamps the game draws.
// - While the game draws its surfaces (before it lights them) the mod paints settled snow on them, and before the flakes
//   it draws what else is in the air (snow_extras.cpp). These never decide whether the flakes are drawn.
// - The meshes the game draws from above for its own map of roofs are drawn once more into the mod's map of the ground,
//   where everything that moves leaves tracks (snow_ground.cpp). Feet are followed through the characters' animation
//   (snow_feet.cpp): where one comes down there are a print and the sound of a step in snow, and the game's own is silent.
// Whenever the mod's snow can't be drawn for a while, or its renderer fails, the game's own snow comes back.
#include "snow_aurora.h"
#include "snow_clock.h"
#include "snow_extras.h"
#include "snow_feet.h"
#include "snow_frame.h"
#include "snow_gl.h"
#include "snow_gather.h"
#include "snow_marks.h"
#include "snow_ground.h"
#include "snow_lasts.h"
#include "snow_light.h"
#include "snow_melt.h"
#include "snow_pile_view.h"
#include "snow_render.h"
#include "snow_season.h"
#include "snow_share_link.h"
#include "snow_smoke.h"
#include "snow_state.h"
#include "snow_spray.h"
#include "snow_steps.h"
#include "snow_throw.h"
#include "snow_usually.h"
#include "snow_who.h"
#include "snow_world.h"

#include "game.h"
#include "hooks.h"
#include "live_settings.h"
#include "log.h"
#include "port_table.h"
#include "sdk.h"
#include "sdk_v2.hpp"
#include "sdk_v4.hpp"
#include "status_line.h"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <share.h>
#include <cstdlib>
#include <cstring>
#include <future>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace xmas {
namespace {
using namespace gl;

// Game functions (original-build addresses, ported by the SDK's port table and signatures).
constexpr uintptr_t kSnowBuildFn = 0x1402c9530;   // the game's snow build
constexpr uintptr_t kWeatherDrawFn = 0x140679060; // the game's weather particle draw
constexpr uintptr_t kWeatherTickFn = 0x1402ca180; // the game's weather particle update (must be present)
constexpr uintptr_t kSplashBindFn = 0x140679580;  // binds the rain splash shader: once per main view, surfaces drawn, not lit
constexpr uintptr_t kPointLampFn = 0x140685980;   // draws one lamp that shines every way
constexpr uintptr_t kSpotLampFn = 0x140686d10;    // draws one spot lamp

constexpr uintptr_t kDepthPassFn = 0x1406db250;   // draws everything into a depth map: the roofs' first, then the shadows'
constexpr uintptr_t kDepthMeshFn = 0x1409270e0;   // draws one mesh into a depth map
constexpr uintptr_t kSkinMeshFn = 0x140676910;    // draws one character's mesh into a depth map
constexpr uintptr_t kGlassMeshFn = 0x14068a650;   // draws one glass mesh into a view, after its surfaces (none in the shadow maps)
constexpr uintptr_t kPlaySoundFn = 0x140288f70;   // plays a sound at a place
constexpr uintptr_t kPuffsFn = 0x140306c50;       // makes the pictures of the world's puffs (smoke, sparks, dust)
// Draw one mesh into the surfaces (colour, normal, depth), each with a shader of its own.
constexpr uintptr_t kSurfaceMeshFns[6] = {0x14067de50, 0x14067cc30, 0x14067f100, 0x14067f960, 0x14067e840, 0x140680220};

// A mesh as the mesh function reads it: its buffers and how many indices it has.
constexpr size_t kMeshCount = 0x5c, kMeshVertices = 0x60, kMeshIndices = 0x64;

// A lamp as the two functions above read it (their code is checked whole, these offsets with it).
constexpr size_t kPointColor = 0x20, kPointRange = 0x2c;
constexpr size_t kSpotColor = 0x394, kSpotRange = 0x380;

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
    bool onto_game = true; // see Extras
    bool aurora = true;    // northern lights
    double aurora_strength = 1; // (for trying out)
    int aurora_test = 0;   // 1..3: that shape now, whatever the time (at night)
    bool thrown = true;    // snow thrown by wheels, blades and rotors, snow in the tyres
    bool enabled = true;
    Look look;
};
Settings g_set;
FrameMarks g_marks([](const char* s) { swlog("%s", s); }); // where a frame's time goes (timings=1)
struct GlassSeen {
    int drawn = 0, taken = 0, frames = 0;  // the game's glass draws, those of the main view taken, frames with any
    double nearest = 1e9, farthest = 0;   // of those taken, from the camera
} g_glass_seen;

SnowClock g_clock([](const char* s) { swlog("%s", s); });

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
    // An on/off switch in the menu (true / false), a share 0..1 written by hand.
    s.look.settled = [] {
        std::wstring v;
        if (swml2::setting(L"snow", L"settled_snow", v) != SWML_OK) return 1.0f;
        if (_wcsicmp(v.c_str(), L"true") == 0 || _wcsicmp(v.c_str(), L"on") == 0) return 1.0f;
        if (_wcsicmp(v.c_str(), L"false") == 0 || _wcsicmp(v.c_str(), L"off") == 0) return 0.0f;
        wchar_t* end = nullptr;
        const double n = wcstod(v.c_str(), &end);
        return end != v.c_str() && !*end && n >= 0 && n <= 1 ? float(n) : 1.0f;
    }();
    s.look.lamps = num(L"lamp_light", 1, 0, 2);
    // Off unless set by hand: lamp halos and the streams over the ground cost the most where lamps shine
    // into snowy air (a hangar door: 86 against 121 frames a second without the halos).
    s.look.halos = num(L"light_halos", 0, 0, 2);
    s.look.drifting = num(L"ground_drift", 0, 0, 2);
    s.look.veils = num(L"snow_veils", 1, 0, 2);
    s.look.glitter = num(L"glitter", 1, 0, 2);
    s.look.tracks = num(L"tracks", 1, 0, 1);
    s.look.depth = num(L"snow_depth", 1, 0, 1);
    s.look.see = num(L"road_shade", 0.33, 0, 1), s.look.thin = num(L"ground_shade", 0.19, 0, 0.9); // (not in the menu)
    s.onto_game = swml2::boolean(L"snow", L"onto_game", true); // (nor is this)
    s.aurora = swml2::boolean(L"snow", L"northern_lights", true); // (nor this)
    s.aurora_strength = num(L"northern_lights_strength", 1, 0, 10);
    s.aurora_test = int(num(L"northern_lights_test", 0, 0, 3));
    s.thrown = swml2::boolean(L"snow", L"thrown_snow", true);  // (nor this)
    s.look.refill = track_minutes(num(L"track_minutes", kTrackMinutes, 0, 1440), dedicated_server());
    s.look.melt = num(L"melt_minutes", 15, 1, 1440);
    const bool keep = swml2::boolean(L"snow", L"save_snow", true); // (a dedicated server's)
    s.look.steps = num(L"step_sounds", 1, 0, 2);
    s.look.cover = num(L"cover_minutes", 12, 0.1, 240);
    g_clock.on = swml2::boolean(L"snow", L"timings", false);
    g_marks.on = g_clock.on;
    if (g_marks.csv.empty()) g_marks.csv = std::wstring(log_dir()) + L"\\christmas_spirit_frames.csv";
    if (!log && s.enabled != g_set.enabled) swlog("snow: the mod's snow switched %s in the settings", s.enabled ? "on" : "off");
    if (!log && s.look.refill != g_set.look.refill) swlog("snow: tracks are snowed in after %.0f min of the heaviest snowfall now (settings)", s.look.refill);
    if (!log && s.look.melt != g_set.look.melt) swlog("snow: all of the snow melts in %.0f min now (settings)", s.look.melt);
    g_set = s;
    link::set_track_minutes(s.look.refill), link::set_melt_minutes(s.look.melt), link::set_keep(keep);
    if (log)
        swlog("snow: settled snow %.2f, lamp light %.2f, halos %.2f, ground drift %.2f, veils %.2f, glitter %.2f, "
              "tracks %.0f (snowed in after %.0f min of the heaviest snowfall%s), depth %.2f, step sounds %.2f", s.look.settled, s.look.lamps,
              s.look.halos, s.look.drifting, s.look.veils, s.look.glitter, s.look.tracks, s.look.refill, s.look.refill > 0 ? "" : ": never",
              s.look.depth, s.look.steps);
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
WorldNow g_world;                     // which of the menu and the worlds is played
std::atomic<uint32_t> g_w_changes{0};
std::atomic<uint64_t> g_build_ms{0};  // last build with snow in it
std::atomic<uint32_t> g_falling{0};   // flakes the world has now, whatever is shown (its tick)
std::atomic<uint32_t> g_ticked{0};    // ... and the world that ticked last, whichever that is
SnowLasts g_lasts;                    // (the render thread's)

struct Capture {
    bool valid = false;
    float vp[16] = {}, world[16] = {}, weather[16] = {};
    bool has_weather = false;
    GLuint weather_tex = 0;
    GLint viewport[4] = {};
};
Capture g_cap;
MainRoof g_roof;                // the roof map of the player's own view
uint64_t g_last_capture_ms = 0; // last snow draw the hook saw
uint64_t g_streak_ms = 0;       // when snow drawing started again after a pause
std::atomic<uint64_t> g_drawn_ms{0}; // last frame the mod drew its snow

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
    if (g_world.object() != w) g_w_changes.fetch_add(1, std::memory_order_relaxed);
    g_world.built(w, GetTickCount64());
    void* res = at<void*>(w, kSnowMesh);
    g_snow_mesh.store(res ? at<void*>(res, 8) : nullptr, std::memory_order_relaxed);
    g_builds.fetch_add(1, std::memory_order_relaxed);
    if (count) g_build_ms.store(GetTickCount64(), std::memory_order_relaxed);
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
    const bool gl_ok = gl::ready(); // the game's GL thread, its context current
    if (!gl_ok) {
        swlog("snow: an OpenGL entry point is missing");
        g_failed = true;
        return;
    }
    GLint prog = 0;
    glGetIntegerv(CURRENT_PROGRAM, &prog);
    if (prog <= 0) return;
    Capture cap;
    bool has_roof = false;
    if (!read_weather_program(GLuint(prog), cap.vp, cap.weather, has_roof)) {
        swlog("snow: the weather shader has no camera uniforms (game update?)");
        g_failed = true;
        return;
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
    // The world matrix comes from the draw's arguments (the draw is skipped).
    if (!world) return;
    std::memcpy(cap.world, world, sizeof cap.world);
    if (has_roof && target) {
        const GLuint tex = at<GLuint>(target, kTargetDepthTexture);
        if (tex && glIsTexture(tex)) {
            cap.weather_tex = tex;
            cap.has_weather = true;
            g_roof.snow(tex);
        }
    }
    glGetIntegerv(VIEWPORT, cap.viewport);
    cap.valid = true;
    g_cap = cap;
}

void __fastcall draw_detour(void* material, void* mesh, uint64_t first, int count, void* target, void* world)
{
    if (mesh && mesh == g_snow_mesh.load(std::memory_order_relaxed)) {
        g_lasts.drawn();
        if (!g_failed.load(std::memory_order_relaxed) && g_set.enabled) capture_draw(target, static_cast<const float*>(world));
        if (g_skip.load(std::memory_order_relaxed) > 0) return; // the mod draws the snow (this mesh is shrunk)
    }
    g_orig_draw(material, mesh, first, count, target, world);
}

// --- settled snow and lamps (the game's GL thread) -------------------------------------------------------------------
Extras g_extras([](const char* s) { swlog("%s", s); });
GroundMap g_ground([](const char* s) { swlog("%s", s); });
// The main view as the splash shader gets it, every frame, snow or not.
struct View {
    bool valid = false;
    float vp[16] = {}, roof[16] = {};
};
View g_view;
// The view the player looks through: the last one before the scene event. Screens and helmets have views of their own, of any
// size; the map follows only this one.
struct Looking {
    V3 eye;
    float row3[3] = {};
    bool valid = false;
};
Looking g_main, g_looked;
int g_without_main = 0;                // scene events since the main view was last recognised
bool g_framed = false;                 // ... since the last scene event
int g_normals_at = -1;                 // the draw buffer the normals are in
struct { int views = 0, frames = 0, main = 0, marked = 0, meshes = 0; } g_seen; // for the log
Usually g_blending;                    // whether a material's meshes are blended into the normals (see Mark)
int g_views_begun = 0;                                                          // views whose surfaces are drawn, of any kind
int g_views_drawn = 0, g_main_drawn = 0;                                        // ... since the start
uint32_t g_scene_w = 0, g_scene_h = 0; // the main view's size (other views: vehicle camera screens)
V3 g_offset;                           // graphics space minus the world
bool g_have_offset = false;
bool g_light_offset = false;           // the light pass agrees on it (seen while it snowed)
Settled g_settled;
V3 g_settled_eye;
double g_settled_at = 0;
int g_jump_frames = 0;
std::vector<GameLamp> g_lamps;         // this view's lamps so far
bool g_collect_lamps = false;
bool g_no_weather = false;             // the workbench and the like

Frame g_lit;                           // the light of the last frame (the surfaces are painted before the light is known)

// The meshes of the roof map's pass, recorded as the game draws them.
std::vector<MeshDraw> g_draws;
std::vector<MeshDraw> g_wide;          // ... and of the shadow maps', once in a while
std::vector<SkinDraw> g_skins;         // the characters of the roof map's pass
std::vector<MeshDraw> g_glass;         // the main view's glass, this frame (for the far map: the shadow maps have none)
MainGlass g_main_glass;
int g_wide_part = -1;                  // which of them; -1: none now
enum class Recording { off, pass, after } g_recording = Recording::off;
bool g_recorded = false;               // g_draws and g_skins are of the view being drawn
void* g_after_material = nullptr;
constexpr size_t kMostDraws = 8192;

// Footprints for the next frame, and who stepped where last.
std::mutex g_feet_lock;
std::vector<Footprint> g_feet;
struct Walker {                        // someone whose feet aren't known: by the game's own steps
    V3 at;
    uint64_t ms = 0;
    float side = 1;
};
std::vector<Walker> g_walkers;
std::vector<FootTracker::Place> g_followed; // those whose feet are (g_feet_lock)
FootTracker g_tracker;
struct KnownSoles {
    int bytes = 0;
    Soles soles;
};
std::unordered_map<uint64_t, KnownSoles> g_soles; // by vertex buffer and number of indices
V3 g_ear, g_ear_right{1, 0, 0};        // the camera, for the steps' sound
std::atomic<float> g_sound_volume{0.3f}; // the game's own sliders
std::atomic<float> g_lying{0};         // settled snow, for the game's threads
SmokeSeen g_smoke;                     // tyre smoke since it was last said
bool g_shared = false;                 // tracks shared in multiplayer (snow_share_link)
link::HostSays g_host_says;            // the host's settled snow
bool g_as_host = true;                 // just came to this world: as much snow lies as with the host
StepPlayer g_steps([](const char* s) { swlog("%s", s); });

// (also while the game stands still for a moment and builds none)
bool snowing_now() { return SnowLasts::snowing(GetTickCount64(), g_build_ms.load(std::memory_order_relaxed), g_last_capture_ms); }

double seconds()
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return double(c.QuadPart) / double(f.QuadPart);
}

void step_settled(V3 eye, bool fresh)
{
    const double now = seconds(), dt = now - g_settled_at;
    if (g_settled_at <= 0 || fresh) {    // a world just loaded
        g_settled = Settled{};
        g_settled_eye = eye;
        g_host_says = {}, g_as_host = true;
    }
    const double passed = g_settled_at > 0 && !fresh ? std::clamp(dt, 0.0, 900.0) : 0.0; // (it goes on snowing behind a menu)
    g_settled_at = now;
    const double moved = len(eye - g_settled_eye);
    if (moved > 300) {                   // a teleport once it lasts; a frame or two is the renderer shifting its origin
        if (++g_jump_frames < 10) return;
        g_settled.elsewhere();
    }
    g_jump_frames = 0;
    const bool snowing = snowing_now();
    g_settled.step(passed, snowing ? g_amount.load(std::memory_order_relaxed) : 0.0, moved > 300 ? 0.0 : moved, g_set.look.cover,
                   g_host_says.lying >= 0 ? g_host_says.melt_minutes : g_set.look.melt);
    // In multiplayer, on arriving, as much lies as with whoever has most (someone who was here longer); while it snows here, other places have that, too.
    // (what this game took it for until then is no news to anybody: Drawing::arriving)
    // Not after when it doesn't snow: each game's snow melts on its own, at the host's pace.
    if (g_host_says.lying >= 0 && g_as_host && g_host_says.falls) g_settled.as_there(g_host_says.lying);
    if (g_host_says.lying >= 0 && g_settled.here >= Settled::kArriving) {
        if (g_as_host) g_host_says.falls ? void() : g_settled.at_least(g_host_says.lying);
        else if (snowing) g_settled.others_have(g_host_says.lying);
        g_as_host = false;
    }
    g_settled_eye = eye;
}

// What melted the snow lately, every 10 s while something does.
void log_melting(V3 eye, const std::vector<MeltSpot>& spots)
{
    static double due = 0, nearest = 1e9, farthest = 0;
    static size_t water = 0, warm = 0;
    static uint64_t vehicles = 0, sea = 0;
    for (const MeltSpot& m : spots) {
        const double d = len(m.at - eye);
        nearest = std::min(nearest, d), farthest = std::max(farthest, d);
        ++(m.water > 0 ? water : warm);
    }
    const double now = seconds();
    const auto c = g_melting.counts();
    if (now < due || (!water && !warm && c.vehicles == vehicles)) return;
    due = now + 10;
    if (water || warm)
        swlog("snow melt: %zu drops landed (%llu of sea water), %llu more on vehicles; hot now: %zu flares, %zu fires, %zu burning places of vehicles, %zu boilers or reactors, %zu heaters; %.0f to %.0f m away",
              water, static_cast<unsigned long long>(c.sea_hits - sea), static_cast<unsigned long long>(c.vehicles - vehicles), c.hot[Hot::flare], c.hot[Hot::fire], c.hot[Hot::burning], c.hot[Hot::machine], c.hot[Hot::heater], nearest, farthest);
    else swlog("snow melt: %llu drops of water hit vehicles, none the ground", static_cast<unsigned long long>(c.vehicles - vehicles));
    vehicles = c.vehicles, sea = c.sea_hits, water = warm = 0, nearest = 1e9, farthest = 0;
}

// The world in view is one without weather though it snows: the workbench, the character screen. No snow there. (The snow
// draw also pauses for a few frames in the world itself.)
bool no_weather_here(V3 eye)
{
    const uint64_t now = GetTickCount64();
    const bool shown = now - g_last_capture_ms < 400;
    if (shown) return false;
    return g_falling.load(std::memory_order_relaxed) > 0 || (g_ground.land() < 0.02f && !g_ground.high_up(eye)); // (from high up there is no ground in the map either)
}

// Another world since the last call (each has a particle object of its own, the menu too): its tracks are none of this one's.
bool world_changed()
{
    return g_world.changed(GetTickCount64());
}

// Where steps are heard from: the camera of the player's own view, in every frame, whether any snow falls or not.
void listen(V3 eye, const double* vp)
{
    const V3 side = {el(vp, 0, 0), 0, el(vp, 0, 2)};
    std::lock_guard guard(g_feet_lock);
    g_ear = eye;
    if (len(side) > 1e-6) g_ear_right = side * (1.0 / len(side));
}

void step_sound(V3 at, float force)
{
    V3 ear, right;
    {
        std::lock_guard guard(g_feet_lock);
        ear = g_ear, right = g_ear_right;
    }
    float l = 0, r = 0;
    place_step(at, ear, right, l, r);
    const float volume = g_sound_volume.load(std::memory_order_relaxed) * g_set.look.steps * force;
    g_steps.play(l * volume, r * volume);
}

void press(const Plant& p, float apart)
{
    Footprint f;
    f.at = p.at, f.forward[0] = p.forward[0], f.forward[1] = p.forward[1], f.side = p.side;
    f.length = p.length, f.width = p.width, f.apart = apart;
    std::lock_guard guard(g_feet_lock);
    if (g_feet.size() < 64) g_feet.push_back(f);
}

// The soles in a character's mesh: looked for once, in its vertices.
const Soles* soles_of(const SkinDraw& d, int indices)
{
    static int reads = 0;
    const uint64_t key = uint64_t(d.vertices) << 32 | uint32_t(indices);
    const auto known = g_soles.find(key);
    if (known != g_soles.end()) return &known->second.soles;
    if (++reads % 2) return nullptr; // at most every other time: a read waits for the GPU
    KnownSoles k;
    glBindBuffer(ARRAY_BUFFER, d.vertices);
    glGetBufferParameteriv(ARRAY_BUFFER, BUFFER_SIZE, &k.bytes);
    if (k.bytes >= 52 * 24 && k.bytes <= 8 << 20) {
        std::vector<uint8_t> data(static_cast<size_t>(k.bytes));
        glGetBufferSubData(ARRAY_BUFFER, 0, k.bytes, data.data());
        k.soles = find_soles(data.data(), data.size() / 52);
        if (k.soles.found) {
            static bool logged = false;
            if (!logged) {
                logged = true;
                swlog("snow: feet found: soles %.2f x %.2f m", k.soles.foot[0].length, k.soles.foot[0].width);
            }
        }
    }
    return &(g_soles[key] = k).soles;
}

// The tracks' log (the `timings` setting): christmas_spirit_tracks.csv in the logs' folder, four times a second, one row for the
// frames since the last (F) and one for each wheel (W) and the lowest of what doesn't roll (S), with why it leaves a track or not.
void log_tracks(V3 eye, double lying)
{
    static FILE* file = nullptr;
    static bool failed = false;
    static double last = 0, frame_at = 0, slowest = 0;
    static int frames = 0, views = 0, mains = 0;
    static size_t written = 0;
    static std::unordered_map<std::string, int> whys; // for the log, every ten seconds
    static double said = 0;
    const double now = seconds();
    if (frame_at > 0) slowest = std::max(slowest, (now - frame_at) * 1000), ++frames;
    frame_at = now;
    if (!g_clock.on || !g_ground.stepped() || failed || now - last < 0.25 || written > (64u << 20)) return;
    if (!file) {
        const std::wstring path = std::wstring(log_dir()) + L"\\christmas_spirit_tracks.csv";
        file = _wfsopen(path.c_str(), L"w", _SH_DENYWR); // (may be read while the game runs)
        if (!file) {
            failed = true;
            swlog("snow: the tracks' log can't be written");
            return;
        }
        fputs("#F,time,frames,avg_ms,worst_ms,views,main_views,map_gpu,surface_gpu,air_gpu,flakes_gpu,map_cpu,snow,land,map_off,meshes,stand,move,wheels,scrape,slow,turning,"
              "map_frames,shifts,redraws,jumps,presses,fresh,eye_x,eye_y,eye_z\n"
              "#W or S,time,mesh,x,y,z,speed,spin,rolled,mover,roller,rolling,scrapes,ground,gap_cm,track,behind,why\n"
              "#K,time,mesh,instances,x,y,z,speed,spin,rolled,dragged,became\n", file);
        swlog("snow: the tracks' log is christmas_spirit_tracks.csv in the logs' folder");
    }
    TrackReport r;
    g_ground.report(g_draws, g_offset, eye, r);
    double gpu[SnowClock::kParts], cpu[SnowClock::kParts];
    g_clock.take(gpu, cpu);
    SYSTEMTIME t;
    GetLocalTime(&t);
    char time[24];
    snprintf(time, sizeof time, "%02d:%02d:%02d.%03d", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    int n = fprintf(file, "F,%s,%d,%.2f,%.1f,%d,%d,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.1f,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%.2f,%.2f,%.2f\n", time, frames,
                    frames ? (now - last) * 1000 / frames : 0.0, slowest, g_views_drawn - views, g_main_drawn - mains, gpu[0], gpu[1], gpu[2], gpu[3], cpu[0], lying, r.land, r.map_off,
                    r.meshes, r.stand, r.move, r.wheels, r.scrape, r.slow, r.turning, r.frames, r.shifts, r.redraws, r.jumps, r.presses, r.fresh, eye.x, eye.y, eye.z);
    for (const TrackReport::Part& p : r.parts) {
        n += fprintf(file, "%c,%s,%u,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%d,%d,%d,%d,%d,%.1f,%.2f,%.2f,%s\n", p.wheel ? 'W' : 'S', time, p.mesh, p.at.x, p.at.y, p.at.z, p.speed, p.spin, p.rolled,
                     p.mover, p.roller, p.rolling, p.scrapes, p.ground, p.gap * 100, p.track, p.behind, p.why);
        if (p.speed > 0.2) ++whys[std::string(p.wheel ? "wheels: " : "lowest: ") + p.why];
    }
    for (const Movers::Change& k : r.changes)
        n += fprintf(file, "K,%s,%u,%zu,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%s\n", time, k.mesh, k.count, k.at.x, k.at.y, k.at.z, k.speed, k.spin, k.rolled, k.dragged, k.to);
    if (n > 0) written += size_t(n);
    last = now, frames = 0, slowest = 0, views = g_views_drawn, mains = g_main_drawn;
    if (now - said > 10) {
        said = now;
        fflush(file);
        std::string text;
        for (const auto& [why, count] : whys) text += (text.empty() ? "" : ", ") + why + " x" + std::to_string(count);
        if (!text.empty()) swlog("snow: tracks in the last 10 s: %s", text.c_str());
        whys.clear();
    }
}

bool tread_heaps(const Plant& p);

void follow_feet(V3 eye, double dt)
{
    if (g_soles.size() > 256) g_soles.clear(); // (here: what soles_of gives points into it)
    std::vector<const Soles*> soles;
    for (const SkinDraw& d : g_skins) soles.push_back(soles_of(d, d.indices));
    static std::vector<Plant> plants;
    plants.clear();
    g_tracker.step(g_skins, soles, g_offset, dt, [](V3 at, double& y) { return g_ground.height(at, y); }, plants);
    {
        std::lock_guard guard(g_feet_lock);
        g_followed = g_tracker.places();
    }
    const bool snow = g_lying.load(std::memory_order_relaxed) >= 0.15f;
    if (g_clock.on) {
        static uint64_t said = 0;
        static size_t steps = 0;
        static double farthest = 0; // of those on foot near the camera, from where they are heard
        steps += plants.size();
        for (const Plant& p : plants)
            if (len(p.at - eye) < 12) {
                std::lock_guard guard(g_feet_lock);
                farthest = std::max(farthest, len(p.at - g_ear));
            }
        if (const uint64_t now = GetTickCount64(); now - said > 10000) {
            said = now;
            const GroundMap::Around a = g_ground.around();
            swlog("snow: views %d, %d of them the main one; marked as moving %d of %d meshes drawn", g_seen.views, g_seen.main, g_seen.marked, g_seen.meshes);
            g_seen = {0, g_seen.frames, 0, 0, 0}; // (frames go on counting)
            swlog("snow: glass: %d glass draws by the game, %d of the main view taken in %d frames (%.0f to %.0f m away); for the far map %d offered, "
                  "%d of their part drawn; %d far maps made",
                  g_glass_seen.drawn, g_glass_seen.taken, g_glass_seen.frames, g_glass_seen.taken ? g_glass_seen.nearest : 0.0, g_glass_seen.farthest,
                  g_ground.glass_offered, g_ground.glass_drawn, g_ground.far_made);
            g_glass_seen = {}, g_ground.glass_offered = g_ground.glass_drawn = g_ground.far_made = 0;
            swlog("snow: %zu meshes around, %zu move, %zu of them wheels, %zu scrape; %zu people (%zu by their body), %zu steps (heard from up to %.1f m); %zu tiles of tracks kept",
                  a.meshes, a.movers, a.wheels, a.scraping, g_tracker.places().size(), g_tracker.by_body(), steps, farthest, g_ground.kept_tiles());
            steps = 0, farthest = 0;
            if (g_smoke.on_snow || g_smoke.elsewhere) swlog("snow: tyre smoke: %d puffs came up on snow and aren't drawn, %d times one was seen elsewhere", g_smoke.on_snow, g_smoke.elsewhere);
            g_smoke = {};
        }
    }
    for (size_t i = 0; i < plants.size() && snow; ++i) {
        const Plant& p = plants[i];
        if (len(p.at - eye) > 34) continue;
        const bool on_bank = tread_heaps(p); // (what a blade pushed aside, also where the ground beside it is bare)
        if (!g_ground.open_ground(p.at + V3{0, 0.1, 0}) || (g_ground.cleared(p.at) && !on_bank)) continue;
        press(p, 0);
        // Both feet at once (a landing) are one sound, a little louder.
        const bool both = i + 1 < plants.size() && len(plants[i + 1].at - p.at) < 0.9;
        if (both) press(plants[i + 1], 0);
        const float force = both ? std::max(p.force, plants[i + 1].force) : p.force;
        if (force > 0) step_sound(p.at, both ? std::min(force * 1.25f, 1.7f) : force);
        if (both) ++i;
    }
}

// --- thrown snow ---------------------------------------------------------------------------------------------------
Spray g_spray([](const char* s) { swlog("%s", s); });
Thrower g_thrower;
Gather g_gather;                       // (what the last frame's meshes were)
Piles g_piles;                         // what blades pushed aside and left, in the world
PileView g_pile_view([](const char* s) { swlog("%s", s); });
bool g_thrown = false;                 // g_thrower is of the frame being drawn
bool piling() { return g_set.thrown && g_set.look.tracks > 0; }
bool tread_heaps(const Plant& p) { return piling() && g_piles.tread(p.at, {p.forward[0], 0, p.forward[1]}, p.length); }

// The shapes of what rolls, slides and whirls: read out of the game's buffers once, worked out in the background.
struct Shape : PartShape {
    std::future<MeshShape> coming;
    bool asked = false;
    uint64_t came = 0;                 // Movers::State::came when it was read
    double seen = 0, tried = 0;
    bool ready() const { return coming.valid() && coming.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }
};
// (never destroyed: at the game's end it would wait for a thread that is gone already)
std::unordered_map<uint64_t, Shape>& g_shapes = *new std::unordered_map<uint64_t, Shape>;
// The caller keeps a SavedState around it (its buffers are bound here). At most one read a frame: it waits for the driver.
Shape& shape_for(const MeshDraw& d, const Placed& placed, const Movers::State& state, double now, bool& may_read)
{
    Shape& s = g_shapes[shape_name(d, placed.stretch())];
    s.seen = now;
    if (s.ready()) {
        MeshShape read = s.coming.get();
        const bool same = read.known && s.mesh.known && read.points.size() == s.mesh.points.size() && len(read.lo - s.mesh.lo) < 1e-5 && len(read.hi - s.mesh.hi) < 1e-5;
        if (!same) s.mesh = std::move(read), s.round = -1, s.link = -1; // (the same: a wheel that is known for one stays one)
    }
    // (it wasn't there for a moment: a vehicle that was changed and spawned again gets the same names for other meshes. Until it is read
    // anew it is taken for what it was)
    if (s.asked && s.came != state.came && !s.coming.valid()) s.asked = false;
    // (it couldn't be read, or it rolls and rolls and is no wheel by what was read: its buffers may not have been filled yet)
    if (s.asked && !s.coming.valid() && ((!s.mesh.known && now - s.tried > 2) || (s.round < -400 && now - s.tried > 15))) s.asked = false;
    if (s.asked || !may_read) return s;
    s.asked = true, s.came = state.came, s.tried = now;
    constexpr int kMostIndices = 400000;
    if (d.count < 12 || d.count > kMostIndices || d.first < 0) return s;
    may_read = false;
    GLint bytes = 0;
    std::vector<uint16_t> indices(static_cast<size_t>(d.count));
    glBindBuffer(ARRAY_BUFFER, d.indices); // (any target will do to read it, and this one belongs to no vertex array)
    glGetBufferParameteriv(ARRAY_BUFFER, BUFFER_SIZE, &bytes);
    if (int64_t(d.first) * 2 + int64_t(d.count) * 2 > bytes) return s;
    glGetBufferSubData(ARRAY_BUFFER, intptr_t(d.first) * 2, intptr_t(d.count) * 2, indices.data());
    const auto [low, high] = std::minmax_element(indices.begin(), indices.end());
    const size_t base = *low, n = size_t(*high) - base + 1;
    glBindBuffer(ARRAY_BUFFER, d.vertices);
    glGetBufferParameteriv(ARRAY_BUFFER, BUFFER_SIZE, &bytes);
    if (int64_t(base + n) * 28 > bytes) return s;
    std::vector<uint8_t> vertices(n * 28);
    glGetBufferSubData(ARRAY_BUFFER, intptr_t(base) * 28, intptr_t(vertices.size()), vertices.data());
    s.coming = std::async(std::launch::async, [v = std::move(vertices), i = std::move(indices), n, base, stretch = placed.stretch()] { return shape_of(v.data(), n, i.data(), i.size(), base, stretch); });
    return s;
}

// What throws snow this frame: from the meshes drawn from above, all that is within some 38 m. (render thread, GL state kept by
// the caller)
void throw_snow(V3 eye, double dt, double lying)
{
    if (g_piles.lumps.noise.empty()) g_piles.lumps.noise = lump_noise();
    const double now = seconds();
    bool may_read = true;              // (one new mesh a frame: known before it sets off, mostly)
    SnowGround ground;
    ground.height = [](V3 at, double& y) { return g_ground.height(at, y); };
    ground.pressed = [](V3 at) { return g_ground.pressed(at); };
    ground.lying = lying;
    bool none = false;
    g_gather.look(g_draws, g_offset, eye, now, g_ground, [&](const MeshDraw& d, const Placed& p, const Movers::State& state, bool wanted) -> PartShape& { return shape_for(d, p, state, now, wanted ? may_read : none); }, ground, g_piles);
    static double before = 0;
    if (before > 0 && now - before > 0.15) g_thrower.paused(now - before); // (a hitch too: the thrower's clock goes on by a tenth of a second at most)
    before = now;
    g_thrower.eye = eye, g_thrower.looked = !g_draws.empty(), g_thrower.sees = Gather::kBlades - 4;
    g_thrower.step(dt, ground, g_piles, g_gather.wheels, g_gather.blades, g_gather.rotors, g_gather.gliders, g_gather.bodies);
    // Whose blades these are, for a host that pays for plowing.
    static double told = 0;
    if (now - told > 0.3) {
        told = now;
        if (link::asks_who()) {
            std::vector<std::vector<std::array<double, 3>>> blades;
            for (const auto& b : g_gather.blades) {
                if (b.line.places.empty() || std::hypot(b.speed.x, b.speed.z) < 0.3) continue;
                auto& places = blades.emplace_back();
                for (const auto& p : b.line.places) places.push_back({p.foot.x, p.foot.y, p.foot.z});
            }
            if (!blades.empty()) link::at_work(credit::whose(blades));
        }
    }
    static double tidied = 0;
    if (now - tidied > 5) {            // (a mesh gone for a while: its buffers' names may be another's by now)
        tidied = now;
        std::erase_if(g_shapes, [&](const auto& s) { return now - s.second.seen > 20 && (!s.second.coming.valid() || s.second.ready()); });
    }
    if (g_clock.on) {
        static double said = 0;
        if (now - said > 10) {
            said = now;
            swlog("snow thrown: %zu wheels (%zu with snow in them), %zu that roll and are none, %zu links of tracks, %zu of %zu sliding parts looked at, %zu rotors, %zu that glide; %zu, %zu, %zu, %zu events; %.2f m3 before blades, %zu tiles with piles (%zu KB of them kept small), %zu things in their way; %zu shapes known", g_gather.wheels.size(), g_thrower.tyres().size(), g_gather.no_wheels, g_gather.links.size(), g_gather.looked,
                  g_gather.sliding, g_gather.rotors.size(), g_gather.gliders.size(), g_thrower.wheel_events().size(), g_thrower.blade_events().size(), g_thrower.rotor_events().size(), g_thrower.glide_events().size(), g_thrower.carried(), g_piles.count(), g_piles.kept_bytes() / 1024, g_gather.bodies.size(), g_shapes.size());
            for (const auto& g : g_gather.gliders)
                for (const Runner& r : g.runners) swlog("snow thrown: a runner %.2f by %.2f m at %.1f %.1f %.1f, going %.1f m/s", r.length, r.width, r.middle.x, r.middle.y, r.middle.z, len(g.speed));
            for (const auto& b : g_gather.blades)
                if (!b.line.places.empty()) {
                    const auto &a = b.line.places.front(), &c = b.line.places.back();
                    swlog("snow thrown: a blade %.1f m wide, %.2f m high, from %.1f %.1f %.1f to %.1f %.1f %.1f, going %.1f %.1f %.1f m/s", len(c.foot - a.foot), b.line.places[b.line.places.size() / 2].top, a.foot.x, a.foot.y, a.foot.z, c.foot.x, c.foot.y, c.foot.z, b.speed.x, b.speed.y, b.speed.z);
                }
        }
    }
}

// Tyres, heaps and banks onto the game's surfaces, after the settled snow (which would cover them once more). Tyres only where a
// texture that is drawn to may be read (as Extras::settle_onto), so not on multisampled surfaces, and in the player's own view.
void draw_thrown_surfaces(const Surfaces& s, const Frame& view, V3 eye, const MapView& map, float level, bool main_view)
{
    if (!s.framebuffer || !s.color_attachment || !s.normal_attachment || !g_extras.noise()) return;
    if (main_view) g_pile_view.update(g_piles, eye);
    const bool on_tyres = main_view && !s.samples && glTextureBarrier && !g_thrower.tyres().empty();
    if (!on_tyres && g_thrower.heaps().empty() && g_pile_view.nothing()) return;
    Frame f = view;
    f.width = uint32_t(s.width), f.height = uint32_t(s.height);
    glBindFramebuffer(DRAW_FRAMEBUFFER, s.framebuffer);
    glViewport(0, 0, s.width, s.height);
    glDisable(DEPTH_TEST);
    glDisable(SCISSOR_TEST);
    glDisable(STENCIL_TEST);
    glDepthMask(0);
    glColorMask(1, 1, 1, 1);
    if (on_tyres) {
        // The nearest to the eye, if there are more than are drawn at once.
        std::vector<WheelPose> tyres = g_thrower.tyres();
        std::sort(tyres.begin(), tyres.end(), [&](const WheelPose& a, const WheelPose& b) { return len(a.at - eye) < len(b.at - eye); });
        const GLenum only = s.color_attachment;
        glDrawBuffers(1, &only);
        glTextureBarrier();
        for (size_t i = 0; i < tyres.size() && i < 64; i += 16)
            g_spray.wheels(f, eye, {tyres.begin() + ptrdiff_t(i), tyres.begin() + ptrdiff_t(std::min(i + 16, tyres.size()))}, g_extras.noise(), s.depth, s.normal);
        std::vector<LinkPose> links = g_gather.links;
        snow_on_links(links, g_thrower.tyres());
        if (links.size() > Spray::kMostLinks) std::sort(links.begin(), links.end(), [&](const LinkPose& a, const LinkPose& b) { return len(a.middle - eye) < len(b.middle - eye); });
        g_spray.links(f, eye, links, g_extras.noise(), s.depth, s.normal);
        glTextureBarrier();
    }
    if (!g_thrower.heaps().empty() || !g_pile_view.nothing()) {
        for (int i = 0; i < 2; ++i) glActiveTexture(TEXTURE0 + i), glBindTexture(TEXTURE_2D, 0); // (the depth is written now)
        const GLenum both[2] = {GLenum(s.color_attachment), GLenum(s.normal_attachment)};
        glDrawBuffers(2, both);
        for (const Thrower::Heap& h : g_thrower.heaps()) {
            const bool seen = std::any_of(h.rows.begin(), h.rows.end(), [&](const PileRow& r) {
                const V3 to = r.at - eye;
                return len(to) < 220 && to.x * f.row3[0] + to.y * f.row3[1] + to.z * f.row3[2] > -2;
            });
            if (seen) g_spray.pile(f, eye, h.rows, h.rolled, g_extras.noise());
        }
        g_pile_view.draw(f, eye, map, g_extras.noise(), level);
        if (glTextureBarrier) glTextureBarrier();
    }
    glDrawBuffers(s.draw_count, s.draw_buffers); // (the game's own, as they were)
}

// A main view's surfaces are drawn, its lights come next: the splash shader is current, the surfaces are the target.
void surfaces_drawn()
{
    const bool gl_ok = gl::ready();
    ++g_views_begun;
    g_collect_lamps = false;
    g_recording = Recording::off;
    g_wide_part = -1;
    g_main_glass.surfaces(false);
    if (!g_framed) g_thrown = false;   // (set again below, once it is known what is thrown in this frame)
    const bool recorded = std::exchange(g_recorded, false);
    if (!gl_ok || g_failed.load(std::memory_order_relaxed) || !g_set.enabled) return g_roof.surfaces(false);
    GLint program = 0, viewport[4] = {};
    glGetIntegerv(CURRENT_PROGRAM, &program);
    glGetIntegerv(VIEWPORT, viewport);
    if (program <= 0) return g_roof.surfaces(false);
    const bool full_size = g_scene_w && uint32_t(viewport[2]) == g_scene_w && uint32_t(viewport[3]) == g_scene_h;
    View v;
    if (!read_splash_program(GLuint(program), v.vp, v.roof)) return g_roof.surfaces(false);
    v.valid = true;
    auto ours = [&] {
        g_collect_lamps = true;
        g_lamps.clear();
        g_view = v;
    };
    if (!g_have_offset) {
        g_roof.surfaces(full_size && !g_framed);
        if (full_size && !g_framed) { // nothing is drawn before the first snow of all, but the time in a dry world counts: it isn't one just come to when that begins
            const bool fresh = world_changed();
            step_settled({}, fresh);
            if (fresh) link::world_changed();
            if (g_settled.here >= Settled::kArriving) g_as_host = false;
        }
        if (full_size) ours();
        return;
    }
    double vp[16];
    to_double(v.vp, vp);
    SettleFrame f;
    f.view = g_lit;
    V3 cam_g;
    if (!set_camera(f.view, vp, nullptr, cam_g)) return g_roof.surfaces(false);
    if (full_size && !g_framed && g_main.valid && g_without_main < 3) g_offset = offset_now(g_offset, cam_g, g_main.eye);
    const V3 eye = cam_g - g_offset;
    ++g_seen.views, ++g_views_drawn;
    bool main_view = full_size && !g_framed;
    if (full_size) {
        const float* a = f.view.row3;
        const float* b = g_main.row3;
        if (main_view && g_main.valid && g_without_main < 3) main_view = len(eye - g_main.eye) < 4 && a[0] * b[0] + a[1] * b[1] + a[2] * b[2] > 0.7f;
        g_looked.eye = eye, std::copy_n(a, 3, g_looked.row3), g_looked.valid = true;
    }
    g_roof.surfaces(main_view);
    struct SettledMark {
        bool main;
        ~SettledMark()
        {
            if (main) g_marks.mark(FrameMarks::settled);
        }
    } settled_mark{main_view};
    if (main_view) g_marks.mark(FrameMarks::surfaces);
    // Meshes are only drawn again in the frame they were recorded in: a world left behind has taken its own with it.
    if (main_view && !recorded) g_draws.clear(), g_skins.clear();
    if (main_view) ours(), g_framed = true, ++g_seen.main, ++g_main_drawn;
    else g_wide.clear(); // (another view's shadow maps)
    if (!full_size) g_cap.valid = false; // (and its snow: not for the player's next picture)
    if (main_view) listen(eye, vp);
    g_no_weather = no_weather_here(eye);
    // Tracks shared: every main frame, so the host hears of this game's snow also when none lies.
    double refill = g_set.look.refill > 0 ? g_amount.load(std::memory_order_relaxed) / (g_set.look.refill * 60.0) : 0;
    link::Drawing shared;
    shared.eye = eye, shared.piles = piling() ? &g_piles : nullptr;
    auto share_before = [&](bool weather) {
        if (!main_view || !g_shared) return;
        const bool snowing = snowing_now();
        shared.weather = weather, shared.arriving = g_as_host, shared.level = g_settled.level, shared.snowfall = snowing ? g_amount.load(std::memory_order_relaxed) : 0.0;
        link::before(g_ground, shared, refill, g_host_says);
    };
    if (g_no_weather) {
        share_before(false);
        g_lying.store(0, std::memory_order_relaxed);
        return;
    }
    const bool fresh = main_view && world_changed();
    if (main_view) step_settled(eye, fresh);
    if (fresh) g_ground.new_world(), link::world_changed(), g_extras.forget_depth(), g_melting.clear(), g_blending.clear(), g_thrower.clear(), g_piles.clear(), g_shapes.clear();
    if (main_view) g_extras.read_depth_kind();
    f.view.depth_ray = g_extras.depth_ray();
    share_before(true);
    // The last of the snow is gone: the tracks too. (Here, before nothing is left to draw; shared: the host says it, for
    // everyone at once.)
    if (main_view && g_settled.thawed() && !(g_shared && link::sharing())) {
        g_ground.melt(), g_thrower.clear(), g_piles.clear();
        swlog("snow: all the snow melted: the tracks went with it");
    }
    const float level = float(g_settled.lying()) * g_set.look.settled;
    g_lying.store(level, std::memory_order_relaxed);
    Surfaces s;
    g_extras.onto_game = g_set.onto_game;
    if (level <= 0.004f || !g_extras.surfaces(s)) return;
    g_normals_at = s.normal_at;

    const SavedState saved;
    if (main_view) {
        static double last = 0;
        const double now = seconds(), dt = std::clamp(now - last, 0.0, 0.25);
        last = now;
        std::vector<Footprint> feet;
        {
            std::lock_guard guard(g_feet_lock);
            feet.swap(g_feet);
        }
        if (g_set.look.tracks <= 0) feet.clear();
        static double without = 0;
        static bool logged = false;
        without = g_draws.empty() ? without + dt : 0;
        if (without > 5 && !logged) {
            logged = true;
            swlog("snow: the game drew nothing from above for 5 s: no settled snow until it does");
        }
        const SnowClock::Span clock(g_clock, SnowClock::map);
        g_melting.take(g_ground.poured, dt, GetTickCount64());
        log_melting(eye, g_ground.poured);
        for (const MeltSpot& m : g_ground.poured) // (heat 1: 10 cm of snow)
            if (double y = 0; m.heat > 0 && g_piles.ground(m.at.x, m.at.z, y) && m.at.y - y < m.high + Piles::kHighest && m.at.y - y > -1) g_piles.melt(m.at, m.radius, m.heat * 0.10);
        g_piles.fall(refill * dt * 255);
        g_ground.frame(g_draws, g_wide, eye, g_offset, g_extras.noise(), level, dt, refill, feet,
                           g_set.look.tracks > 0);
        if (g_shared) link::after(g_ground, shared);
        g_wide.clear();
        g_glass.clear();
        g_main_glass.surfaces(true); // its glass comes next
        follow_feet(eye, dt);
        log_tracks(eye, level);
        if (!piling() && !g_piles.empty()) g_piles.clear();
        if (piling()) throw_snow(eye, dt, level), g_thrown = true;
        else if (!g_thrower.idle()) g_thrower.clear();
    }
    f.map = g_ground.view(eye);
    f.world[0] = float(wrap(eye.x, 1024)), f.world[1] = float(eye.y), f.world[2] = float(wrap(eye.z, 1024));
    f.settled = level;
    f.depth = g_set.look.depth, f.see = g_set.look.see, f.thin = g_set.look.thin;
    f.main_view = main_view;
    // Everyone near: no snow on them.
    for (const SkinDraw& d : g_skins) {
        const Soles* known = soles_of(d, d.indices);
        if (!known || !known->sampled || f.people.size() >= SettleFrame::kPeople) continue;
        SettleFrame::Person p;
        V3 at[Soles::kSkin], middle;
        for (int i = 0; i < Soles::kSkin; ++i) at[i] = skin_point(d, known->skin[i], g_offset) - eye, middle = middle + at[i] * (1.0 / Soles::kSkin);
        double reach = 0;
        for (int i = 0; i < Soles::kSkin; ++i) {
            p.at[i][0] = float(at[i].x), p.at[i][1] = float(at[i].y), p.at[i][2] = float(at[i].z);
            reach = std::max(reach, len(at[i] - middle));
        }
        if (!(reach < 3) || len(middle) > 60) continue;
        p.around[0] = float(middle.x), p.around[1] = float(middle.y), p.around[2] = float(middle.z), p.around[3] = float(reach + SettleFrame::kSkinReach);
        f.people.push_back(p);
    }
    const SnowClock::Span clock(g_clock, SnowClock::surface);
    g_extras.settle(s, f);
    if (piling()) draw_thrown_surfaces(s, f.view, eye, f.map, level, main_view);
}

using DepthPass_t = void(__fastcall*)(void*, void*, void*, void*, void*, void*, void*, void*, int, char);
using DepthMesh_t = void(__fastcall*)(void*, void*, uint64_t, int, float*);
using SkinMesh_t = void(__fastcall*)(void*, void*, uint64_t, int, float*, float*, int);
using GlassMesh_t = void(__fastcall*)(void*, void*, uint64_t, int, float*, uint64_t); // (last: its colour, four bytes)
GlassMesh_t g_orig_glass = nullptr;
using PlaySound_t = void*(__fastcall*)(void*, void*, void*, double*, float, float, float, float, float, char, char);
DepthPass_t g_orig_pass = nullptr;
DepthMesh_t g_orig_mesh = nullptr;
PlaySound_t g_orig_play = nullptr;
SkinMesh_t g_orig_skin = nullptr;
using WeatherTick_t = void(__fastcall*)(void*, void*);
WeatherTick_t g_orig_tick = nullptr;

// Slipping tyres smoke where no snow is seen, and only there (snow_smoke.h).
using Puffs_t = void(__fastcall*)(void*, void*, void*, void*, void*, void*);
Puffs_t g_orig_puffs = nullptr;
uint32_t g_puff_sources = 0;

// (too far away to know: as on snow, on which black smoke looks worse than none on a road)
bool smokes_on_snow(V3 at) { return g_ground.snow_seen(at) != 0; }

void __fastcall puffs_detour(void* puffs, void* a, void* b, void* c, void* d, void* e)
{
    static double before = 0;
    static bool as_known = true;
    const double now = seconds(), since = std::clamp(now - before, 0.0, 1.0);
    before = now;
    if (as_known && puffs && !g_failed && g_set.enabled && g_lying.load(std::memory_order_relaxed) > 0.25f && !smoke_off_snow(puffs, g_puff_sources, since + 0.05, &smokes_on_snow, g_smoke)) {
        as_known = false;
        swlog("snow: the game's tyre smoke isn't as expected: slipping tyres smoke on snow too");
    }
    static bool told[2] = {};
    if (g_smoke.on_snow && !std::exchange(told[0], true)) swlog("snow: a tyre slipped on snow: no smoke");
    if (g_smoke.elsewhere && !std::exchange(told[1], true)) swlog("snow: a tyre slipped where no snow is seen: it smokes");
    g_orig_puffs(puffs, a, b, c, d, e);
}

void __fastcall weather_tick_detour(void* w, void* camera)
{
    g_orig_tick(w, camera);
    if (w) g_ticked.store(at<uint32_t>(w, kSnowCount), std::memory_order_relaxed);
    if (g_world.ticked(w, GetTickCount64())) g_falling.store(at<uint32_t>(w, kSnowCount), std::memory_order_relaxed);
}

void __fastcall depth_pass_detour(void* a, void* b, void* c, void* d, void* e, void* scene, void* g, void* h, int lod, char flag)
{
    g_recording = Recording::off;
    // (this may be the first thing of all that is drawn: a menu whose world has snow falling)
    const bool snow = g_set.enabled && !g_failed.load(std::memory_order_relaxed) && (g_settled.level > 0 || g_amount.load(std::memory_order_relaxed) > 0) && gl::ready();
    const GLuint bound = snow && flag ? depth_map_bound() : 0;
    if (snow && flag) g_roof.pass(bound); // (the flag: this one is seen from above, the others are shadow maps)
    const bool wanted = snow && g_roof.map();
    static Usually roofs; // (whether a pass without the flag draws the roof map all the same: never seen; if it is, always asked)
    if (wanted && (flag ? bound == g_roof.map() : roofs(0, [] { return int(depth_map_bound() == g_roof.map()); }, [](int is) { return is != 0; }) != 0)) {
        g_marks.mark(FrameMarks::roof);
        g_draws.clear();
        g_skins.clear();
        g_wide.clear();
        g_recording = Recording::pass;
        g_recorded = true;
    } else if (wanted && g_ground.wide_part() >= 0) { // a shadow map
        g_wide_part = g_ground.wide_part();
        if (g_wide.empty()) g_wide.emplace_back(); // (seen, even if this part of the meshes is none)
    }
    g_orig_pass(a, b, c, d, e, scene, g, h, lod, flag);
    g_wide_part = -1;
    if (g_recording == Recording::pass) {
        g_recording = Recording::after; // the rest of the roof map's meshes follow one by one
        g_after_material = nullptr;
    }
}

void __fastcall skin_mesh_detour(void* material, void* mesh, uint64_t first, int count, float* world, float* bones, int bone_count)
{
    if (g_recording == Recording::pass && mesh && world && bones && bone_count > 0 && bone_count <= 64 && g_skins.size() < 64) {
        SkinDraw d;
        d.vertices = at<uint32_t>(mesh, kMeshVertices);
        d.indices = count ? count : at<int>(mesh, kMeshCount);
        std::memcpy(d.world, world, sizeof d.world);
        bool twice = false; // the pass draws each character two times
        for (const SkinDraw& o : g_skins) twice = twice || (o.vertices == d.vertices && std::memcmp(o.world, d.world, sizeof d.world) == 0);
        if (!twice) {
            d.bones.assign(bones, bones + size_t(bone_count) * 16);
            g_skins.push_back(std::move(d));
        }
    }
    g_orig_skin(material, mesh, first, count, world, bones, bone_count);
}

// What moves is marked while the game draws it into the surfaces: the normals' alpha, the light factor, becomes a hair less than
// one (snow_marks.h). The surface shader leaves those alone.

class Mark {
public:
    // before, now: where the game says it was a tick ago and is (null: this way of drawing has no such thing)
    Mark(int way, void* material, void* mesh, const float* before, const float* now)
    {
        if (g_normals_at < 0 || g_normals_at > 7 || !mesh || g_lying.load(std::memory_order_relaxed) <= 0) return;
        ++g_seen.meshes;
        if (!g_ground.vehicle({at<uint32_t>(mesh, kMeshVertices), at<uint32_t>(mesh, kMeshIndices), at<int>(mesh, kMeshCount)}, before, now)) return;
        // The game's own blending: asked for once in a view. What a list of meshes changes of it (each begins with its material) is
        // nearly always the same, nothing: that is looked at again now and then.
        const bool view = view_ != g_views_begun || frame_ != g_seen.frames;
        if (view) {
            view_ = g_views_begun, frame_ = g_seen.frames;
            read(views_);
        }
        if (view || material != material_ || way != way_) {
            material_ = material, way_ = way;
            enum { plain, blends, other };
            std::copy_n(views_, 6, was_);
            const uint64_t key = uint64_t(reinterpret_cast<uintptr_t>(material)) * 8 + uint64_t(way);
            blending_ = g_blending(key, [&]() -> int {
                read(was_);
                if (glIsEnabledi(BLEND, GLuint(g_normals_at))) return blends;
                return std::equal(was_, was_ + 6, views_) ? plain : other;
            }, [](int answer) { return answer == other; }) == blends;
        }
        if (blending_) return;
        ++g_seen.marked;
        glBlendColor(0, 0, 0, g_gather.mark(at<uint32_t>(mesh, kMeshVertices), at<uint32_t>(mesh, kMeshIndices)));
        glBlendEquationSeparate(FUNC_ADD, FUNC_ADD);
        glBlendFuncSeparate(ONE, ZERO, CONSTANT_ALPHA, ZERO);
        glEnablei(BLEND, GLuint(g_normals_at));
        on_ = true;
    }
    ~Mark()
    {
        if (!on_) return;
        glDisablei(BLEND, GLuint(g_normals_at));
        glBlendFuncSeparate(GLenum(was_[0]), GLenum(was_[1]), GLenum(was_[2]), GLenum(was_[3]));
        glBlendEquationSeparate(GLenum(was_[4]), GLenum(was_[5]));
    }
    Mark(const Mark&) = delete;
    Mark& operator=(const Mark&) = delete;

private:
    static constexpr GLenum kBlend[6] = {BLEND_SRC_RGB, BLEND_DST_RGB, BLEND_SRC_ALPHA, BLEND_DST_ALPHA, BLEND_EQUATION_RGB, BLEND_EQUATION_ALPHA};
    static void read(GLint (&state)[6]) { for (int i = 0; i < 6; ++i) glGetIntegerv(kBlend[i], &state[i]); }
    static inline GLint views_[6] = {}, was_[6] = {}; // at the view's first list; at this one
    static inline void* material_ = nullptr;
    static inline int way_ = -1, frame_ = -1, view_ = -1;
    static inline bool blending_ = false;
    bool on_ = false;
};

// (pointers and whole numbers only: passed on as they came, in as many slots as the longest of them takes)
using SurfaceMesh_t = void(__fastcall*)(void*, void*, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                                        uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
SurfaceMesh_t g_orig_surface[6] = {};

template <int N>
void __fastcall surface_mesh_detour(void* material, void* mesh, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g,
                                    uint64_t h, uint64_t i, uint64_t j, uint64_t k, uint64_t l, uint64_t m, uint64_t n, uint64_t o)
{
    // (the fifth to seventh are the mesh's place, and the ones it is between; the second function draws many at once)
    const Mark mark(N, material, mesh, N == 1 ? nullptr : reinterpret_cast<const float*>(d), N == 1 ? nullptr : reinterpret_cast<const float*>(e));
    g_orig_surface[N](material, mesh, a, b, c, d, e, f, g, h, i, j, k, l, m, n, o);
}

void __fastcall depth_mesh_detour(void* material, void* mesh, uint64_t first, int count, float* world)
{
    if (g_wide_part >= 0 && mesh && world && g_wide.size() < kMostDraws) {
        MeshDraw d;
        d.vertices = at<uint32_t>(mesh, kMeshVertices), d.indices = at<uint32_t>(mesh, kMeshIndices);
        d.first = int(uint32_t(first)), d.total = at<int>(mesh, kMeshCount), d.count = count ? count : d.total;
        std::memcpy(d.world, world, sizeof d.world);
        if (GroundMap::part_of(d) == g_wide_part) g_wide.push_back(d);
    }
    if (g_recording != Recording::off) {
        if (g_recording == Recording::after && material != g_after_material) {
            g_after_material = material;
            if (!g_roof.map() || depth_map_bound() != g_roof.map()) g_recording = Recording::off;
        }
        if (g_recording != Recording::off && mesh && world && g_draws.size() < kMostDraws) {
            MeshDraw d;
            d.vertices = at<uint32_t>(mesh, kMeshVertices), d.indices = at<uint32_t>(mesh, kMeshIndices);
            d.first = int(uint32_t(first)), d.total = at<int>(mesh, kMeshCount), d.count = count ? count : d.total;
            std::memcpy(d.world, world, sizeof d.world);
            g_draws.push_back(d);
        }
    }
    g_orig_mesh(material, mesh, first, count, world);
}

// The game draws glass (roof panels, windows) after the view's surfaces: kept for the far map, which the shadow maps feed, and
// they never have glass. The roof map has it, so up close the snow map knows it anyway.
void __fastcall glass_mesh_detour(void* renderer, void* mesh, uint64_t first, int count, float* world, uint64_t colour)
{
    ++g_glass_seen.drawn;
    if (g_main_glass.taking() && mesh && world && g_glass.size() < kMostDraws) {
        ++g_glass_seen.taken;
        MeshDraw d;
        d.vertices = at<uint32_t>(mesh, kMeshVertices), d.indices = at<uint32_t>(mesh, kMeshIndices);
        d.first = int(uint32_t(first)), d.total = at<int>(mesh, kMeshCount), d.count = count ? count : d.total;
        std::memcpy(d.world, world, sizeof d.world);
        g_glass.push_back(d);
    }
    g_orig_glass(renderer, mesh, first, count, world, colour);
}

// The game plays a step here. True when it belongs in snow: then the game's own is silent. Whoever's feet are followed has
// their steps from there; for anyone else this is the step.
bool step_in_snow(V3 at)
{
    if (g_failed.load(std::memory_order_relaxed) || !g_set.enabled || g_lying.load(std::memory_order_relaxed) < 0.15f) return false;
    if (!g_ground.open_ground(at)) return false;
    const bool bare = g_ground.cleared(at);
    const uint64_t now = GetTickCount64();
    Plant p;
    {
        std::lock_guard guard(g_feet_lock);
        for (const FootTracker::Place& f : g_followed) {
            const V3 d = f.at - at;
            // (on a deck over the snow the step is the game's own)
            if (d.x * d.x + d.z * d.z < 1.5 * 1.5 && std::fabs(d.y) < 2.5) return f.down && g_set.look.steps > 0 && g_steps.ready() && !g_ground.cleared(f.at);
        }
        Walker* who = nullptr;
        double nearest = 2.8;
        for (Walker& w : g_walkers) {
            const double d = len(at - w.at);
            if (now - w.ms < 4000 && d < nearest) nearest = d, who = &w;
        }
        p.at = at;
        V3 ahead = {-g_ear_right.z, 0, g_ear_right.x}; // the first step: the way the camera looks
        if (who && nearest > 0.12) ahead = at - who->at;
        const double flat = std::sqrt(ahead.x * ahead.x + ahead.z * ahead.z);
        if (flat > 1e-6) p.forward[0] = float(ahead.x / flat), p.forward[1] = float(ahead.z / flat);
        if (!who) {
            if (g_walkers.size() >= 64) g_walkers.erase(g_walkers.begin());
            who = &g_walkers.emplace_back();
        }
        p.side = who->side = -who->side;
        who->at = at, who->ms = now;
    }
    if (bare) return false; // the game's own step
    press(p, 0.09f);
    if (g_set.look.steps <= 0) return false; // prints only: the game's own step is heard
    step_sound(at, 1);
    return g_steps.ready();
}

bool is_footstep(const void* sound)
{
    static constexpr char kFolder[] = "audio/footsteps/";
    const auto* name = *static_cast<const char* const*>(sound);
    const uint32_t length = *reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(sound) + 8);
    return name && length > sizeof kFolder && length < 260 && std::memcmp(name, kFolder, sizeof kFolder - 1) == 0;
}

void* __fastcall play_sound_detour(void* manager, void* out, void* sound, double* pos, float near_by, float far_off, float volume,
                                   float start, float pitch, char loop, char flag)
{
    if (sound && pos && is_footstep(sound) && step_in_snow({pos[0], pos[1], pos[2]})) volume = 0; // the step in snow instead
    return g_orig_play(manager, out, sound, pos, near_by, far_off, volume, start, pitch, loop, flag);
}

// The game's volume sliders (its settings file), looked at again when it changes.
void read_volume()
{
    static uint64_t seen = 0;
    wchar_t folder[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", folder, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    const std::wstring path = std::wstring(folder) + L"\\Stormworks\\save.xml";
    WIN32_FILE_ATTRIBUTE_DATA info = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) return;
    const uint64_t stamp = uint64_t(info.ftLastWriteTime.dwHighDateTime) << 32 | info.ftLastWriteTime.dwLowDateTime;
    if (stamp == seen || info.nFileSizeHigh || info.nFileSizeLow > 8u << 20) return;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    std::string text(info.nFileSizeLow, '\0');
    DWORD got = 0;
    const bool ok = ReadFile(file, text.data(), DWORD(text.size()), &got, nullptr) != 0;
    CloseHandle(file);
    if (!ok) return;
    text.resize(got);
    auto value = [&](const char* name, float otherwise) {
        const size_t at = text.find(std::string(name) + "=\"");
        return at == std::string::npos ? otherwise : std::clamp(float(std::atof(text.c_str() + at + std::strlen(name) + 2)), 0.0f, 1.0f);
    };
    g_sound_volume.store(value("volume_master", 1) * value("volume_sounds", 1), std::memory_order_relaxed);
    seen = stamp;
}

using SplashBind_t = void(__fastcall*)(void*, void*, void*, void*, void*, void*);
using PointLamp_t = void(__fastcall*)(void*, void*, void*, float*, void*);
using SpotLamp_t = void(__fastcall*)(void*, void*, float*, void*, float*);
SplashBind_t g_orig_splash = nullptr;
PointLamp_t g_orig_point = nullptr;
SpotLamp_t g_orig_spot = nullptr;

void __fastcall splash_detour(void* material, void* camera, void* prev, void* next, void* roof_camera, void* color)
{
    g_orig_splash(material, camera, prev, next, roof_camera, color);
    surfaces_drawn();
}

constexpr size_t kMostLamps = 4096;
void __fastcall point_lamp_detour(void* material, void* mesh, void* world, float* pos, void* lamp)
{
    if (g_collect_lamps && pos && lamp && g_lamps.size() < kMostLamps) {
        GameLamp l;
        for (int k = 0; k < 3; ++k) l.pos[k] = pos[k], l.color[k] = at<float>(lamp, kPointColor + 4 * k);
        l.range = at<float>(lamp, kPointRange);
        g_lamps.push_back(l);
    }
    g_orig_point(material, mesh, world, pos, lamp);
}

void __fastcall spot_lamp_detour(void* material, void* mesh, float* world, void* lamp, float* beam)
{
    if (g_collect_lamps && world && lamp && beam && g_lamps.size() < kMostLamps) {
        GameLamp l;
        for (int k = 0; k < 3; ++k) l.pos[k] = world[12 + k], l.color[k] = at<float>(lamp, kSpotColor + 4 * k);
        l.range = at<float>(lamp, kSpotRange);
        l.spot = true;
        std::memcpy(l.beam, beam, sizeof l.beam);
        g_lamps.push_back(l);
    }
    g_orig_spot(material, mesh, world, lamp, beam);
}

// --- per frame -----------------------------------------------------------------------------------------------------
Renderer g_renderer([](const char* s) { swlog("%s", s); });
LightReader g_light([](const char* s) { swlog("%s", s); });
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

// What the wind carries over the ground and through the air.
struct Air {
    Streams streams;
    V3 veil, eye;
    bool have_eye = false;
} g_air;
bool g_air_drawn = false; // in this scene event

// --- northern lights ------------------------------------------------------------------------------------------------
Aurora g_aurora([](const char* s) { swlog("%s", s); });
bool g_aurora_done = false; // in this scene event

// Under the flakes and the snowy air. Every player's are the same: they follow the real world's clock (snow_aurora.h).
void draw_aurora(const Frame& f)
{
    g_aurora_done = true;
    if (!g_set.aurora) return;
    FILETIME t;
    GetSystemTimeAsFileTime(&t);
    const double utc = double(uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime) * 1e-7 - 11644473600.0;
    AuroraNow now = aurora_at(utc);
    if (g_set.aurora_test) {
        now = aurora_of(g_set.aurora_test, std::fmod(utc, AuroraTimes::kSlot));
        now.shape = g_set.aurora_test - 1, now.there = 1;
    }
    if (now.there <= 0) return;
    const double night = night_of(f);
    static int64_t said = 0;
    static bool dark = false;
    if (const int64_t slot = int64_t(utc / AuroraTimes::kSlot); slot != said || dark != (night > 0.5)) { // (once for each: also why there are none to be seen)
        said = slot, dark = night > 0.5;
        swlog("northern lights: shape %d, brightness %.2f, for %.0f more minutes; night %.2f (sky %.3f to %.3f, sun %.3f at %.2f)", now.shape + 1, now.bright, (AuroraTimes::kSlot - now.since) / 60, night,
              brightness_of(f.sky_horizon), brightness_of(f.sky_zenith), brightness_of(f.sun), f.to_sun[1]);
    }
    // (falling snow hides a part of them, never all: everyone sees them)
    const double seen = g_set.aurora_strength * night * now.there * (1 - 0.45 * std::clamp(double(f.amount) * 1.5, 0.0, 1.0));
    if (seen <= 0.004) return;
    GameTarget target;
    if (!g_extras.noise() || !g_extras.game_target(f, target)) return;
    glBindFramebuffer(DRAW_FRAMEBUFFER, target.framebuffer);
    const GLenum only = target.attachment;
    glDrawBuffers(1, &only);
    g_aurora.draw(f, now, seen, target, g_extras.noise());
    glBindFramebuffer(DRAW_FRAMEBUFFER, target.framebuffer);
    GLenum restore[8];
    for (int i = 0; i < target.draw_count; ++i) restore[i] = GLenum(target.buffers[i]);
    glDrawBuffers(target.draw_count, restore); // (the game's own, as they were)
}

// What flies, over the lit picture and under the flakes.
void draw_thrown_air(const Frame& f, V3 eye, const Look& look)
{
    if (!g_thrown || (g_thrower.wheel_events().empty() && g_thrower.blade_events().empty() && g_thrower.rotor_events().empty() && g_thrower.glide_events().empty())) return;
    GameTarget t;
    if (!g_extras.noise() || !g_extras.game_target(f, t)) return;
    const double windy = len(g_wind_smooth);
    const V3 wind = windy > 8 ? g_wind_smooth * (8 / windy) : g_wind_smooth;
    glBindFramebuffer(DRAW_FRAMEBUFFER, t.framebuffer);
    const GLenum only = t.attachment;
    glDrawBuffers(1, &only);
    glDisable(SCISSOR_TEST);
    glDisable(STENCIL_TEST);
    glDisable(FRAMEBUFFER_SRGB);
    glDepthMask(0);
    glColorMask(1, 1, 1, 1);
    g_spray.draw(t.framebuffer, f, look, eye, g_thrower.rotor_events(), Thrower::rotor_style(), wind, g_extras.noise(), t.depth);
    g_spray.draw(t.framebuffer, f, look, eye, g_thrower.blade_events(), g_thrower.blade_style(), wind, g_extras.noise(), t.depth);
    g_spray.draw(t.framebuffer, f, look, eye, g_thrower.glide_events(), g_thrower.glide_style(), wind, g_extras.noise(), t.depth);
    g_spray.draw(t.framebuffer, f, look, eye, g_thrower.wheel_events(), g_thrower.wheel_style(), wind, g_extras.noise(), t.depth);
    GLenum restore[8];
    for (int i = 0; i < t.draw_count; ++i) restore[i] = GLenum(t.buffers[i]);
    glDrawBuffers(t.draw_count, restore); // (the game's own, as they were)
}

bool draw_air(const Frame& f, V3 eye, double dt, float snowfall, const Look& look) // true: the haze too
{
    V3 moved = g_air.have_eye ? eye - g_air.eye : V3{};
    if (len(moved) > 300) moved = {};
    g_air.eye = eye;
    g_air.have_eye = true;
    g_air.streams.step(moved, g_wind_smooth, dt);
    g_air.veil = g_air.veil + g_wind_smooth * (0.8 * dt);
    g_air.veil = {wrap(g_air.veil.x, 1024), 0, wrap(g_air.veil.z, 1024)};
    AirFrame a;
    a.world[0] = float(wrap(eye.x, 1024)), a.world[1] = float(eye.y), a.world[2] = float(wrap(eye.z, 1024));
    const double speed = std::sqrt(g_wind_smooth.x * g_wind_smooth.x + g_wind_smooth.z * g_wind_smooth.z);
    if (speed > 1e-6) a.wind[0] = float(g_wind_smooth.x / speed), a.wind[1] = float(g_wind_smooth.z / speed);
    a.wind_speed = float(speed);
    a.veil_drift[0] = float(g_air.veil.x), a.veil_drift[1] = float(g_air.veil.z);
    for (int i = 0; i < 2; ++i)
        a.stream_phase[i][0] = float(g_air.streams.along[i]), a.stream_phase[i][1] = float(g_air.streams.across[i]);
    a.snowfall = snowfall;
    a.map = g_ground.view(eye);
    g_air_drawn = true;
    const SnowClock::Span clock(g_clock, SnowClock::air);
    const bool haze = g_extras.air(f, a, look);
    draw_thrown_air(f, eye, look);
    return haze;
}

void on_scene(const swml_event* e, void*)
{
    Capture cap = g_cap;
    g_cap.valid = false;
    const uint64_t now_ms = GetTickCount64();
    count_flush(now_ms);
    const bool snow_recent = g_good.valid && now_ms - g_good_ms < 3000;
    // The snow stopped or the world was left: forget the mesh, whose address may be reused. Not while the game only stands
    // still: it goes on drawing the last picture, and without the mesh all of the snow would be gone until it runs again.
    if (g_lasts.ended(g_builds.load(std::memory_order_relaxed), SnowLasts::flakes(g_ticked.load(std::memory_order_relaxed), now_ms, g_build_ms.load(std::memory_order_relaxed)))) {
        // (the next build makes the mesh whole again before any draw needs it)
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
        if (!ok && g_good.valid && now_ms - g_good_ms < kHoldMs && g_light.camera(g_good_cam_g, vp)) {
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
    if (!g_light.read(f, cam_g, underwater, camera_height, now_ms)) {
        ++g_counts.no_light;
        return skipped("no light program for this view");
    }
    // (the held capture may be from before the renderer moved its origin, e.g. on a teleport: the light pass knows better)
    V3 lit;
    if (held && g_light_offset && g_light.graphics_offset(lit)) eye = cam_g - lit;
    g_offset = whole_offset(cam_g - eye);
    eye = cam_g - g_offset;
    g_have_offset = true;
    if (!held) g_light_offset = g_light.graphics_offset(lit) && len(lit - g_offset) < 0.5;
    if (underwater) {
        g_air_drawn = true, g_aurora_done = true; // nothing in the air to draw
        return;
    }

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
    Look look = g_set.look;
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
    f.far_plane = s.far_plane, f.depth_log_c = s.depth_log_c, f.depth_ray = g_extras.depth_ray();
    f.weather_depth = cap.has_weather ? cap.weather_tex : 0;
    f.amount = g_amount.load(), f.size = g_size.load();
    f.sea_y = float(camera_height < 1e8 ? camera_height : eye.y);
    g_lit = f;
    listen(eye, vp);
    pick_lamps(f, g_lamps, cam_g, 1);
    draw_aurora(f);
    if (draw_air(f, eye, dt, f.amount, look)) look.haze = 0; // (drawn)
    if (look.lamps > 0)
        for (int i = 0; i < f.lamp_count; ++i)
            for (int k = 0; k < 3; ++k) f.lamps[i].color[k] *= look.lamps;
    else f.lamp_count = 0;
    {
        const SnowClock::Span clock(g_clock, SnowClock::flakes);
        GameTarget on_game;
        const bool game = g_extras.game_target(f, on_game);
        if (!g_renderer.draw(f, look, game ? &on_game : nullptr)) return fail("the scene can't be drawn to");
    }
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

// Snow still lies after the last flake: its glitter, with the camera of the surfaces it was painted on.
void draw_settled_only(const swml_render_scene& s)
{
    if (!g_view.valid || g_failed || !g_set.enabled || g_settled.level <= 0 || !g_have_offset || g_no_weather) return;
    if (!s.color_texture || !s.depth_texture || s.width < 16 || s.height < 16 || !(s.far_plane > 0) || !(s.depth_log_c > 0)) return;
    double vp[16], roof[16];
    to_double(g_view.vp, vp), to_double(g_view.roof, roof);
    Frame f;
    V3 cam_g;
    bool underwater = false;
    double height = 0;
    if (!set_camera(f, vp, roof, cam_g) || !g_light.read(f, cam_g, underwater, height, GetTickCount64())) return;
    if (g_light_offset) g_light.graphics_offset(g_offset); // (no snow draw to take it from)
    if (underwater) return;
    f.width = s.width, f.height = s.height, f.color_texture = s.color_texture, f.depth_texture = s.depth_texture;
    f.far_plane = s.far_plane, f.depth_log_c = s.depth_log_c, f.depth_ray = g_extras.depth_ray();
    f.weather_depth = g_roof.map() && glIsTexture(g_roof.map()) ? g_roof.map() : 0;
    g_lit = f; // (the surfaces' light goes on with the day)
    static double last = 0;
    const double now = seconds(), dt = std::clamp(now - last, 0.0, 0.1);
    last = now;
    pick_lamps(f, g_lamps, cam_g, 1); // (they light what is thrown)
    draw_aurora(f);
    draw_air(f, cam_g - g_offset, dt, 0, g_set.look);
}

// No snow at all, falling or lying: the northern lights alone, on the few nights they come.
void draw_sky_only(const swml_render_scene& s)
{
    if (!g_view.valid || g_failed || !g_set.enabled || !g_set.aurora) return;
    FILETIME t;
    GetSystemTimeAsFileTime(&t);
    if (!g_set.aurora_test && aurora_at(double(uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime) * 1e-7 - 11644473600.0).there <= 0) return;
    if (!s.color_texture || !s.depth_texture || s.width < 64 || s.height < 64 || !(s.far_plane > 0) || !(s.depth_log_c > 0)) return;
    // (it snows, but not in this view: the workbench or the character screen, no sky of the world's)
    if (g_falling.load(std::memory_order_relaxed) > 0 && GetTickCount64() - g_last_capture_ms > 400) return;
    double vp[16];
    to_double(g_view.vp, vp);
    Frame f;
    V3 cam_g;
    bool underwater = false;
    double height = 0;
    if (!set_camera(f, vp, nullptr, cam_g) || !g_light.read(f, cam_g, underwater, height, GetTickCount64()) || underwater) return;
    f.width = s.width, f.height = s.height, f.color_texture = s.color_texture, f.depth_texture = s.depth_texture;
    f.far_plane = s.far_plane, f.depth_log_c = s.depth_log_c, f.depth_ray = g_extras.depth_ray();
    draw_aurora(f);
}

void on_scene_event(const swml_event* e, void* user)
{
    g_marks.mark(FrameMarks::scene);
    struct DoneMark {
        ~DoneMark() { g_marks.mark(FrameMarks::done); }
    } done_mark;
    if (!g_glass.empty()) {
        ++g_glass_seen.frames;
        const V3 eye = g_looked.eye;
        for (const MeshDraw& d : g_glass) {
            const double away = len(V3{double(d.world[12]), double(d.world[13]), double(d.world[14])} - g_offset - eye);
            if (std::isfinite(away)) g_glass_seen.nearest = std::min(g_glass_seen.nearest, away), g_glass_seen.farthest = std::max(g_glass_seen.farthest, away);
        }
    }
    g_main_glass.picture();
    const bool glass_gl = gl::ready();
    if (glass_gl) { // (the glass of the main view drawn just now: buffers are only good in their frame)
        if (g_ground.wants_glass() && !g_glass.empty()) {
            const SavedState saved;
            g_ground.glass(g_glass, g_offset);
        } else {
            g_ground.glass({}, g_offset);
        }
    }
    g_glass.clear();
    g_air_drawn = false, g_aurora_done = false;
    ++g_extras.frame; // (a new frame: the depth is copied again for what is drawn on the picture)
    on_scene(e, user);
    if (e->data && e->data_size >= sizeof(swml_render_scene)) {
        const auto& s = *static_cast<const swml_render_scene*>(e->data);
        g_scene_w = s.width, g_scene_h = s.height;
        const bool gl_ok = gl::ready();
        if (gl_ok) {
            g_extras.prepare(); // in the menu, so the first snow doesn't wait for the shaders
            g_ground.prepare();
            if (g_set.thrown) g_spray.init(), g_pile_view.init();
            if (g_set.aurora) g_aurora.init();
            if (!g_air_drawn) draw_settled_only(s);
            if (!g_aurora_done) draw_sky_only(s);
        }
    }
    g_view.valid = false;
    ++g_seen.frames;
    g_without_main = g_framed ? 0 : g_without_main + 1;
    g_framed = false;
    if (g_looked.valid) g_main = g_looked, g_looked.valid = false;
}

// With the drawing, so in the menu, while a world loads and in it alike: the version line is there throughout. (Looked at again
// and again: Network Fixes loads after this mod, and the settings change.)
void tell_missing(const swml_event*, void*)
{
    static const char* told = nullptr;
    const char* note = link::missing_note(g_shared, g_set.enabled && g_set.look.settled > 0 && g_set.look.tracks > 0,
                                          swml2::api() && (swml2::api()->capabilities() & link::kSwmlCarries), GetModuleHandleW(L"network_fixes.dll") != nullptr);
    if (note == told) return;
    told = note;
    status_line(note, SWML_STATUS_YELLOW);
    swlog(note ? "snow tracks: this SWML doesn't carry them and Network Fixes isn't running: other players' tracks aren't synced (said on the version line)"
               : "snow tracks: the note about Network Fixes is off the version line");
}

void reload_task(const swml_event*, void*)
{
    load_settings(false);
    season::refresh();
    if (!dedicated_server()) read_volume();
}

bool setup()
{
    mod_ported_to(kPortToBuild);
    g_extras.clock = &g_clock, g_ground.clock = &g_clock;
    load_settings(true);
    swml_handle timer = 0;
    swml2::task(SWML_LANE_GAME, &reload_task, nullptr, timer, 2000, 2000); // settings changes apply within 2 s
    if (!dedicated_server()) settings_follow([] { load_settings(false); }); // at once, also in the main menu, where the game's thread doesn't run
    if (!dedicated_server()) swml2::task(SWML_LANE_RENDER, &tell_missing, nullptr, timer, 2000, 2000);
    return true;
}

// A dedicated server draws nothing: it keeps everyone's tracks and passes them on.
bool install_server() { return link::start(true); }
HookRegistrar reg_server{{"snow tracks", /*needs_known_build=*/false, &install_server, HookSide::server}};
HookRegistrar reg_who{{"who plowed", /*needs_known_build=*/true, &credit::install_who}};
ModSetup reg_setup{&setup};
HookRegistrar reg_season{{"season", /*needs_known_build=*/true, &season::install}};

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
    if (swml2::on("swml.render.scene", &on_scene_event, nullptr, h) != SWML_OK) {
        g_failed = true;
        swlog("snow: couldn't subscribe to the scene render event");
        return false;
    }
    // What isn't a flake: each part only when its game functions are there.
    const bool surfaces = game_live(kSplashBindFn) &&
                          hook_game(kSplashBindFn, reinterpret_cast<void*>(&splash_detour), reinterpret_cast<void**>(&g_orig_splash));
    if (!surfaces) swlog("snow: the game's surface pass changed (game update?): no settled snow");
    const bool point = surfaces && game_live(kPointLampFn) &&
                       hook_game(kPointLampFn, reinterpret_cast<void*>(&point_lamp_detour), reinterpret_cast<void**>(&g_orig_point));
    const bool spot = surfaces && game_live(kSpotLampFn) &&
                      hook_game(kSpotLampFn, reinterpret_cast<void*>(&spot_lamp_detour), reinterpret_cast<void**>(&g_orig_spot));
    const bool ground = surfaces && game_live(kDepthPassFn) && game_live(kDepthMeshFn) &&
                        hook_game(kDepthMeshFn, reinterpret_cast<void*>(&depth_mesh_detour), reinterpret_cast<void**>(&g_orig_mesh)) &&
                        hook_game(kDepthPassFn, reinterpret_cast<void*>(&depth_pass_detour), reinterpret_cast<void**>(&g_orig_pass));
    if (ground && !(game_live(kGlassMeshFn) && hook_game(kGlassMeshFn, reinterpret_cast<void*>(&glass_mesh_detour), reinterpret_cast<void**>(&g_orig_glass))))
        swlog("snow: the game's glass changed (game update?): further than about 30 m, snow under glass roofs");
    if (ground) { // each on its own: without the feet the game's steps do, without the tick the workbench may show snow
        if (!game_live(kSkinMeshFn) || !hook_game(kSkinMeshFn, reinterpret_cast<void*>(&skin_mesh_detour), reinterpret_cast<void**>(&g_orig_skin)))
            swlog("snow: the game's characters changed (game update?): footprints by the game's step sounds");
        if (!hook_game(kWeatherTickFn, reinterpret_cast<void*>(&weather_tick_detour), reinterpret_cast<void**>(&g_orig_tick)))
            swlog("snow: the weather tick can't be watched");
    }
    if (ground) {
        void* const detours[6] = {reinterpret_cast<void*>(&surface_mesh_detour<0>), reinterpret_cast<void*>(&surface_mesh_detour<1>),
                                  reinterpret_cast<void*>(&surface_mesh_detour<2>), reinterpret_cast<void*>(&surface_mesh_detour<3>),
                                  reinterpret_cast<void*>(&surface_mesh_detour<4>), reinterpret_cast<void*>(&surface_mesh_detour<5>)};
        int marked = 0;
        for (int i = 0; i < 6; ++i)
            marked += game_live(kSurfaceMeshFns[i]) && hook_game(kSurfaceMeshFns[i], detours[i], reinterpret_cast<void**>(&g_orig_surface[i]));
        if (marked < 6) swlog("snow: %d of 6 ways the game draws vehicles are known (game update?): some may have snow on them from afar", marked);
    }
    if (const uintptr_t fn = ground ? game_live(kPuffsFn) : 0) g_puff_sources = puff_sources_at(reinterpret_cast<const uint8_t*>(fn), 0x400);
    if (ground && !(g_puff_sources && hook_game(kPuffsFn, reinterpret_cast<void*>(&puffs_detour), reinterpret_cast<void**>(&g_orig_puffs))))
        swlog("snow: the game's tyre smoke changed (game update?): slipping tyres smoke on snow too");
    if (surfaces && !ground) swlog("snow: the game's map of roofs changed (game update?): no settled snow, no tracks");
    if (ground && swml2::boolean(L"snow", L"melt", true)) install_melting(); // (melt: not in the menu; 0: nothing melts it)
    // (share_tracks: not in the menu; 0 keeps this game's tracks to itself in multiplayer)
    if (ground && swml2::boolean(L"snow", L"share_tracks", true)) g_shared = link::start(false);
    else if (ground) swlog("snow tracks: not shared (share_tracks=0 in the settings)");
    const bool steps = ground && game_live(kPlaySoundFn) &&
                       hook_game(kPlaySoundFn, reinterpret_cast<void*>(&play_sound_detour), reinterpret_cast<void**>(&g_orig_play));
    if (ground && !steps) swlog("snow: the game's sounds changed (game update?): no footprints, no steps in snow");
    if (steps) {
        read_volume();
        g_steps.start();
    }
    if (surfaces && !(point && spot)) swlog("snow: some of the game's lamps can't be read (game update?)");
    g_active = true;
    swlog("snow: ready");
    return true;
}
HookRegistrar reg{{"snow", /*needs_known_build=*/true, &install, HookSide::client}};

} // namespace
} // namespace xmas
