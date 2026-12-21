// Christmas Spirit: the GL state the passes in the middle of the game's own drawing touch, put back on destruction.
#pragma once
#include "snow_gl.h"

namespace xmas {

class SavedState {
public:
    static constexpr int kUnits = 12;
    SavedState()
    {
        using namespace gl;
        glGetIntegerv(CURRENT_PROGRAM, &program_);
        glGetIntegerv(DRAW_FRAMEBUFFER_BINDING, &framebuffer_);
        glGetIntegerv(READ_FRAMEBUFFER_BINDING, &read_framebuffer_);
        glGetIntegerv(VERTEX_ARRAY_BINDING, &vao_);
        glGetIntegerv(ARRAY_BUFFER_BINDING, &array_buffer_);
        glGetIntegerv(PIXEL_PACK_BUFFER_BINDING, &pack_buffer_);
        glGetIntegerv(ACTIVE_TEXTURE, &unit_);
        glGetIntegerv(VIEWPORT, viewport_);
        glGetIntegerv(SCISSOR_BOX, scissor_);
        glGetIntegerv(DEPTH_FUNC, &depth_func_);
        glGetBooleanv(COLOR_WRITEMASK, mask_);
        glGetBooleanv(DEPTH_WRITEMASK, &depth_mask_);
        for (int i = 0; i < 6; ++i) glGetIntegerv(kBlend[i], &blend_[i]);
        for (int i = 0; i < kCapCount; ++i) caps_[i] = glIsEnabled(kCaps[i]);
        for (int i = 0; i < kUnits; ++i) {
            glActiveTexture(TEXTURE0 + i);
            glGetIntegerv(TEXTURE_BINDING_2D, &texture_[i]);
            glGetIntegerv(TEXTURE_BINDING_2D_MULTISAMPLE, &texture_ms_[i]);
            if (glBindSampler) {
                glGetIntegerv(SAMPLER_BINDING, &sampler_[i]);
                if (sampler_[i]) glBindSampler(i, 0);
            }
        }
    }
    ~SavedState()
    {
        using namespace gl;
        for (int i = 0; i < kUnits; ++i) {
            glActiveTexture(TEXTURE0 + i);
            glBindTexture(TEXTURE_2D, texture_[i]);
            glBindTexture(TEXTURE_2D_MULTISAMPLE, texture_ms_[i]);
            if (glBindSampler && sampler_[i]) glBindSampler(i, sampler_[i]);
        }
        glActiveTexture(unit_);
        for (int i = 0; i < kCapCount; ++i) caps_[i] ? glEnable(kCaps[i]) : glDisable(kCaps[i]);
        glBlendFuncSeparate(blend_[0], blend_[1], blend_[2], blend_[3]);
        glBlendEquationSeparate(blend_[4], blend_[5]);
        glColorMask(mask_[0], mask_[1], mask_[2], mask_[3]);
        glDepthMask(depth_mask_);
        glDepthFunc(depth_func_);
        glViewport(viewport_[0], viewport_[1], viewport_[2], viewport_[3]);
        glScissor(scissor_[0], scissor_[1], scissor_[2], scissor_[3]);
        glBindVertexArray(vao_);
        glBindBuffer(ARRAY_BUFFER, array_buffer_);
        glBindBuffer(PIXEL_PACK_BUFFER, pack_buffer_);
        glBindFramebuffer(DRAW_FRAMEBUFFER, framebuffer_);
        glBindFramebuffer(READ_FRAMEBUFFER, read_framebuffer_);
        glUseProgram(program_);
    }
    SavedState(const SavedState&) = delete;
    SavedState& operator=(const SavedState&) = delete;

private:
    static constexpr int kCapCount = 6;
    static constexpr gl::GLenum kBlend[6] = {gl::BLEND_SRC_RGB,   gl::BLEND_DST_RGB,      gl::BLEND_SRC_ALPHA,
                                             gl::BLEND_DST_ALPHA, gl::BLEND_EQUATION_RGB, gl::BLEND_EQUATION_ALPHA};
    static constexpr gl::GLenum kCaps[kCapCount] = {gl::BLEND,        gl::DEPTH_TEST,   gl::CULL_FACE,
                                                    gl::SCISSOR_TEST, gl::STENCIL_TEST, gl::DEPTH_CLAMP};
    gl::GLint program_ = 0, framebuffer_ = 0, read_framebuffer_ = 0, vao_ = 0, array_buffer_ = 0, pack_buffer_ = 0, unit_ = 0,
              viewport_[4] = {}, scissor_[4] = {}, blend_[6] = {}, depth_func_ = 0;
    gl::GLint texture_[kUnits] = {}, texture_ms_[kUnits] = {}, sampler_[kUnits] = {};
    gl::GLboolean mask_[4] = {}, depth_mask_ = 0, caps_[kCapCount] = {};
};

} // namespace xmas
