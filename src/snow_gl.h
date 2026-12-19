// Christmas Spirit: the OpenGL entry points the snow uses (loaded through wglGetProcAddress from the game's context).
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>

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
                 VERTEX_SHADER = 0x8B31, FRAGMENT_SHADER = 0x8B30, COMPILE_STATUS = 0x8B81, LINK_STATUS = 0x8B82,
                 TRIANGLES = 0x0004, BLEND = 0x0BE2, DEPTH_TEST = 0x0B71, CULL_FACE = 0x0B44, SCISSOR_TEST = 0x0C11,
                 STENCIL_TEST = 0x0B90, FRAMEBUFFER_SRGB = 0x8DB9, ONE = 1, ZERO = 0, ONE_MINUS_SRC_ALPHA = 0x0303,
                 FUNC_ADD = 0x8006, CURRENT_PROGRAM = 0x8B8D, VIEWPORT = 0x0BA2, TEXTURE_BINDING_2D = 0x8069,
                 ACTIVE_TEXTURE = 0x84E0, TEXTURE_WIDTH = 0x1000, TEXTURE_HEIGHT = 0x1001, RGBA16F = 0x881A,
                 RGBA = 0x1908, FLOAT_TYPE = 0x1406, DEPTH_COMPONENT32F = 0x8CAC, DEPTH_COMPONENT = 0x1902,
                 TEXTURE_MIN_FILTER = 0x2801, TEXTURE_MAG_FILTER = 0x2800, NEAREST = 0x2600, LINEAR = 0x2601,
                 TEXTURE_WRAP_S = 0x2802, TEXTURE_WRAP_T = 0x2803, CLAMP_TO_EDGE = 0x812F, UNSIGNED_BYTE = 0x1401,
                 R32F = 0x822E, RED = 0x1903, COLOR_ATTACHMENT1 = 0x8CE1, TEXTURE_COMPARE_MODE = 0x884C,
                 TIME_ELAPSED = 0x88BF, QUERY_RESULT = 0x8866, QUERY_RESULT_AVAILABLE = 0x8867,
                 DEPTH_ATTACHMENT = 0x8D00, POINTS = 0x0000, PROGRAM_POINT_SIZE = 0x8642, COLOR_BUFFER_BIT = 0x4000, DEPTH_BUFFER_BIT = 0x0100;

#define XMAS_GL_FUNCS(X)                                                                                            \
    X(void, glGetIntegerv, GLenum, GLint*)                                                                          \
    X(GLboolean, glIsProgram, GLuint)                                                                               \
    X(GLboolean, glIsTexture, GLuint)                                                                               \
    X(void, glGetUniformfv, GLuint, GLint, GLfloat*)                                                                \
    X(void, glGetUniformiv, GLuint, GLint, GLint*)                                                                  \
    X(void, glGetTexLevelParameteriv, GLenum, GLint, GLenum, GLint*)                                                \
    X(void, glGetTexParameteriv, GLenum, GLenum, GLint*)                                                            \
    X(void, glGenTextures, GLsizei, GLuint*)                                                                        \
    X(void, glDeleteTextures, GLsizei, const GLuint*)                                                               \
    X(void, glBindTexture, GLenum, GLuint)                                                                          \
    X(void, glTexImage2D, GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)               \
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
    X(void, glViewport, GLint, GLint, GLsizei, GLsizei)                                                             \
    X(void, glEnable, GLenum)                                                                                       \
    X(void, glDisable, GLenum)                                                                                      \
    X(void, glDepthMask, GLboolean)                                                                                 \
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
    X(void, glGetQueryObjectui64v, GLuint, GLenum, uint64_t*)

#define XMAS_GL_DECL(ret, name, ...) using name##_t = ret(WINAPI*)(__VA_ARGS__); inline name##_t name = nullptr;
XMAS_GL_FUNCS(XMAS_GL_DECL)
#undef XMAS_GL_DECL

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

// Loads every entry point (needs a current context). False (with the first missing name) when one is missing.
inline bool load(const char** missing)
{
    bool ok = true;
#define XMAS_GL_LOAD(ret, name, ...)                                                                                \
    name = reinterpret_cast<name##_t>(proc(#name));                                                                 \
    if (!name && ok) {                                                                                              \
        ok = false;                                                                                                 \
        if (missing) *missing = #name;                                                                              \
    }
    XMAS_GL_FUNCS(XMAS_GL_LOAD)
#undef XMAS_GL_LOAD
    return ok;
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
