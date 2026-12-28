// Christmas Spirit: the OpenGL entry points the snow uses (loaded through wglGetProcAddress from the game's context).
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace xmas::gl {
using GLenum = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLboolean = unsigned char;
using GLchar = char;
using GLfloat = float;
using GLbitfield = unsigned int;

constexpr GLenum TEXTURE_2D = 0x0DE1, TEXTURE0 = 0x84C0, FRAMEBUFFER = 0x8D40, DRAW_FRAMEBUFFER = 0x8CA9,
                 READ_FRAMEBUFFER = 0x8CA8, COLOR_ATTACHMENT0 = 0x8CE0, FRAMEBUFFER_COMPLETE = 0x8CD5,
                 VERTEX_SHADER = 0x8B31, FRAGMENT_SHADER = 0x8B30, COMPILE_STATUS = 0x8B81, SHADER_TYPE = 0x8B4F, SHADER_SOURCE_LENGTH = 0x8B88, LINK_STATUS = 0x8B82,
                 TRIANGLES = 0x0004, BLEND = 0x0BE2, DEPTH_TEST = 0x0B71, CULL_FACE = 0x0B44, SCISSOR_TEST = 0x0C11,
                 STENCIL_TEST = 0x0B90, FRAMEBUFFER_SRGB = 0x8DB9, ONE = 1, ZERO = 0, SRC_COLOR = 0x0300, ONE_MINUS_SRC_ALPHA = 0x0303, CONSTANT_ALPHA = 0x8003,
                 FUNC_ADD = 0x8006, CURRENT_PROGRAM = 0x8B8D, VIEWPORT = 0x0BA2, TEXTURE_BINDING_2D = 0x8069,
                 ACTIVE_TEXTURE = 0x84E0, TEXTURE_WIDTH = 0x1000, TEXTURE_HEIGHT = 0x1001, RGBA16F = 0x881A, RGBA32F = 0x8814,
                 RGBA = 0x1908, FLOAT_TYPE = 0x1406, DEPTH_COMPONENT32F = 0x8CAC, DEPTH_COMPONENT = 0x1902,
                 TEXTURE_MIN_FILTER = 0x2801, TEXTURE_MAG_FILTER = 0x2800, NEAREST = 0x2600, LINEAR = 0x2601,
                 TEXTURE_WRAP_S = 0x2802, TEXTURE_WRAP_T = 0x2803, CLAMP_TO_EDGE = 0x812F, UNSIGNED_BYTE = 0x1401,
                 R32F = 0x822E, RED = 0x1903, COLOR_ATTACHMENT1 = 0x8CE1, TEXTURE_COMPARE_MODE = 0x884C,
                 TIME_ELAPSED = 0x88BF, QUERY_RESULT = 0x8866, QUERY_RESULT_AVAILABLE = 0x8867,
                 DEPTH_ATTACHMENT = 0x8D00, POINTS = 0x0000, PROGRAM_POINT_SIZE = 0x8642, COLOR_BUFFER_BIT = 0x4000, DEPTH_BUFFER_BIT = 0x0100,
                 TEXTURE_2D_MULTISAMPLE = 0x9100, TEXTURE_BINDING_2D_MULTISAMPLE = 0x9104, SAMPLER_BINDING = 0x8919,
                 DRAW_FRAMEBUFFER_BINDING = 0x8CA6, VERTEX_ARRAY_BINDING = 0x85B5, DRAW_BUFFER0 = 0x8825, MAX_DRAW_BUFFERS = 0x8824, NONE = 0,
                 SAMPLES = 0x80A9, ATTACHMENT_OBJECT_TYPE = 0x8CD0, ATTACHMENT_OBJECT_NAME = 0x8CD1, TEXTURE = 0x1702,
                 COLOR_WRITEMASK = 0x0C23, DEPTH_WRITEMASK = 0x0B72, BLEND_SRC_RGB = 0x80C9, BLEND_DST_RGB = 0x80C8,
                 BLEND_SRC_ALPHA = 0x80CB, BLEND_DST_ALPHA = 0x80CA, BLEND_EQUATION_RGB = 0x8009,
                 BLEND_EQUATION_ALPHA = 0x883D, RGBA8 = 0x8058, RGB10_A2 = 0x8059, RG8 = 0x822B, RG = 0x8227, RG16F = 0x822F,
                 REPEAT = 0x2901, LINEAR_MIPMAP_LINEAR = 0x2703, ARRAY_BUFFER = 0x8892,
                 ELEMENT_ARRAY_BUFFER = 0x8893, ARRAY_BUFFER_BINDING = 0x8894, PIXEL_PACK_BUFFER = 0x88EB,
                 PIXEL_PACK_BUFFER_BINDING = 0x88ED, STREAM_READ = 0x88E1, MAP_READ_BIT = 0x0001, UNSIGNED_SHORT = 0x1403,
                 LESS = 0x0201, DEPTH_FUNC = 0x0B74, SCISSOR_BOX = 0x0C10, DEPTH_CLAMP = 0x864F, CLIP_DISTANCE0 = 0x3000, DEPTH_CLEAR_VALUE = 0x0B73, MAX_OP = 0x8008,
                 FUNC_REVERSE_SUBTRACT = 0x800B, COLOR = 0x1800, DEPTH = 0x1801, R8 = 0x8229, RG16 = 0x822C, RGBA16 = 0x805B,
                 SYNC_GPU_COMMANDS_COMPLETE = 0x9117, ALREADY_SIGNALED = 0x911A, CONDITION_SATISFIED = 0x911C,
                 PACK_ALIGNMENT = 0x0D05, PACK_ROW_LENGTH = 0x0D02, PIXEL_UNPACK_BUFFER = 0x88EC,
                 PIXEL_UNPACK_BUFFER_BINDING = 0x88EF, UNPACK_ALIGNMENT = 0x0CF5, UNPACK_ROW_LENGTH = 0x0CF2, UNPACK_SKIP_ROWS = 0x0CF3,
                 UNPACK_SKIP_PIXELS = 0x0CF4, TIMESTAMP = 0x8E28, BUFFER_SIZE = 0x8764, READ_FRAMEBUFFER_BINDING = 0x8CAA,
                 PACK_SKIP_ROWS = 0x0D03, PACK_SKIP_PIXELS = 0x0D04;

#define XMAS_GL_FUNCS(X)                                                                                            \
    X(void, glGetIntegerv, GLenum, GLint*)                                                                          \
    X(GLboolean, glIsProgram, GLuint)                                                                               \
    X(GLboolean, glIsTexture, GLuint)                                                                               \
    X(GLboolean, glIsFramebuffer, GLuint)                                                                           \
    X(void, glGetUniformfv, GLuint, GLint, GLfloat*)                                                                \
    X(void, glGetUniformiv, GLuint, GLint, GLint*)                                                                  \
    X(void, glGetTexLevelParameteriv, GLenum, GLint, GLenum, GLint*)                                                \
    X(void, glGetTexParameteriv, GLenum, GLenum, GLint*)                                                            \
    X(void, glGenTextures, GLsizei, GLuint*)                                                                        \
    X(void, glDeleteTextures, GLsizei, const GLuint*)                                                               \
    X(void, glBindTexture, GLenum, GLuint)                                                                          \
    X(void, glTexImage2D, GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)               \
    X(void, glTexSubImage2D, GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*)            \
    X(void, glCopyTexSubImage2D, GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei)                       \
    X(void, glPixelStorei, GLenum, GLint)                                                                           \
    X(void, glTexParameteri, GLenum, GLenum, GLint)                                                                 \
    X(void, glActiveTexture, GLenum)                                                                                \
    X(void, glGenFramebuffers, GLsizei, GLuint*)                                                                    \
    X(void, glDeleteFramebuffers, GLsizei, const GLuint*)                                                           \
    X(void, glBindFramebuffer, GLenum, GLuint)                                                                      \
    X(void, glFramebufferTexture2D, GLenum, GLenum, GLenum, GLuint, GLint)                                          \
    X(GLenum, glCheckFramebufferStatus, GLenum)                                                                     \
    X(void, glDrawBuffers, GLsizei, const GLenum*)                                                                  \
    X(void, glReadBuffer, GLenum)                                                                                   \
    X(void, glReadPixels, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*)                                    \
    X(void, glScissor, GLint, GLint, GLsizei, GLsizei)                                                              \
    X(void, glViewport, GLint, GLint, GLsizei, GLsizei)                                                             \
    X(void, glEnable, GLenum)                                                                                       \
    X(void, glDisable, GLenum)                                                                                      \
    X(void, glDepthMask, GLboolean)                                                                                 \
    X(void, glPolygonMode, GLenum, GLenum)                                                                          \
    X(void, glColorMask, GLboolean, GLboolean, GLboolean, GLboolean)                                                \
    X(void, glBlendFuncSeparate, GLenum, GLenum, GLenum, GLenum)                                                    \
    X(void, glBlendEquationSeparate, GLenum, GLenum)                                                                \
    X(void, glClearColor, GLfloat, GLfloat, GLfloat, GLfloat)                                                       \
    X(void, glClear, GLbitfield)                                                                                    \
    X(void, glFinish, void)                                                                                         \
    X(GLuint, glCreateShader, GLenum)                                                                               \
    X(void, glShaderSource, GLuint, GLsizei, const GLchar* const*, const GLint*)                                    \
    X(void, glCompileShader, GLuint)                                                                                \
    X(void, glGetShaderiv, GLuint, GLenum, GLint*)                                                                  \
    X(void, glGetAttachedShaders, GLuint, GLsizei, GLsizei*, GLuint*)                                               \
    X(void, glGetShaderSource, GLuint, GLsizei, GLsizei*, GLchar*)                                                  \
    X(void, glGetShaderInfoLog, GLuint, GLsizei, GLsizei*, GLchar*)                                                 \
    X(void, glDeleteShader, GLuint)                                                                                 \
    X(GLuint, glCreateProgram, void)                                                                                \
    X(void, glAttachShader, GLuint, GLuint)                                                                         \
    X(void, glLinkProgram, GLuint)                                                                                  \
    X(void, glGetProgramiv, GLuint, GLenum, GLint*)                                                                 \
    X(void, glGetProgramInfoLog, GLuint, GLsizei, GLsizei*, GLchar*)                                                \
    X(void, glUseProgram, GLuint)                                                                                   \
    X(GLint, glGetUniformLocation, GLuint, const GLchar*)                                                           \
    X(void, glUniform1i, GLint, GLint)                                                                              \
    X(void, glUniform1f, GLint, GLfloat)                                                                            \
    X(void, glUniform2f, GLint, GLfloat, GLfloat)                                                                   \
    X(void, glUniform2i, GLint, GLint, GLint)                                                                       \
    X(void, glUniform4i, GLint, GLint, GLint, GLint, GLint)                                                         \
    X(void, glUniform3f, GLint, GLfloat, GLfloat, GLfloat)                                                          \
    X(void, glUniform4f, GLint, GLfloat, GLfloat, GLfloat, GLfloat)                                                 \
    X(void, glUniform1fv, GLint, GLsizei, const GLfloat*)                                                           \
    X(void, glUniform2fv, GLint, GLsizei, const GLfloat*)                                                           \
    X(void, glUniform3fv, GLint, GLsizei, const GLfloat*)                                                           \
    X(void, glUniform4fv, GLint, GLsizei, const GLfloat*)                                                           \
    X(void, glUniformMatrix4fv, GLint, GLsizei, GLboolean, const GLfloat*)                                          \
    X(void, glGenVertexArrays, GLsizei, GLuint*)                                                                    \
    X(void, glBindVertexArray, GLuint)                                                                              \
    X(void, glDrawArrays, GLenum, GLint, GLsizei)                                                                   \
    X(void, glDrawArraysInstanced, GLenum, GLint, GLsizei, GLsizei)                                                 \
    X(void, glGenQueries, GLsizei, GLuint*)                                                                         \
    X(void, glBeginQuery, GLenum, GLuint)                                                                           \
    X(void, glEndQuery, GLenum)                                                                                     \
    X(void, glGetQueryObjectiv, GLuint, GLenum, GLint*)                                                             \
    X(void, glGetQueryObjectui64v, GLuint, GLenum, uint64_t*)                                                       \
    X(void, glGetBooleanv, GLenum, GLboolean*)                                                                      \
    X(GLboolean, glIsEnabled, GLenum)                                                                               \
    X(void, glEnablei, GLenum, GLuint)                                                                              \
    X(GLboolean, glIsEnabledi, GLenum, GLuint)                                                                      \
    X(void, glBlendColor, GLfloat, GLfloat, GLfloat, GLfloat)                                                       \
    X(void, glDisablei, GLenum, GLuint)                                                                             \
    X(void, glGenerateMipmap, GLenum)                                                                               \
    X(GLint, glGetFragDataLocation, GLuint, const GLchar*)                                                          \
    X(void, glGetFramebufferAttachmentParameteriv, GLenum, GLenum, GLenum, GLint*)                                  \
    X(void, glGenBuffers, GLsizei, GLuint*)                                                                         \
    X(void, glDeleteBuffers, GLsizei, const GLuint*)                                                                \
    X(void, glQueryCounter, GLuint, GLenum)                                                                         \
    X(void, glBindBuffer, GLenum, GLuint)                                                                           \
    X(void, glBufferData, GLenum, intptr_t, const void*, GLenum)                                                    \
    X(void*, glMapBufferRange, GLenum, intptr_t, intptr_t, GLbitfield)                                              \
    X(void, glGetBufferParameteriv, GLenum, GLenum, GLint*)                                                         \
    X(void, glGetBufferSubData, GLenum, intptr_t, intptr_t, void*)                                                  \
    X(GLboolean, glUnmapBuffer, GLenum)                                                                             \
    X(void*, glFenceSync, GLenum, GLbitfield)                                                                       \
    X(GLenum, glClientWaitSync, void*, GLbitfield, uint64_t)                                                        \
    X(void, glDeleteSync, void*)                                                                                    \
    X(void, glVertexAttribPointer, GLuint, GLint, GLenum, GLboolean, GLsizei, const void*)                          \
    X(void, glEnableVertexAttribArray, GLuint)                                                                      \
    X(void, glDrawElements, GLenum, GLsizei, GLenum, const void*)                                                   \
    X(void, glDrawElementsInstanced, GLenum, GLsizei, GLenum, const void*, GLsizei)                                 \
    X(void, glDepthFunc, GLenum)                                                                                    \
    X(void, glClearBufferfv, GLenum, GLint, const GLfloat*)

// Until they are loaded (and for one the driver lacks) they do nothing and answer 0: a call that comes too early mustn't end the game.
template <class F>
struct Nothing;
template <class R, class... A>
struct Nothing<R(WINAPI*)(A...)> {
    static R WINAPI call(A...) { return R(); }
};
#define XMAS_GL_DECL(ret, name, ...) using name##_t = ret(WINAPI*)(__VA_ARGS__); inline name##_t name = &Nothing<name##_t>::call;
XMAS_GL_FUNCS(XMAS_GL_DECL)
#undef XMAS_GL_DECL
// GL 3.3 sampler objects: optional here (null when the driver has none).
using glBindSampler_t = void(WINAPI*)(GLuint, GLuint);
inline glBindSampler_t glBindSampler = nullptr;
// GL 4.3, optional (null without it).
using glCopyImageSubData_t = void(WINAPI*)(GLuint, GLenum, GLint, GLint, GLint, GLint, GLuint, GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei,
                                           GLsizei);
inline glCopyImageSubData_t glCopyImageSubData = nullptr;
// GL 4.5 or its extensions, optional (null without them): a texture that is drawn to may be read, each pixel by itself.
using glTextureBarrier_t = void(WINAPI*)();
inline glTextureBarrier_t glTextureBarrier = nullptr;
constexpr GLenum UNSIGNED_INT = 0x1405, STATIC_DRAW = 0x88E4, TEXTURE_INTERNAL_FORMAT = 0x1003, DEPTH_STENCIL = 0x84F9,
                 UNSIGNED_INT_24_8 = 0x84FA, FLOAT_32_UNSIGNED_INT_24_8_REV = 0x8DAD, DEPTH24_STENCIL8 = 0x88F0, DEPTH32F_STENCIL8 = 0x8CAD;

// Where a uniform is. Names are literals: each is asked for once, the driver is slow to answer.
inline GLint uniform_at(GLuint program, const char* name)
{
    struct Known {
        GLuint program;
        const char* name;
        GLint at;
    };
    static std::vector<Known> known[64];
    std::vector<Known>& some = known[(reinterpret_cast<uintptr_t>(name) >> 3 ^ program) & 63];
    for (const Known& k : some)
        if (k.program == program && k.name == name) return k.at;
    some.push_back({program, name, glGetUniformLocation(program, name)});
    return some.back().at;
}

inline void* proc(const char* name)
{
    using Get = PROC(WINAPI*)(LPCSTR);
    static HMODULE gl = GetModuleHandleW(L"opengl32.dll");
    static auto get = gl ? reinterpret_cast<Get>(GetProcAddress(gl, "wglGetProcAddress")) : nullptr;
    void* p = get ? reinterpret_cast<void*>(get(name)) : nullptr;
    const auto v = reinterpret_cast<intptr_t>(p);
    if (v >= -1 && v <= 3) p = gl ? reinterpret_cast<void*>(GetProcAddress(gl, name)) : nullptr;
    return p;
}

// Whether the driver has this extension.
inline bool has_extension(const char* name)
{
    using GetStringi = const unsigned char*(WINAPI*)(GLenum, GLuint);
    static const auto text = reinterpret_cast<GetStringi>(proc("glGetStringi"));
    GLint count = 0;
    glGetIntegerv(0x821D /* NUM_EXTENSIONS */, &count);
    for (GLint i = 0; text && i < count; ++i)
        if (const auto* e = reinterpret_cast<const char*>(text(0x1F03 /* EXTENSIONS */, GLuint(i))); e && !std::strcmp(e, name)) return true;
    return false;
}

// Loads every entry point (needs a current context). False (with the first missing name) when one is missing.
inline bool load(const char** missing)
{
    bool ok = true;
#define XMAS_GL_LOAD(ret, name, ...)                                                                                \
    if (void* const p = proc(#name)) name = reinterpret_cast<name##_t>(p);                                          \
    else if (std::exchange(ok, false) && missing) *missing = #name;
    XMAS_GL_FUNCS(XMAS_GL_LOAD)
#undef XMAS_GL_LOAD
    glBindSampler = reinterpret_cast<glBindSampler_t>(proc("glBindSampler"));
    glCopyImageSubData = reinterpret_cast<glCopyImageSubData_t>(proc("glCopyImageSubData"));
    if (ok) {
        GLint major = 0, minor = 0;
        glGetIntegerv(0x821B, &major), glGetIntegerv(0x821C, &minor);
        const char* const barrier = major * 10 + minor >= 45 || has_extension("GL_ARB_texture_barrier") ? "glTextureBarrier"
                                    : has_extension("GL_NV_texture_barrier")                            ? "glTextureBarrierNV"
                                                                                                        : nullptr;
        glTextureBarrier = barrier ? reinterpret_cast<glTextureBarrier_t>(proc(barrier)) : nullptr;
    }
    return ok;
}

// Whether they are there: loaded the first time anything asks with the game's context current. Whatever is drawn first may be any of the hooks
// (a menu whose world has snow falling begins with its roof map), so each asks here before its first call.
inline bool ready(const char** missing = nullptr)
{
    static int state = 0; // 1 all there, -1 one is missing
    static const char* lacks = nullptr;
    if (!state) {
        using Current = HGLRC(WINAPI*)();
        const HMODULE lib = GetModuleHandleW(L"opengl32.dll");
        const auto current = lib ? reinterpret_cast<Current>(GetProcAddress(lib, "wglGetCurrentContext")) : nullptr;
        if (!current || !current()) return false; // (asked again)
        state = load(&lacks) ? 1 : -1;
    }
    if (missing) *missing = lacks;
    return state > 0;
}

// The depth map that is drawn into now (0: none, or not known yet).
inline GLuint depth_map_bound()
{
    GLint framebuffer = 0, name = 0;
    if (!ready()) return 0;
    glGetIntegerv(DRAW_FRAMEBUFFER_BINDING, &framebuffer);
    if (framebuffer > 0) glGetFramebufferAttachmentParameteriv(DRAW_FRAMEBUFFER, DEPTH_ATTACHMENT, ATTACHMENT_OBJECT_NAME, &name);
    return GLuint(name);
}

// A uniform's values. GL writes as many as the uniform has (16 at most: a 4x4 matrix), not as many as the caller wants,
// so they are read into room for 16 and the first N handed out. Unchanged when the program has no such uniform.
constexpr int kUniformMax = 16;
template <int N>
void uniform(GLuint program, GLint location, float (&out)[N])
{
    static_assert(N <= kUniformMax);
    if (location < 0) return;
    float all[kUniformMax] = {};
    glGetUniformfv(program, location, all);
    for (int i = 0; i < N; ++i) out[i] = all[i];
}
template <int N>
void uniform(GLuint program, GLint location, GLint (&out)[N])
{
    static_assert(N <= kUniformMax);
    if (location < 0) return;
    GLint all[kUniformMax] = {};
    glGetUniformiv(program, location, all);
    for (int i = 0; i < N; ++i) out[i] = all[i];
}
} // namespace xmas::gl
