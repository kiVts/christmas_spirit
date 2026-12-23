// Christmas Spirit: everything around the flakes (see snow_extras.h).
#include "snow_extras.h"

#include "snow_depth_kind.h"

#include "snow_extra_shaders.h"
#include "snow_gl.h"
#include "snow_state.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>

namespace xmas {
using namespace gl;

namespace {
GLint u(GLuint p, const char* name) { return uniform_at(p, name); }

void bind(int unit, GLenum target, GLuint texture)
{
    glActiveTexture(TEXTURE0 + unit);
    glBindTexture(target, texture);
}

void set_view(GLuint p, const Frame& f, const float* world)
{
    glUniform3fv(u(p, "rays"), 3, f.rays);
    glUniform3fv(u(p, "row3"), 1, f.row3);
    set_distance(p, f);
    glUniform3fv(u(p, "world"), 1, world);
}

void set_light(GLuint p, const Frame& f, const Look& look)
{
    glUniform3fv(u(p, "light_ambient"), 1, f.ambient);
    glUniform3fv(u(p, "light_sun"), 1, f.sun);
    glUniform3fv(u(p, "light_moon"), 1, f.moon);
    glUniform3fv(u(p, "sky_horizon"), 1, f.sky_horizon);
    glUniform3fv(u(p, "sky_zenith"), 1, f.sky_zenith);
    glUniform1f(u(p, "fog_density"), f.fog_density);
    glUniform1f(u(p, "albedo"), 0.82f * std::clamp(look.brightness, 0.1f, 2.0f));
}

GLuint texture(int internal_format, int w, int h, GLenum format, GLenum type, const void* data, int filter, int wrap)
{
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(TEXTURE_2D, t);
    glTexImage2D(TEXTURE_2D, 0, internal_format, w, h, 0, format, type, data);
    glTexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, filter);
    glTexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, filter == int(NEAREST) ? int(NEAREST) : int(LINEAR));
    glTexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, wrap);
    glTexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, wrap);
    return t;
}
} // namespace

void pick_lamps(Frame& f, const std::vector<GameLamp>& lamps, V3 cam_g, float strength)
{
    f.lamp_count = 0;
    if (!(strength > 0)) return;
    struct Scored {
        double score;
        const GameLamp* lamp;
    };
    std::vector<Scored> found;
    for (const GameLamp& l : lamps) {
        const double bright = double(l.color[0]) + l.color[1] + l.color[2];
        const V3 to = V3{l.pos[0], l.pos[1], l.pos[2]} - cam_g;
        const double d = len(to);
        if (!std::isfinite(bright) || !std::isfinite(d) || !std::isfinite(l.range) || bright <= 0 || l.range <= 0.1f ||
            d > l.range + 160.0)
            continue;
        // brightness two metres from the lamp, weaker with its distance
        const double at2 = l.spot ? 20.0 * bright : 0.16 * bright * std::max(0.5 - 1.0 / l.range, 0.02);
        if (at2 < 1e-4) continue;
        found.push_back({at2 / (25.0 + d * d), &l});
    }
    const size_t n = std::min<size_t>(found.size(), kMaxLamps);
    std::partial_sort(found.begin(), found.begin() + n, found.end(), [](const Scored& a, const Scored& b) { return a.score > b.score; });
    for (size_t i = 0; i < n; ++i) {
        const GameLamp& l = *found[i].lamp;
        Lamp& o = f.lamps[f.lamp_count++];
        o.pos[0] = float(l.pos[0] - cam_g.x), o.pos[1] = float(l.pos[1] - cam_g.y), o.pos[2] = float(l.pos[2] - cam_g.z);
        o.pos[3] = l.range;
        for (int k = 0; k < 3; ++k) o.color[k] = std::max(l.color[k], 0.0f) * strength;
        o.color[3] = l.spot ? 1.0f : 0.0f;
        for (int c = 0; c < 3; ++c)
            for (int r = 0; r < 4; ++r) o.beam[c * 4 + r] = l.beam[c * 4 + r];
        for (int r = 0; r < 4; ++r)
            o.beam[12 + r] = float(el(l.beam, r, 0) * cam_g.x + el(l.beam, r, 1) * cam_g.y + el(l.beam, r, 2) * cam_g.z + el(l.beam, r, 3));
    }
}

void Extras::fail(bool& part, const char* why)
{
    if (part) return;
    part = true;
    char text[200];
    snprintf(text, sizeof text, "snow: %s", why);
    log_(text);
}

namespace {
uint32_t scramble(uint32_t x, uint32_t y, uint32_t s)
{
    uint32_t h = x * 374761393u + y * 668265263u + s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h = (h ^ (h >> 16)) * 2654435761u;
    return h ^ (h >> 15);
}

// Tiling noise: random lattices of finer and finer cells with smooth steps between, added up. n x n values, 0..1.
std::vector<float> tiling_noise(int n, int cells, int octaves, uint32_t seed)
{
    std::vector<float> sum(size_t(n) * n, 0.0f);
    float weight = 1, total = 0;
    for (int o = 0; o < octaves && cells <= n / 2; ++o, cells *= 2, weight *= 0.5f, total += weight * 2) {
        std::vector<float> lattice(size_t(cells) * cells), ease(static_cast<size_t>(n));
        for (int j = 0; j < cells; ++j)
            for (int i = 0; i < cells; ++i) lattice[size_t(j) * cells + i] = float(scramble(i, j, seed + o * 17) / 4294967295.0);
        const int step = n / cells;
        for (int i = 0; i < n; ++i) {
            const float t = (float(i % step) + 0.5f) / float(step);
            ease[i] = t * t * t * (t * (t * 6 - 15) + 10);
        }
        for (int j = 0; j < n; ++j) {
            const float* r0 = &lattice[size_t(j / step) * cells];
            const float* r1 = &lattice[size_t((j / step + 1) % cells) * cells];
            for (int i = 0; i < n; ++i) {
                const int x = i / step, x1 = (x + 1) % cells;
                const float a = r0[x] + (r0[x1] - r0[x]) * ease[i], b = r1[x] + (r1[x1] - r1[x]) * ease[i];
                sum[size_t(j) * n + i] += weight * (a + (b - a) * ease[j]);
            }
        }
    }
    for (float& v : sum) v = std::clamp((v / total - 0.5f) * 1.4f + 0.5f, 0.0f, 1.0f);
    return sum;
}

template <typename T>
std::vector<T> four_noises(int n, const int (&cells)[4], const int (&octaves)[4], uint32_t seed)
{
    std::vector<T> px(size_t(n) * n * 4);
    for (int c = 0; c < 4; ++c) {
        const std::vector<float> v = tiling_noise(n, cells[c], octaves[c], seed + c * 100);
        for (size_t i = 0; i < v.size(); ++i) px[i * 4 + c] = T(v[i] * float(T(~T(0))));
    }
    return px;
}
constexpr int kSurfaceTexture = 1024;
} // namespace

std::vector<float> lump_noise()
{
    const std::vector<uint8_t> px = four_noises<uint8_t>(256, {8, 8, 32, 64}, {4, 4, 3, 2}, 1);
    std::vector<float> out(64 * 64);
    for (int j = 0; j < 64; ++j)
        for (int i = 0; i < 64; ++i) {
            int sum = 0;
            for (int k = 0; k < 16; ++k) sum += px[(size_t(j * 4 + (k >> 2)) * 256 + size_t(i * 4 + (k & 3))) * 4 + 2];
            out[size_t(j) * 64 + size_t(i)] = float(sum) / (16 * 255.0f);
        }
    return out;
}

Extras::Extras(Log log) : log_(log)
{
    surface_px_ = std::async(std::launch::async, [] { return four_noises<uint16_t>(kSurfaceTexture, {8, 64, 16, 128}, {4, 3, 4, 3}, 1001); });
}

bool Extras::init()
{
    if (init_) return !broken_;
    init_ = true;
    GLint bound = 0;
    glGetIntegerv(TEXTURE_BINDING_2D, &bound);
    tilt_ = Renderer::link(kFullVertex, kTiltFragment, "snow relief", log_);
    glow_ = Renderer::link(kFullVertex, kGlowFragment, "lamp glow", log_);
    air_ = Renderer::link(kSkyVertex, (std::string(kAirPlain) + kAirFragment).c_str(), "snowy air", log_);
    veil_ = Renderer::link(kRayVertex, kVeilFragment, "snow veils", log_);
    blend_on_ = Renderer::link(kFullVertex, kBlendOnFragment, "settled snow over the surfaces", log_);
    glGenVertexArrays(1, &vao_);
    glGenFramebuffers(1, &fb_);
    noise_ = texture(RGBA8, 256, 256, RGBA, UNSIGNED_BYTE, four_noises<uint8_t>(256, {8, 8, 32, 64}, {4, 4, 3, 2}, 1).data(),
                     LINEAR_MIPMAP_LINEAR, REPEAT);
    glGenerateMipmap(TEXTURE_2D);
    surface_tex_ = texture(RGBA16, kSurfaceTexture, kSurfaceTexture, RGBA, UNSIGNED_SHORT, surface_px_.get().data(), LINEAR_MIPMAP_LINEAR, REPEAT);
    glGenerateMipmap(TEXTURE_2D);
    glBindTexture(TEXTURE_2D, bound);
    if (!tilt_ || !glow_ || !air_ || !veil_ || !blend_on_ || !vao_ || !fb_ || !noise_ || !surface_tex_) fail(broken_, "settled snow and the effects in the air couldn't start: off");
    return !broken_;
}

bool Extras::build_settle(int samples, bool onto)
{
    auto make = [&](unsigned& p, const char* head) {
        if (!p) p = Renderer::link(kRayVertex, (std::string(head) + kSettleFragment).c_str(), "settled snow", log_);
        return p != 0;
    };
    if (samples) return make(settle_first_, kSettleSample0) && make(settle_each_, kSettlePerSample);
    return onto ? make(settle_onto_, kSettleOnto) : make(settle_single_, kSettleSingle);
}

void Extras::size_surface(int w, int h, bool own)
{
    if (w != surface_w_ || h != surface_h_)
        for (GLuint* t : {&cover_tex_, &tilt_tex_, &snow_color_})
            if (*t) glDeleteTextures(1, t), *t = 0;
    // As small as they do: what they cost is mostly writing and reading them. (Four channels for the cover's two: cleared every
    // frame, and graphics cards clear this format at once, RG8 pixel by pixel.)
    if (!cover_tex_) cover_tex_ = texture(RGBA8, w, h, RGBA, UNSIGNED_BYTE, nullptr, NEAREST, CLAMP_TO_EDGE);
    if (own && !tilt_tex_) tilt_tex_ = texture(RGB10_A2, w, h, RGBA, UNSIGNED_BYTE, nullptr, NEAREST, CLAMP_TO_EDGE);
    if (own && !snow_color_) snow_color_ = texture(RGBA8, w, h, RGBA, UNSIGNED_BYTE, nullptr, NEAREST, CLAMP_TO_EDGE); // (as fine as the game's own colours)
    surface_w_ = w, surface_h_ = h;
}

void Extras::size_glow(int w, int h)
{
    if (glow_tex_ && w == glow_w_ && h == glow_h_) return;
    if (glow_tex_) glDeleteTextures(1, &glow_tex_);
    glow_tex_ = texture(RGBA16F, w, h, RGBA, FLOAT_TYPE, nullptr, NEAREST, CLAMP_TO_EDGE);
    glow_w_ = w, glow_h_ = h;
}

void Extras::size_veil(int w, int h)
{
    if (veil_tex_ && w == veil_w_ && h == veil_h_) return;
    if (veil_tex_) glDeleteTextures(1, &veil_tex_);
    veil_tex_ = texture(RGBA16F, w, h, RGBA, FLOAT_TYPE, nullptr, LINEAR, CLAMP_TO_EDGE);
    veil_w_ = w, veil_h_ = h;
}

void Extras::prepare()
{
    if (init_) return;
    // (the surface pattern is worked out in the background: not waited for here)
    if (surface_px_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    if (init()) build_settle(0, false), glTextureBarrier && build_settle(0, true); // (camera screens go the first way)
}

void Extras::read_depth_kind()
{
    GLint program = 0;
    glGetIntegerv(CURRENT_PROGRAM, &program);
    if (program <= 0 || (GLuint(program) == depth_program_ && ++depth_checks_ < 1800)) return;
    if (glGetFragDataLocation(GLuint(program), "gnormal_light_factor_out") < 0) return; // (no surface: says nothing)
    depth_program_ = GLuint(program), depth_checks_ = 0;
    GLuint shaders[8] = {};
    GLsizei count = 0;
    glGetAttachedShaders(GLuint(program), 8, &count, shaders);
    bool ray = false;
    for (int i = 0; i < count && i < 8; ++i) {
        GLint type = 0, length = 0;
        glGetShaderiv(shaders[i], SHADER_TYPE, &type);
        glGetShaderiv(shaders[i], SHADER_SOURCE_LENGTH, &length);
        if (GLenum(type) != FRAGMENT_SHADER || length <= 1 || length > (4 << 20)) continue;
        std::string text(size_t(length), '\0');
        GLsizei got = 0;
        glGetShaderSource(shaders[i], length, &got, text.data());
        text.resize(size_t(std::clamp(got, 0, length)));
        ray = ray || stores_distance(text);
    }
    if (ray != depth_ray_) log_(ray ? "snow: a shader mod is on whose depth is a distance (Opal and its kind): read that way" : "snow: the depth is the game's own again");
    depth_ray_ = ray;
}

bool Extras::surfaces(Surfaces& s)
{
    if (settle_off_ || broken_) return false;
    GLint program = 0, framebuffer = 0, viewport[4] = {};
    glGetIntegerv(CURRENT_PROGRAM, &program);
    glGetIntegerv(DRAW_FRAMEBUFFER_BINDING, &framebuffer);
    if (program <= 0 || framebuffer <= 0) return false;
    auto attached = [](GLenum attachment) -> GLuint {
        GLint type = 0, name = 0;
        glGetFramebufferAttachmentParameteriv(DRAW_FRAMEBUFFER, attachment, ATTACHMENT_OBJECT_TYPE, &type);
        if (GLenum(type) != TEXTURE) return 0;
        glGetFramebufferAttachmentParameteriv(DRAW_FRAMEBUFFER, attachment, ATTACHMENT_OBJECT_NAME, &name);
        return GLuint(name);
    };
    GLint most = 8;
    glGetIntegerv(MAX_DRAW_BUFFERS, &most);
    s.draw_count = std::clamp(int(most), 1, 8);
    for (int i = 0; i < s.draw_count; ++i) {
        GLint buffer = 0;
        glGetIntegerv(DRAW_BUFFER0 + i, &buffer);
        s.draw_buffers[i] = GLuint(buffer);
    }
    auto output = [&](const char* name, unsigned* attachment = nullptr) -> GLuint {
        const GLint at = glGetFragDataLocation(GLuint(program), name);
        if (at < 0 || at >= s.draw_count) return 0;
        const GLenum buffer = s.draw_buffers[at];
        if (buffer < COLOR_ATTACHMENT0 || buffer > COLOR_ATTACHMENT0 + 7) return 0;
        if (attachment) *attachment = buffer;
        return attached(buffer);
    };
    s.framebuffer = GLuint(framebuffer);
    s.color = output("gcolor_out", &s.color_attachment);
    s.normal = output("gnormal_light_factor_out", &s.normal_attachment);
    s.velocity = output("gvelocity_out");
    s.normal_at = glGetFragDataLocation(GLuint(program), "gnormal_light_factor_out");
    s.depth = attached(DEPTH_ATTACHMENT);
    glGetIntegerv(SAMPLES, &s.samples);
    glGetIntegerv(VIEWPORT, viewport);
    s.width = viewport[2], s.height = viewport[3];
    if (s.color && s.normal && s.depth && s.color != s.normal && s.width >= 16 && s.height >= 16 && !viewport[0] && !viewport[1]) return true;
    if (!logged_surfaces_) {
        logged_surfaces_ = true;
        log_("snow: the game's surfaces can't be read here: no settled snow");
    }
    return false;
}

// Straight onto the game's surfaces, on the game's own framebuffer: nothing is written to be read again, which is most of what
// the snow costs on a big screen. Every pixel is drawn once and reads only itself, so it may read what it is drawn to. The cover
// is there only for this one draw. False: it can't be done here.
bool Extras::settle_onto(const Surfaces& s, const std::function<void(unsigned)>& paint)
{
    glBindFramebuffer(DRAW_FRAMEBUFFER, s.framebuffer);
    GLenum spare = 0;
    for (int i = 7; i >= 0 && !spare; --i) {
        GLint type = 0;
        glGetFramebufferAttachmentParameteriv(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0 + i, ATTACHMENT_OBJECT_TYPE, &type);
        if (type == 0) spare = COLOR_ATTACHMENT0 + i;
    }
    bool ok = spare != 0;
    if (ok) {
        glFramebufferTexture2D(DRAW_FRAMEBUFFER, spare, TEXTURE_2D, cover_tex_, 0);
        const GLenum buffers[3] = {GLenum(s.color_attachment), GLenum(s.normal_attachment), spare};
        glDrawBuffers(3, buffers);
        ok = glCheckFramebufferStatus(DRAW_FRAMEBUFFER) == FRAMEBUFFER_COMPLETE;
        if (ok) {
            const GLfloat none[4] = {0, 0, 0, 0};
            glClearBufferfv(COLOR, 2, none);
            glEnable(BLEND);
            glBlendFuncSeparate(ONE, ONE_MINUS_SRC_ALPHA, ZERO, ONE);
            glTextureBarrier();
            paint(settle_onto_);
            glTextureBarrier();
        }
        glFramebufferTexture2D(DRAW_FRAMEBUFFER, spare, TEXTURE_2D, 0, 0);
        glDrawBuffers(s.draw_count, s.draw_buffers); // (the game's own, as they were)
    }
    glBindFramebuffer(DRAW_FRAMEBUFFER, fb_);
    return ok;
}

void Extras::settle(const Surfaces& s, const SettleFrame& f)
{
    if (settle_off_ || f.settled <= 0.004f || !f.map.ground || !init()) return;
    bool onto = f.main_view && !s.samples && onto_game && !onto_off_ && glTextureBarrier && s.framebuffer && s.color_attachment && s.normal_attachment;
    if (onto && !build_settle(0, true)) onto = false, onto_off_ = true;
    if (!onto && !build_settle(s.samples, false)) return fail(settle_off_, "settled snow off");
    const GLenum target = s.samples ? TEXTURE_2D_MULTISAMPLE : TEXTURE_2D;

    glBindVertexArray(vao_);
    glBindFramebuffer(DRAW_FRAMEBUFFER, fb_);
    glViewport(0, 0, s.width, s.height);
    glDisable(DEPTH_TEST);
    glDisable(CULL_FACE);
    glDisable(SCISSOR_TEST);
    glDisable(STENCIL_TEST);
    glDepthMask(0);
    glColorMask(1, 1, 1, 1);
    glBlendEquationSeparate(FUNC_ADD, FUNC_ADD);

    auto target_is = [&](GLuint color, GLenum color_target, bool surface) { // surface: the tilt and the cover too
        glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, color_target, color, 0);
        glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT1, TEXTURE_2D, surface ? tilt_tex_ : 0, 0);
        glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0 + 2, TEXTURE_2D, surface ? cover_tex_ : 0, 0);
        const GLenum buffers[3] = {color ? COLOR_ATTACHMENT0 : NONE, surface ? COLOR_ATTACHMENT1 : NONE, surface ? COLOR_ATTACHMENT0 + 2 : NONE};
        glDrawBuffers(surface ? 3 : 1, buffers);
        return glCheckFramebufferStatus(DRAW_FRAMEBUFFER) == FRAMEBUFFER_COMPLETE;
    };
    const Frame& v = f.view;
    const float sun = (v.sun[0] + v.sun[1] + v.sun[2]) * std::max(v.to_sun[1], 0.0f), soft = v.ambient[0] + v.ambient[1] + v.ambient[2];
    // under: the game's colour, or how dark the ground is (see kSettlePerSample); 0: it can't be read here.
    auto paint = [&](GLuint p, GLenum under_target, GLuint under) {
        glUseProgram(p);
        bind(11, under_target, under);
        glUniform1i(u(p, "surface_under"), 11);
        glUniform1f(u(p, "thin"), std::clamp(f.thin, 0.0f, 0.9f));
        glUniform1f(u(p, "see_through"), under ? std::clamp(f.see, 0.0f, 1.0f) : 0.0f);
        set_view(p, v, f.world);
        set_map(p, f.map, 3, 8);
        set_depth(p, f.map, noise_, 6);
        glUniform1i(u(p, "noise_tex"), 6);
        bind(7, TEXTURE_2D, f.map.lay);
        glUniform1i(u(p, "map_lay"), 7);
        set_wide_tracks(p, f.map, 9);
        set_water(p, f.map, 10);
        set_distant_tracks(p, f.map, 12);
        glUniform1i(u(p, "surface_depth"), 0);
        glUniform1i(u(p, "surface_normal"), 1);
        glUniform1i(u(p, "surface_tex"), 2);
        const int people = int(std::min(f.people.size(), SettleFrame::kPeople));
        glUniform1i(u(p, "people"), people);
        if (people) {
            float around[SettleFrame::kPeople * 4], skin[SettleFrame::kPeople * SettleFrame::kPlaces * 4];
            for (int i = 0; i < people; ++i) {
                std::copy_n(f.people[size_t(i)].around, 4, around + i * 4);
                std::copy_n(&f.people[size_t(i)].at[0][0], SettleFrame::kPlaces * 4, skin + i * SettleFrame::kPlaces * 4);
            }
            glUniform4fv(u(p, "person"), people, around);
            glUniform4fv(u(p, "skin"), people * SettleFrame::kPlaces, skin);
        }
        glUniform1f(u(p, "settled"), std::clamp(f.settled, 0.0f, 1.0f));
        glUniform1f(u(p, "depth_look"), std::clamp(f.depth, 0.0f, 1.0f));
        glUniform3fv(u(p, "to_sun"), 1, v.to_sun);
        glUniform1f(u(p, "sun_share"), sun / std::max(sun + soft, 1e-4f));
        glUniform1f(u(p, "fine_pixel"), 2.0f / (std::max(v.proj_scale[1], 0.01f) * float(s.height)));
        glDrawArrays(TRIANGLES, 0, 3);
        bind(11, under_target, 0);
    };

    if (f.main_view) {
        glActiveTexture(TEXTURE0);
        size_surface(s.width, s.height, !onto);
    }
    bind(0, target, s.depth);
    bind(1, target, s.normal);
    bind(2, TEXTURE_2D, surface_tex_);

    if (onto) {
        const SnowClock::Span timed(clock_or_off(clock), SnowClock::settle);
        onto = settle_onto(s, [&](unsigned p) { paint(p, TEXTURE_2D, s.color); });
        if (onto) {
            if (!std::exchange(onto_logged_, true)) log_("snow: the settled snow goes straight onto the game's surfaces");
            surface_ms_ = GetTickCount64();
            return;
        }
        onto_off_ = true;
        log_("snow: the settled snow can't go straight onto the game's surfaces here: drawn by way of its own");
        if (!build_settle(0, false)) return fail(settle_off_, "settled snow off");
        glActiveTexture(TEXTURE0);
        size_surface(s.width, s.height, true);
        bind(0, target, s.depth);
        bind(1, target, s.normal);
        bind(2, TEXTURE_2D, surface_tex_);
    }
    const bool surface = f.main_view && tilt_tex_ && cover_tex_;
    glEnable(BLEND);
    glBlendFuncSeparate(ONE, ONE_MINUS_SRC_ALPHA, ZERO, ONE);
    glDisablei(BLEND, 1), glDisablei(BLEND, 2);  // the surface is written, not blended
    bool ok = true;
    {
    const SnowClock::Span timed(clock_or_off(clock), SnowClock::settle);
    // The shaders discard every pixel that gets no snow: the surface (draw buffer 1) starts out empty.
    const GLfloat empty[4] = {0, 0, 0, 0};
    if (!s.samples && surface && snow_color_ && s.framebuffer && s.color_attachment) {
        // Into the mod's own textures, then over the game's colour on the game's own framebuffer: attached to the mod's
        // framebuffer, the game's colour made the game's later passes slower (late frames 6 % against 0.4 % without this).
        ok = target_is(snow_color_, TEXTURE_2D, surface);
        if (ok) {
            for (int i = 0; i < 3; ++i) glClearBufferfv(COLOR, i, empty);
            glDisablei(BLEND, 0);
            paint(settle_single_, TEXTURE_2D, s.color);
            glBindFramebuffer(DRAW_FRAMEBUFFER, s.framebuffer);
            const GLenum only = s.color_attachment;
            glDrawBuffers(1, &only);
            glUseProgram(blend_on_);
            glEnable(BLEND);
            glBlendFuncSeparate(ONE, ONE_MINUS_SRC_ALPHA, ZERO, ONE);
            bind(3, TEXTURE_2D, snow_color_);
            glUniform1i(u(blend_on_, "snow"), 3);
            glDrawArrays(TRIANGLES, 0, 3);
            bind(3, TEXTURE_2D, 0);
            glDrawBuffers(s.draw_count, s.draw_buffers); // (the game's own, as they were)
            glBindFramebuffer(DRAW_FRAMEBUFFER, fb_);
        }
    } else if (!s.samples) {
        ok = target_is(s.color, TEXTURE_2D, surface);
        for (int i = 1; i < 3 && ok && surface; ++i) glClearBufferfv(COLOR, i, empty);
        if (ok) paint(settle_single_, TEXTURE_2D, 0);
    } else {
        if (surface) {
            ok = target_is(snow_color_, TEXTURE_2D, surface);
            if (ok) {
                for (int i = 0; i < 3; ++i) glClearBufferfv(COLOR, i, empty);
                glDisablei(BLEND, 0);
                paint(settle_first_, TEXTURE_2D_MULTISAMPLE, s.color);
                glEnablei(BLEND, 0);
            }
        }
        ok = ok && target_is(s.color, TEXTURE_2D_MULTISAMPLE, 0);
        if (ok) paint(settle_each_, TEXTURE_2D, surface ? snow_color_ : 0);
    }
    }
    if (ok && surface && s.framebuffer && s.normal_attachment) {
        const SnowClock::Span timed(clock_or_off(clock), SnowClock::tilt);
        // The tilt goes onto the normals. They are the target now, so they leave the texture units first. Drawn on the game's
        // own framebuffer, its normals the only draw buffer: attached to another framebuffer, the game's normals made its
        // later passes slower (late frames 12 % against 2 % without this step, though it took 0.1 ms itself).
        bind(1, target, 0);
        glBindFramebuffer(DRAW_FRAMEBUFFER, s.framebuffer);
        const GLenum only = s.normal_attachment;
        glDrawBuffers(1, &only);
        glUseProgram(tilt_);
        glEnable(BLEND);
        glBlendFuncSeparate(ONE, ONE, ZERO, ONE);
        bind(0, TEXTURE_2D, tilt_tex_);
        glUniform1i(u(tilt_, "tilt"), 0);
        glDrawArrays(TRIANGLES, 0, 3);
        glDrawBuffers(s.draw_count, s.draw_buffers); // (the game's own, as they were)
        glBindFramebuffer(DRAW_FRAMEBUFFER, fb_);
        surface_ms_ = GetTickCount64();
    }
    glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, 0, 0);
    glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT1, TEXTURE_2D, 0, 0);
    glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0 + 2, TEXTURE_2D, 0, 0);
    if (!ok) fail(settle_off_, "the game's surfaces can't be drawn to: no settled snow");
}

// Which of the game's framebuffers draws into the picture: looked for once a picture (and again if it changes). One that
// has the depth as well is left: the air reads the depth.
void Extras::find_game_target(unsigned color, unsigned depth)
{
    game_fb_ = game_attachment_ = 0, game_for_ = color, game_has_depth_ = false;
    GLint was = 0;
    glGetIntegerv(DRAW_FRAMEBUFFER_BINDING, &was);
    int with_depth = 0;
    GLuint depth_fb = 0, depth_attachment = 0;
    for (GLuint id = 1; id < 1024 && !game_fb_; ++id) {
        if (id == fb_ || !glIsFramebuffer(id)) continue;
        glBindFramebuffer(DRAW_FRAMEBUFFER, id);
        auto name_at = [](GLenum attachment) -> GLuint {
            GLint type = 0, name = 0;
            glGetFramebufferAttachmentParameteriv(DRAW_FRAMEBUFFER, attachment, ATTACHMENT_OBJECT_TYPE, &type);
            if (GLenum(type) != TEXTURE) return 0;
            glGetFramebufferAttachmentParameteriv(DRAW_FRAMEBUFFER, attachment, ATTACHMENT_OBJECT_NAME, &name);
            return GLuint(name);
        };
        for (int k = 0; k < 8; ++k) {
            if (name_at(COLOR_ATTACHMENT0 + k) != color) continue;
            if (name_at(DEPTH_ATTACHMENT) == depth) {
                if (!depth_fb) depth_fb = id, depth_attachment = COLOR_ATTACHMENT0 + k;
                ++with_depth;
                break;
            }
            game_fb_ = id, game_attachment_ = COLOR_ATTACHMENT0 + k;
            break;
        }
    }
    glBindFramebuffer(DRAW_FRAMEBUFFER, GLuint(was));
    if (!game_fb_ && depth_fb && (glCopyImageSubData || glTextureBarrier)) // (its depth is read from a copy then, or in place)
        game_fb_ = depth_fb, game_attachment_ = depth_attachment, game_has_depth_ = true;
    if (!game_logged_) {
        game_logged_ = true;
        char text[200];
        if (game_fb_) snprintf(text, sizeof text, "snow: the air is drawn on the game's framebuffer %u (the picture at colour %u%s)", game_fb_,
                               game_attachment_ - COLOR_ATTACHMENT0, game_has_depth_ ? onto_game && !onto_off_ && glTextureBarrier ? ", its depth read in place" : ", its depth read from a copy" : "");
        else snprintf(text, sizeof text, "snow: no framebuffer of the game has the picture without its depth (%d with it): the air on the mod's own", with_depth);
        log_(text);
    }
}

// The depth, copied into a texture of its own kind (and size): the air reads it while the game's framebuffer, which has the
// depth attached, is drawn to. Made anew when the picture has another size: a window that was resized gets new textures, often
// under the old names, and a copy of the old size left the rest of the picture without snow.
bool Extras::copy_depth(unsigned depth, uint32_t width, uint32_t height)
{
    if (!glCopyImageSubData || !depth) return false;
    if (depth_copy_of_ != depth || depth_copy_for_[0] != width || depth_copy_for_[1] != height) {
        GLint bound = 0, format = 0, w = 0, h = 0;
        glActiveTexture(TEXTURE0 + 9);
        glGetIntegerv(TEXTURE_BINDING_2D, &bound);
        glBindTexture(TEXTURE_2D, depth);
        glGetTexLevelParameteriv(TEXTURE_2D, 0, TEXTURE_INTERNAL_FORMAT, &format);
        glGetTexLevelParameteriv(TEXTURE_2D, 0, TEXTURE_WIDTH, &w);
        glGetTexLevelParameteriv(TEXTURE_2D, 0, TEXTURE_HEIGHT, &h);
        GLenum pixels = DEPTH_COMPONENT, type = UNSIGNED_INT;
        if (GLenum(format) == DEPTH_COMPONENT32F) type = FLOAT_TYPE;
        else if (GLenum(format) == DEPTH24_STENCIL8) pixels = DEPTH_STENCIL, type = UNSIGNED_INT_24_8;
        else if (GLenum(format) == DEPTH32F_STENCIL8) pixels = DEPTH_STENCIL, type = FLOAT_32_UNSIGNED_INT_24_8_REV;
        if (depth_copy_) glDeleteTextures(1, &depth_copy_);
        depth_copy_ = w > 0 && h > 0 ? texture(format, w, h, pixels, type, nullptr, NEAREST, CLAMP_TO_EDGE) : 0;
        glBindTexture(TEXTURE_2D, GLuint(bound));
        glActiveTexture(TEXTURE0);
        depth_copy_of_ = depth, depth_copy_for_[0] = width, depth_copy_for_[1] = height, depth_copy_w_ = w, depth_copy_h_ = h;
    }
    if (!depth_copy_) return false;
    glCopyImageSubData(depth, TEXTURE_2D, 0, 0, 0, 0, depth_copy_, TEXTURE_2D, 0, 0, 0, 0, depth_copy_w_, depth_copy_h_, 1);
    return true;
}

bool Extras::game_target(const Frame& f, GameTarget& out)
{
    if (!init() || !f.color_texture || !f.depth_texture) return false;
    if (game_for_ != f.color_texture) find_game_target(f.color_texture, f.depth_texture);
    if (!game_fb_) return false;
    GLint was = 0;
    glGetIntegerv(DRAW_FRAMEBUFFER_BINDING, &was);
    glBindFramebuffer(DRAW_FRAMEBUFFER, game_fb_);
    GLint type = 0, name = 0;
    glGetFramebufferAttachmentParameteriv(DRAW_FRAMEBUFFER, game_attachment_, ATTACHMENT_OBJECT_TYPE, &type);
    glGetFramebufferAttachmentParameteriv(DRAW_FRAMEBUFFER, game_attachment_, ATTACHMENT_OBJECT_NAME, &name);
    bool ok = GLenum(type) == TEXTURE && GLuint(name) == f.color_texture;
    if (!ok) game_for_ = 0; // (changed: looked for again next frame)
    // Nothing writes the depth while the air and the flakes are drawn (no depth test, no depth mask): with texture barriers it
    // may be read where it is, as settle_onto() reads the surfaces. Else from a copy.
    const bool in_place = game_has_depth_ && onto_game && !onto_off_ && glTextureBarrier;
    if (ok && in_place) glTextureBarrier();
    else if (ok && game_has_depth_ && copied_frame_ != frame) {
        ok = copy_depth(f.depth_texture, f.width, f.height);
        if (ok) copied_frame_ = frame;
    }
    if (ok) {
        GLint most = 8;
        glGetIntegerv(MAX_DRAW_BUFFERS, &most);
        out.draw_count = std::clamp(int(most), 1, 8);
        for (int i = 0; i < out.draw_count; ++i) glGetIntegerv(DRAW_BUFFER0 + i, &out.buffers[i]);
        out.framebuffer = game_fb_, out.attachment = game_attachment_, out.depth = game_has_depth_ && !in_place ? depth_copy_ : f.depth_texture;
    }
    glBindFramebuffer(DRAW_FRAMEBUFFER, GLuint(was));
    return ok;
}

bool Extras::air(const Frame& f, const AirFrame& a, const Look& look)
{
    if (air_off_ || !f.color_texture || !f.depth_texture || f.width < 16 || f.height < 16 || !init()) return false;
    const float snowfall = std::clamp(a.snowfall, 0.0f, 1.0f);
    const float veils = 0.16f * std::pow(snowfall, 1.2f) * look.veils * (0.6f + 0.4f * std::min(a.wind_speed / 8.0f, 1.5f));
    const float gale = std::clamp((a.wind_speed - 6.0f) / 10.0f, 0.0f, 1.2f);
    const bool surface = cover_tex_ && GetTickCount64() - surface_ms_ < 250 && uint32_t(surface_w_) == f.width && uint32_t(surface_h_) == f.height;
    const float drifting = surface ? 0.45f * gale * look.drifting * (0.35f + 0.65f * std::min(snowfall * 2.0f, 1.0f)) : 0.0f;
    const bool glow = look.halos > 0 && f.lamp_count > 0 && snowfall > 0.01f;
    const bool glitter = surface && look.glitter > 0;
    if (veils <= 0 && drifting <= 0 && !glow && !glitter) return false;

    const bool all = glow || drifting > 0;
    if (all && !air_all_) air_all_ = Renderer::link(kSkyVertex, (std::string(kAirAll) + kAirFragment).c_str(), "snowy air with halos", log_);
    if (all && !air_all_) return fail(air_off_, "the effects in the air couldn't start: off"), false;
    glBindVertexArray(vao_);
    glBindFramebuffer(DRAW_FRAMEBUFFER, fb_);
    const GLenum buffers[1] = {COLOR_ATTACHMENT0};
    glDrawBuffers(1, buffers);
    glDisable(DEPTH_TEST);
    glDisable(CULL_FACE);
    glDisable(SCISSOR_TEST);
    glDisable(STENCIL_TEST);
    glDisable(FRAMEBUFFER_SRGB);
    glDepthMask(0);
    glColorMask(1, 1, 1, 1);
    bind(0, TEXTURE_2D, f.depth_texture);

    auto target = [&](GLuint t) {
        glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, t, 0);
        return glCheckFramebufferStatus(DRAW_FRAMEBUFFER) == FRAMEBUFFER_COMPLETE;
    };
    bool ok = true;
    if (glow) {
        glActiveTexture(TEXTURE0 + 2);
        size_glow(int(f.width + 3) / 4, int(f.height + 3) / 4);
        ok = target(glow_tex_);
        if (ok) {
            const GLuint p = glow_;
            glUseProgram(p);
            set_light(p, f, look);
            set_view(p, f, a.world);
            set_map(p, a.map, 4, 7);
            bind(1, TEXTURE_2D, noise_);
            glUniform1i(u(p, "noise_tex"), 1);
            glUniform1i(u(p, "weather_depth"), 1);
            set_lamps(p, f);
            glUniform1i(u(p, "scene_depth"), 0);
            glUniform1f(u(p, "thickness"), 0.0026f * std::pow(snowfall, 0.8f) * look.halos);
            glViewport(0, 0, glow_w_, glow_h_);
            glDisable(BLEND);
            glDrawArrays(TRIANGLES, 0, 3);
        }
    }
    if (ok && veils > 0) {
        glActiveTexture(TEXTURE0 + 8);
        size_veil(int(f.width + 7) / 8, int(f.height + 7) / 8);
        bind(8, TEXTURE_2D, 0); // (not bound while it is the target)
        ok = target(veil_tex_);
        if (ok) {
            const GLuint p = veil_;
            glUseProgram(p);
            set_view(p, f, a.world);
            set_map(p, a.map, 4, 7);
            bind(1, TEXTURE_2D, noise_);
            glUniform1i(u(p, "noise_tex"), 1);
            glUniform1i(u(p, "weather_depth"), 1); // (not read here)
            glUniform1f(u(p, "veils"), veils);
            glUniform2fv(u(p, "veil_drift"), 1, a.veil_drift);
            glUniform2fv(u(p, "wind_dir"), 1, a.wind);
            glViewport(0, 0, veil_w_, veil_h_);
            glDisable(BLEND);
            glDrawArrays(TRIANGLES, 0, 3);
        }
    }
    // On the game's own framebuffer if it has one with the picture (attached to the mod's, the game's picture made the game's
    // later passes slower: late frames 10 % against 1 % without the air, though it took 0.3 ms itself).
    GameTarget gt;
    const bool on_game = ok && game_target(f, gt);
    if (on_game) {
        glBindFramebuffer(DRAW_FRAMEBUFFER, gt.framebuffer);
        bind(0, TEXTURE_2D, gt.depth); // (the air's scene_depth: a copy when the game's framebuffer has the depth)
        const GLenum only = gt.attachment;
        glDrawBuffers(1, &only);
    }
    ok = ok && (on_game || target(f.color_texture));
    bool haze = false;
    if (ok) {
        const GLuint p = all ? air_all_ : air_;
        glUseProgram(p);
        bind(2, TEXTURE_2D, glow ? glow_tex_ : 0);
        bind(3, TEXTURE_2D, surface ? cover_tex_ : 0);
        bind(1, TEXTURE_2D, noise_);
        set_light(p, f, look);
        set_view(p, f, a.world);
        set_map(p, a.map, 4, 7);
        haze = set_haze(p, f, look);
        bind(6, TEXTURE_2D, f.weather_depth); // (the tracks' unit: they aren't read here, and SWML puts only the first eight back)
        glUniform1i(u(p, "weather_depth"), 6);
        set_lamps(p, f);
        glUniform1i(u(p, "scene_depth"), 0);
        glUniform1i(u(p, "glow"), 2);
        glUniform1i(u(p, "surface"), 3);
        glUniform1i(u(p, "noise_tex"), 1);
        glUniform1i(u(p, "use_glow"), glow);
        glUniform1i(u(p, "use_surface"), surface);
        bind(8, TEXTURE_2D, veils > 0 ? veil_tex_ : 0);
        glUniform1i(u(p, "veil_tex"), 8);
        glUniform1f(u(p, "veils"), veils);
        glUniform2fv(u(p, "veil_drift"), 1, a.veil_drift);
        glUniform1f(u(p, "drifting"), drifting);
        glUniform2fv(u(p, "wind_dir"), 1, a.wind);
        glUniform2fv(u(p, "stream_phase"), 2, &a.stream_phase[0][0]);
        glUniform1f(u(p, "glitter"), glitter ? look.glitter : 0.0f);
        glUniform1f(u(p, "fine_pixel"), 2.0f / (std::max(f.proj_scale[1], 0.01f) * float(f.height)));
        glViewport(0, 0, GLsizei(f.width), GLsizei(f.height));
        glEnable(BLEND);
        glBlendEquationSeparate(FUNC_ADD, FUNC_ADD);
        glBlendFuncSeparate(ONE, ONE_MINUS_SRC_ALPHA, ZERO, ONE);
        glDrawArrays(TRIANGLES, 0, 3);
    }
    if (on_game) {
        GLenum restore[8];
        for (int i = 0; i < gt.draw_count; ++i) restore[i] = GLenum(gt.buffers[i]);
        glDrawBuffers(gt.draw_count, restore); // (the game's own, as they were)
        glBindFramebuffer(DRAW_FRAMEBUFFER, fb_);
    }
    glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, 0, 0);
    for (int i = 8; i >= 1; --i) bind(i, TEXTURE_2D, 0);
    glActiveTexture(TEXTURE0);
    glBindVertexArray(0);
    glUseProgram(0);
    if (!ok) fail(air_off_, "the effects in the air can't be drawn: off");
    return haze;
}

} // namespace xmas
