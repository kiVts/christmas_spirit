// Christmas Spirit: the snow renderer (see snow_shaders.h for what the passes draw).
#include "snow_render.h"

#include "snow_gl.h"
#include "snow_shaders.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace xmas {
using namespace gl;

namespace {
constexpr int kFlakesADraw = 16384; // four corners each: as many as 16-bit indices reach
GLint u(GLuint p, const char* name) { return glGetUniformLocation(p, name); }

void set_light(GLuint p, const Frame& f, const Look& look)
{
    glUniform3fv(u(p, "light_ambient"), 1, f.ambient);
    glUniform3fv(u(p, "light_sun"), 1, f.sun);
    glUniform3fv(u(p, "light_moon"), 1, f.moon);
    glUniform3fv(u(p, "to_sun"), 1, f.to_sun);
    glUniform3fv(u(p, "sky_horizon"), 1, f.sky_horizon);
    glUniform3fv(u(p, "sky_zenith"), 1, f.sky_zenith);
    glUniform1f(u(p, "fog_density"), f.fog_density);
    glUniform1f(u(p, "albedo"), 0.82f * std::clamp(look.brightness, 0.1f, 2.0f));
}
} // namespace

void set_distance(unsigned p, const Frame& f)
{
    glUniform2f(u(p, "log_depth"), f.far_plane * f.depth_log_c + 1.0f, f.depth_log_c);
    glUniform1i(u(p, "depth_ray"), f.depth_ray ? 1 : 0);
    // clip (-1, -1, -1): the corner those shaders take for the camera
    float from[4];
    for (int r = 0; r < 4; ++r) from[r] = f.inv_a[12 + r] - f.inv_a[r] - f.inv_a[4 + r] - f.inv_a[8 + r];
    const float w = std::fabs(from[3]) > 1e-12f ? 1.0f / from[3] : 0.0f;
    glUniform3f(u(p, "depth_from"), from[0] * w, from[1] * w, from[2] * w);
}

bool set_haze(unsigned p, const Frame& f, const Look& look)
{
    const float strength = std::clamp(look.haze, 0.0f, 3.0f), k = 0.0045f * std::pow(std::clamp(f.amount, 0.0f, 1.0f), 1.3f) * strength;
    glUniform1f(u(p, "haze_k"), k);
    glUniform1f(u(p, "haze_max"), std::min(0.6f, 0.35f * strength));
    glUniform1i(u(p, "use_weather"), f.weather_depth ? 1 : 0);
    glUniform4fv(u(p, "w0"), 1, f.w0);
    glUniformMatrix4fv(u(p, "wm3"), 1, 0, f.wm3);
    return k > 0;
}

void set_lamps(unsigned p, const Frame& f)
{
    const int n = std::clamp(f.lamp_count, 0, kMaxLamps);
    glUniform1i(u(p, "lamp_count"), n);
    if (n <= 0) return;
    float pos[kMaxLamps * 4], color[kMaxLamps * 4], beam[kMaxLamps * 16];
    for (int i = 0; i < n; ++i) {
        std::copy_n(f.lamps[i].pos, 4, pos + i * 4);
        std::copy_n(f.lamps[i].color, 4, color + i * 4);
        std::copy_n(f.lamps[i].beam, 16, beam + i * 16);
    }
    glUniform4fv(u(p, "lamp_pos"), n, pos);
    glUniform4fv(u(p, "lamp_color"), n, color);
    glUniformMatrix4fv(u(p, "lamp_beam"), n, 0, beam);
}

unsigned Renderer::link(const char* vs, const char* fs, const char* name, Log log_)
{
    char text[2048];
    auto stage = [&](GLenum kind, const char* src) -> GLuint {
        const GLuint s = glCreateShader(kind);
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, COMPILE_STATUS, &ok);
        if (!ok) {
            char info[1536] = {};
            glGetShaderInfoLog(s, sizeof info, nullptr, info);
            snprintf(text, sizeof text, "snow: the %s %s shader doesn't compile: %s", name,
                     kind == VERTEX_SHADER ? "vertex" : "fragment", info);
            log_(text);
            glDeleteShader(s);
            return 0;
        }
        return s;
    };
    const GLuint v = stage(VERTEX_SHADER, vs), f = stage(FRAGMENT_SHADER, fs);
    if (!v || !f) return 0;
    const GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, LINK_STATUS, &ok);
    if (!ok) {
        char info[1536] = {};
        glGetProgramInfoLog(p, sizeof info, nullptr, info);
        snprintf(text, sizeof text, "snow: the %s shaders don't link: %s", name, info);
        log_(text);
        return 0;
    }
    return p;
}

bool Renderer::init()
{
    if (ready_) return true;
    const char* missing = nullptr;
    if (!gl::ready(&missing)) {
        char text[160];
        snprintf(text, sizeof text, "snow: OpenGL entry point %s is missing", missing ? missing : "?");
        log_(text);
        return false;
    }
    flake_ = link(kFlakeVertex, kFlakeFragment, "flake", log_);
    far_ = link(kFarVertex, kFarFragment, "distant flake", log_);
    haze_ = link(kSkyVertex, kHazeFragment, "haze", log_);
    if (!flake_ || !far_ || !haze_) return false;
    glGenVertexArrays(1, &vao_);
    glGenFramebuffers(1, &fb_);
    glGenQueries(4, queries_);
    glGenBuffers(1, &corners_);
    if (vao_ && corners_) { // (the element buffer belongs to the vertex array; the caller puts its own back)
        std::vector<uint16_t> at(size_t(kFlakesADraw) * 6);
        for (size_t i = 0; i < size_t(kFlakesADraw); ++i)
            for (size_t k = 0; k < 6; ++k) at[i * 6 + k] = uint16_t(i * 4 + (k < 3 ? k : k == 3 ? 0 : k - 2)); // corners 0 1 2, 0 2 3
        glBindVertexArray(vao_);
        glBindBuffer(ELEMENT_ARRAY_BUFFER, corners_);
        glBufferData(ELEMENT_ARRAY_BUFFER, intptr_t(at.size() * sizeof at[0]), at.data(), STATIC_DRAW);
        glBindVertexArray(0);
    }
    ready_ = vao_ && corners_ && fb_;
    if (!ready_) log_("snow: couldn't create its GL objects");
    return ready_;
}

bool Renderer::draw(const Frame& f, const Look& look, const GameTarget* target)
{
    if (!ready_ || !f.color_texture || !f.depth_texture || f.width < 16 || f.height < 16) return false;
    const GLuint depth = target ? target->depth : f.depth_texture;
    if (target) {
        // The game's own framebuffer, the picture its only draw buffer (the depth read from target->depth).
        glBindFramebuffer(DRAW_FRAMEBUFFER, target->framebuffer);
        const GLenum only = target->attachment;
        glDrawBuffers(1, &only);
    } else {
    // Our own framebuffer holding only the scene colour (the scene depth is read as a texture; attached to the game's
    // framebuffer it would be a feedback loop). Attached every frame: the game may recreate the texture under the
    // same name.
    glBindFramebuffer(DRAW_FRAMEBUFFER, fb_);
    glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, f.color_texture, 0);
    if (attached_ != f.color_texture) {
        if (glCheckFramebufferStatus(DRAW_FRAMEBUFFER) != FRAMEBUFFER_COMPLETE) {
            log_("snow: the scene colour can't be drawn to");
            glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, 0, 0);
            return false;
        }
        attached_ = f.color_texture;
    }
    const GLenum buffers[1] = {COLOR_ATTACHMENT0};
    glDrawBuffers(1, buffers);
    }
    glViewport(0, 0, GLsizei(f.width), GLsizei(f.height));
    glDisable(DEPTH_TEST);
    glDisable(CULL_FACE);
    glDisable(SCISSOR_TEST);
    glDisable(STENCIL_TEST);
    glDisable(FRAMEBUFFER_SRGB);
    glDepthMask(0);
    glColorMask(1, 1, 1, 1);
    glEnable(BLEND);
    glBlendEquationSeparate(FUNC_ADD, FUNC_ADD);
    glBlendFuncSeparate(ONE, ONE_MINUS_SRC_ALPHA, ZERO, ONE); // premultiplied over, the target's alpha kept
    glBindVertexArray(vao_);

    // GPU time (read three frames later, never waited for).
    const int q = query_frame_ & 3;
    if (query_frame_ >= 4) {
        GLint avail = 0;
        glGetQueryObjectiv(queries_[q], QUERY_RESULT_AVAILABLE, &avail);
        if (avail) {
            uint64_t ns = 0;
            glGetQueryObjectui64v(queries_[q], QUERY_RESULT, &ns);
            gpu_ms_ = gpu_ms_ * 0.9f + float(double(ns) * 1e-6) * 0.1f;
        }
    }
    glBeginQuery(TIME_ELAPSED, queries_[q]);
    ++query_frame_;

    const float amount = std::clamp(f.amount, 0.0f, 1.0f);
    const float size_scale = std::clamp(look.size, 0.2f, 4.0f);

    glActiveTexture(TEXTURE0 + 0);
    glBindTexture(TEXTURE_2D, depth);
    glActiveTexture(TEXTURE0 + 1);
    glBindTexture(TEXTURE_2D, f.weather_depth);

    // 1. Haze.
    if (amount > 0 && look.haze > 0) {
        const GLuint p = haze_;
        glUseProgram(p);
        const bool any = set_haze(p, f, look);
        set_light(p, f, look);
        glUniform1i(u(p, "scene_depth"), 0);
        set_distance(p, f);
        glUniform3fv(u(p, "rays"), 3, f.rays);
        glUniform3fv(u(p, "row3"), 1, f.row3);
        glUniform1i(u(p, "weather_depth"), 1);
        if (any) glDrawArrays(TRIANGLES, 0, 3);
    }

    // A quarter fewer flakes than the shells were made for (they cost the most where much of the picture is
    // snowy air, as out of a lit hangar's door).
    constexpr double kFlakeShare = 0.75;
    auto count = [&](int s, float scale) {
        return int(std::lround(double(kShellTable[s].flakes) * kFlakeShare * flakes_at(amount) * std::clamp(scale, 0.0f, 4.0f)));
    };

    // 2. Distant flakes (point sprites), far shells first.
    if (look.distant > 0) {
        const GLuint p = far_;
        glUseProgram(p);
        set_light(p, f, look);
        glUniform1i(u(p, "scene_depth"), 0);
        glUniform1i(u(p, "weather_depth"), 1);
        glUniform1i(u(p, "use_weather"), f.weather_depth ? 1 : 0);
        set_distance(p, f);
        glUniform4fv(u(p, "c0"), 1, f.c0);
        glUniformMatrix4fv(u(p, "vp3"), 1, 0, f.vp3);
        glUniform4fv(u(p, "w0"), 1, f.w0);
        glUniformMatrix4fv(u(p, "wm3"), 1, 0, f.wm3);
        glUniform1f(u(p, "clock"), f.clock);
        glUniform2fv(u(p, "proj_scale"), 1, f.proj_scale);
        glUniform2f(u(p, "viewport"), float(f.width), float(f.height));
        glUniform1f(u(p, "sea_y"), f.sea_y);
        glUniform1f(u(p, "radius"), 0.028f * size_scale * (0.8f + 0.5f * f.size));
        glUniform1f(u(p, "flutter"), std::clamp(look.flutter, 0.0f, 3.0f));
        glUniform1f(u(p, "opacity"), 0.9f);
        set_lamps(p, f);
        GLint point_size_was = 0; // the game's state, put back as it was
        glGetIntegerv(PROGRAM_POINT_SIZE, &point_size_was);
        glEnable(PROGRAM_POINT_SIZE);
        const GLint off = u(p, "offs"), box = u(p, "box"), band = u(p, "band"), shell = u(p, "shell");
        for (int s = kShells - 1; s >= kNearShells; --s) {
            const int n = count(s, look.amount * look.distant);
            if (n <= 0) continue;
            glUniform3fv(off, kClasses, &f.shell_off[s][0][0]);
            glUniform1f(box, kShellTable[s].box);
            glUniform4f(band, kShellTable[s].fade_in0, kShellTable[s].fade_in1, kShellTable[s].fade_out0, kShellTable[s].fade_out1);
            glUniform1i(shell, s);
            glDrawArrays(POINTS, 0, n);
        }
        if (!point_size_was) glDisable(PROGRAM_POINT_SIZE);
    }

    // 3. Near flakes, shell by shell.
    {
        const GLuint p = flake_;
        glUseProgram(p);
        set_light(p, f, look);
        glUniform1i(u(p, "scene_depth"), 0);
        glUniform1i(u(p, "weather_depth"), 1);
        glUniform1i(u(p, "use_weather"), f.weather_depth ? 1 : 0);
        set_distance(p, f);
        glUniform4fv(u(p, "c0"), 1, f.c0);
        glUniformMatrix4fv(u(p, "vp3"), 1, 0, f.vp3);
        glUniform4fv(u(p, "w0"), 1, f.w0);
        glUniformMatrix4fv(u(p, "wm3"), 1, 0, f.wm3);
        glUniform3fv(u(p, "rel_vel"), kClasses, &f.rel_vel[0][0]);
        glUniform1f(u(p, "clock"), f.clock);
        glUniform2fv(u(p, "proj_scale"), 1, f.proj_scale);
        glUniform2f(u(p, "viewport"), float(f.width), float(f.height));
        glUniform1f(u(p, "sea_y"), f.sea_y);
        glUniform2f(u(p, "size_range"), 0.009f * size_scale, (0.026f + 0.03f * std::clamp(f.size, 0.0f, 1.0f)) * size_scale);
        glUniform1f(u(p, "flutter"), std::clamp(look.flutter, 0.0f, 3.0f));
        glUniform1f(u(p, "sparkle"), std::clamp(look.sparkle, 0.0f, 3.0f));
        glUniform1f(u(p, "streak_time"), 0.004f * std::clamp(look.streaks, 0.0f, 3.0f));
        glUniform1f(u(p, "opacity"), 0.92f);
        set_lamps(p, f);
        const GLint off = u(p, "offs"), box = u(p, "box"), band = u(p, "band"), shell = u(p, "shell"),
                    boost = u(p, "size_boost"), first = u(p, "first");
        for (int s = kNearShells - 1; s >= 0; --s) { // far to near
            const Shell& sh = kShellTable[s];
            const int n = count(s, look.amount);
            if (n <= 0) continue;
            glUniform3fv(off, kClasses, &f.shell_off[s][0][0]);
            glUniform1f(box, sh.box);
            glUniform4f(band, sh.fade_in0, sh.fade_in1, sh.fade_out0, sh.fade_out1);
            glUniform1i(shell, s);
            glUniform1f(boost, s == 0 ? 1.0f : s == 1 ? 1.6f : 2.4f);
            for (int from = 0; from < n; from += kFlakesADraw) {
                glUniform1i(first, from);
                glDrawElements(TRIANGLES, std::min(n - from, kFlakesADraw) * 6, UNSIGNED_SHORT, nullptr);
            }
        }
    }

    glEndQuery(TIME_ELAPSED);
    glBindVertexArray(0);
    glUseProgram(0);
    if (target) {
        GLenum restore[8];
        for (int i = 0; i < target->draw_count; ++i) restore[i] = GLenum(target->buffers[i]);
        glDrawBuffers(target->draw_count, restore); // (the game's own, as they were)
        return true;
    }
    // Let go of the game's texture (an attachment would keep a deleted texture's memory alive).
    glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, 0, 0);
    attached_ = 0;
    return true;
}

} // namespace xmas
