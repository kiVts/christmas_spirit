// Christmas Spirit: the game's light and camera values, read from its shader programs.
#pragma once
#include "snow_gl.h"
#include "snow_math.h"
#include "snow_render.h"

#include <cstdint>
#include <vector>

namespace xmas {

// The game's weather program: the camera matrix and, when it has one, the roof map's. False when the program has no
// camera matrix.
bool read_weather_program(gl::GLuint program, float (&view_proj)[16], float (&weather)[16], bool& has_weather);

// The cameras of the game's rain splash program (bound in every main view, snow or not): this frame's and the roof map's.
// False when one is missing.
bool read_splash_program(gl::GLuint program, float (&view_proj)[16], float (&roof)[16]);

// The game's sun, moon, ambient and fog values, read from its lighting program. Several variants may exist (graphics
// settings): the one whose camera is this view's camera is the one in use.
// The game deletes its programs and makes new ones (a world loads, a graphics setting changes), and a new program can
// get a deleted one's name: programs are kept by name only, and what a name holds is looked up again at every use.
class LightReader {
public:
    using Log = void (*)(const char*);
    explicit LightReader(Log log) : log_(log) {}

    // The light of this frame; false when no light program matches this view's camera. cam_g: the camera in graphics
    // space; now_ms: a millisecond clock.
    bool read(Frame& f, V3 cam_g, bool& underwater, double& camera_height, uint64_t now_ms);

    // The main view's camera this frame from the light pass (its inverse view-projection), for frames the game drew no
    // snow in: the light program whose camera is nearest the last one (within 30 m). False when none.
    bool camera(V3 near_g, double* vp) const;

    // Graphics space minus the world, as of the last read(). False before the first one.
    bool graphics_offset(V3& offset) const
    {
        offset = offset_;
        return has_offset_;
    }

private:
    void scan();

    Log log_;
    std::vector<gl::GLuint> programs_;
    uint64_t scan_ms_ = 0; // last scan (a miss rescans at once, at most 4 times a second)
    bool logged_only_ = false;
    V3 offset_;
    bool has_offset_ = false;
};

} // namespace xmas
