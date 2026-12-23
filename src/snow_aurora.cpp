// Christmas Spirit: northern lights (see snow_aurora.h).
#include "snow_aurora.h"

#include "snow_extra_shaders.h"
#include "snow_gl.h"

namespace xmas {
using namespace gl;

namespace {
GLint u(GLuint p, const char* name) { return uniform_at(p, name); }
// Pixels of the picture one of the lights' stands for: they are soft, some two hundred rows do on any screen.
int coarse_of(float height) { return std::clamp(int(std::lround(height / 205)), 4, 10); }

// Curtains: thin sheets standing on winding lines over the ground, summed up layer by layer from their sharp lower edge at 100 km to
// 290 km: green below, red and violet above, rays that are the same all the way up. They lean with the earth's field, so the rays
// meet in one place beside overhead. Kilometres; `along` and `off` are the way the lines run and the way to them.
constexpr const char* kLightsFragment = R"(#version 330 core
in vec3 ray;
out vec4 out_color;                  // light; 1: there is sky here
uniform sampler2D scene_depth, noise_tex;
uniform int coarse, curtains;
uniform vec4 curtain[4];             // how far its line is, how far it winds, thickness, strength
uniform vec4 look;                   // how much of it is rays, how tall, how much red
uniform vec4 lies;                   // cosine and sine of its turn, where in the noise
uniform float since;                 // seconds
float n0(float x, float y) { return textureLod(noise_tex, vec2(x, y), 0.0).r; }
float n1(float x, float y) { return textureLod(noise_tex, vec2(x, y), 0.0).g; }
void main() {
    ivec2 size = textureSize(scene_depth, 0), at = ivec2(gl_FragCoord.xy) * coarse;
    bool sky = false;
    for (int i = 0; i < 5 && !sky; ++i) {
        ivec2 o = i == 4 ? ivec2(coarse / 2) : ivec2((i & 1) * (coarse - 1), (i >> 1) * (coarse - 1));
        sky = texelFetch(scene_depth, min(at + o, size - 1), 0).r >= 0.9999;
    }
    if (!sky) { out_color = vec4(0.0); return; }
    vec3 d = normalize(ray);
    if (d.y <= 0.02) { out_color = vec4(0.0, 0.0, 0.0, 1.0); return; }
    // Four neighbours look between each other's layers, and what is put on the sky is always the mean of four such: no pattern is left.
    const int LAYERS = 32;
    ivec2 cell = ivec2(gl_FragCoord.xy) & 1;
    float up = max(d.y, 0.03), jitter = (float((cell.x ^ cell.y) * 2 + cell.y) + 0.5) * 0.25;
    float drift = since * 0.00045, shimmer = since * 0.0011;
    vec3 sum = vec3(0.0);
    for (int i = 0; i < LAYERS; ++i) {
        float k = pow((float(i) + jitter) / float(LAYERS), 1.35), high = 100.0 + 190.0 * k;
        vec2 g = d.xz / up * high;
        float along = g.x * lies.x - g.y * lies.y, off = g.x * lies.y + g.y * lies.x - (high - 100.0) * 0.22, away = length(g);
        float w = n0(along / 900.0 + lies.z, off / 1500.0 + lies.w + drift) - 0.5, w2 = n1(along / 260.0 + lies.w, off / 420.0 + lies.z - drift * 1.7) - 0.5;
        float a = along + 70.0 * w2, glow = 0.0;             // (folds: the line runs back on itself in places)
        for (int q = 0; q < curtains; ++q) {
            float f = float(q);
            float line = curtain[q].x + curtain[q].y * (2.6 * (n0(a / 1100.0 + f * 0.37 + lies.z, 0.23 + f * 0.19 + lies.w + drift * 0.6) - 0.5) + 0.55 * (n1(a / 330.0 + f * 0.21 + lies.w, 0.57 + f * 0.13 + drift * 1.9) - 0.5));
            float e = abs(off - line + 18.0 * w) / (curtain[q].z * (0.7 + 0.9 * n1(along / 500.0 + f * 0.31 + lies.z, 0.9)));
            float strong = 0.12 + 0.88 * smoothstep(0.30, 0.66, n0(a / 760.0 + f * 0.41 + lies.w + shimmer * 0.25, 0.35 + f * 0.27 + lies.z)); // (not all of its length shines alike)
            glow += curtain[q].w * strong * (exp(-e * e) + 0.13 * exp(-e * 0.42));
        }
        if (glow < 0.002) continue;
        float beam = n1(a / 95.0 + shimmer, 0.37 + 0.15 * w + lies.z) * 0.55 + n0(a / 38.0 - shimmer * 1.6, 0.61 + 0.1 * w + lies.w) * 0.45;
        float bright = 1.0 - look.x * 0.72 * (1.0 - smoothstep(0.28, 0.72, beam)), tall = look.y * (1.0 - look.x * 0.65 * (1.0 - smoothstep(0.25, 0.75, beam)));
        float body = smoothstep(0.0, 0.035, k) * exp(-k * 3.0 / max(tall, 0.15));
        float green = exp(-pow((k - 0.06) / 0.27, 2.0)) + 0.10, red = smoothstep(0.12, 0.62, k) * look.z, pink = exp(-pow(k / 0.04, 2.0)) * 0.8 * bright;
        sum += glow * bright * body * exp(-away / 750.0) * 1.35 * pow(max(k, 1e-4), 0.26)
             * vec3(0.09 * green + 0.80 * red + 0.70 * pink, green + 0.16 * red + 0.25 * pink, 0.40 * green + 0.95 * red + 0.50 * pink);
    }
    sum *= 7.0 / float(LAYERS) * smoothstep(0.03, 0.20, d.y);
    if (any(isnan(sum)) || any(isinf(sum))) sum = vec3(0.0);
    out_color = vec4(min(sum, vec3(40.0)), 1.0);
}
)";

// Onto the sky only, from the neighbours that saw sky.
constexpr const char* kOverFragment = R"(#version 330 core
out vec4 out_color;
uniform sampler2D scene_depth, lights;
uniform float strength, coarse;
void main() {
    if (texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r < 0.9999) discard;
    vec2 one = 1.0 / vec2(textureSize(lights, 0)), pos = gl_FragCoord.xy / coarse * one;
    vec4 sum = vec4(0.0);                                 // (alpha: the share that is sky)
    for (int i = 0; i < 4; ++i) sum += textureLod(lights, pos + (vec2(i & 1, i >> 1) - 0.5) * one, 0.0);
    if (sum.a <= 0.0001) discard;
    vec3 light = sum.rgb / sum.a * strength;
    // (a hair of noise: no steps in so faint a light)
    light *= 0.98 + 0.04 * fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453);
    out_color = vec4(light, 0.0);
}
)";
} // namespace

bool Aurora::init()
{
    if (init_) return ready_;
    init_ = true;
    lights_ = Renderer::link(kRayVertex, kLightsFragment, "northern lights", log_);
    over_ = Renderer::link(kFullVertex, kOverFragment, "northern lights over the sky", log_);
    glGenVertexArrays(1, &vao_);
    glGenFramebuffers(1, &fb_);
    return ready_ = lights_ && over_ && vao_ && fb_;
}

void Aurora::draw(const Frame& f, const AuroraNow& now, double strength, const GameTarget& target, unsigned noise)
{
    if (!(strength > 0) || !noise || f.width < 64 || f.height < 64 || !init()) return;
    struct Shape {
        int curtains;
        float curtain[4][4], look[4], bright;
    };
    static constexpr Shape kShapes[3] = {
        {1, {{255, 60, 9, 1}}, {0.45f, 0.75f, 0.55f, 0}, 1.2f},
        {2, {{120, 75, 6.5f, 1}, {215, 80, 8, 0.6f}}, {0.85f, 1.0f, 0.85f, 0}, 1.0f},
        {4, {{25, 60, 6, 0.9f}, {85, 70, 6, 0.8f}, {160, 75, 7, 0.6f}, {-55, 60, 7, 0.6f}}, {1.0f, 1.25f, 1.15f, 0}, 0.9f},
    };
    const Shape& s = kShapes[std::clamp(now.shape, 0, 2)];
    // As far above this night's sky on the screen as in the pictures it was chosen from (the game's nights are much darker).
    constexpr double kScreen = 3.2;
    const double light = (0.050 + 0.045 * (double(now.bright) - 2)) * s.bright * kScreen * strength;

    glDisable(DEPTH_TEST);
    glDisable(CULL_FACE);
    glDisable(SCISSOR_TEST);
    glDisable(STENCIL_TEST);
    glDisable(FRAMEBUFFER_SRGB);
    glDepthMask(0);
    glColorMask(1, 1, 1, 1);
    glBindVertexArray(vao_);
    const int coarse = coarse_of(float(f.height)), w = (int(f.width) + coarse - 1) / coarse, h = (int(f.height) + coarse - 1) / coarse;
    glActiveTexture(TEXTURE0 + 2);
    if (!small_ || w != w_ || h != h_) {
        if (small_) glDeleteTextures(1, &small_);
        glGenTextures(1, &small_);
        glBindTexture(TEXTURE_2D, small_);
        glTexImage2D(TEXTURE_2D, 0, RGBA16F, w, h, 0, RGBA, FLOAT_TYPE, nullptr);
        glTexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, LINEAR);
        glTexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, LINEAR);
        glTexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, CLAMP_TO_EDGE);
        glTexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, CLAMP_TO_EDGE);
        w_ = w, h_ = h;
    }
    glBindTexture(TEXTURE_2D, 0); // (not bound while it is the target)
    glActiveTexture(TEXTURE0 + 1);
    glBindTexture(TEXTURE_2D, noise);
    glActiveTexture(TEXTURE0);
    glBindTexture(TEXTURE_2D, target.depth);
    glBindFramebuffer(DRAW_FRAMEBUFFER, fb_);
    glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, small_, 0);
    const GLenum first[1] = {COLOR_ATTACHMENT0};
    glDrawBuffers(1, first);
    if (glCheckFramebufferStatus(DRAW_FRAMEBUFFER) == FRAMEBUFFER_COMPLETE) {
        const GLuint p = lights_;
        glUseProgram(p);
        glUniform1i(u(p, "scene_depth"), 0);
        glUniform1i(u(p, "noise_tex"), 1);
        glUniform1i(u(p, "coarse"), coarse);
        glUniform1i(u(p, "curtains"), s.curtains);
        glUniform4fv(u(p, "curtain"), 4, &s.curtain[0][0]);
        glUniform4fv(u(p, "look"), 1, s.look);
        // The picture's triangle, stretched by what its width and height were rounded up to.
        float rays[9];
        const float wide = float(w * coarse) / float(f.width), tall = float(h * coarse) / float(f.height);
        for (int r = 0; r < 3; ++r) {
            rays[r] = f.rays[r] * wide, rays[3 + r] = f.rays[3 + r] * tall;
            rays[6 + r] = f.rays[6 + r] + f.rays[r] * (wide - 1) + f.rays[3 + r] * (tall - 1);
        }
        glUniform3fv(u(p, "rays"), 3, rays);
        glUniform1f(u(p, "stands_at"), 0);
        glUniform4f(u(p, "lies"), std::cos(now.turn), std::sin(now.turn), now.shift[0], now.shift[1]);
        glUniform1f(u(p, "since"), now.since);
        glViewport(0, 0, w, h);
        glDisable(BLEND);
        glDrawArrays(TRIANGLES, 0, 3);
        glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, 0, 0);

        glBindFramebuffer(DRAW_FRAMEBUFFER, target.framebuffer);
        const GLuint q = over_;
        glUseProgram(q);
        glActiveTexture(TEXTURE0 + 2);
        glBindTexture(TEXTURE_2D, small_);
        glUniform1i(u(q, "scene_depth"), 0);
        glUniform1i(u(q, "lights"), 2);
        glUniform1f(u(q, "strength"), float(light));
        glUniform1f(u(q, "coarse"), float(coarse));
        glViewport(0, 0, int(f.width), int(f.height));
        glEnable(BLEND);
        glBlendEquationSeparate(FUNC_ADD, FUNC_ADD);
        glBlendFuncSeparate(ONE, ONE, ZERO, ONE);
        glDrawArrays(TRIANGLES, 0, 3);
        glBindTexture(TEXTURE_2D, 0);
    } else {
        glFramebufferTexture2D(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, 0, 0);
        glBindFramebuffer(DRAW_FRAMEBUFFER, target.framebuffer);
        if (ready_) log_("snow: the northern lights can't be drawn here: off");
        ready_ = false;
    }
    glBindVertexArray(0);
    glUseProgram(0);
}

} // namespace xmas
