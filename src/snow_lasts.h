// Christmas Spirit: whether the game's own snow is still there, by what the game draws and not by the clock.
#pragma once
#include <cstdint>

namespace xmas {

// The game builds its snow once a tick, but draws a picture as often as it can: when its world stands still for a moment (a
// hitch, a slow tick), it goes on drawing the last tick's picture, snow and all, for hundreds of frames without a build. So no
// builds alone doesn't mean that the snow ended. It did when the game leaves it out of its pictures too, or when the last
// tick had no flakes: then what is drawn from the snow's address is something else that got its place (rain, say).
class SnowLasts {
public:
    static constexpr int kFrames = 30; // with neither, before the snow's mesh is forgotten
    static constexpr uint64_t kSnowingMs = 1000;
    static constexpr uint64_t kLongestMs = 60000; // no stop lasts longer without a build: from then on only builds count
    // What ended() is to take for the flakes of the last tick.
    static uint32_t flakes(uint32_t ticked, uint64_t now, uint64_t built_ms) { return now < built_ms + kLongestMs ? ticked : 0; }

    void drawn() { drawn_ = true; }    // the game drew its snow in the frame that is under way
    // Once a frame, after the game's draws. builds: snow builds so far; flakes: what the last tick of any world's weather had
    // (0 as long as none is seen: then only builds count). True: forget the snow's mesh, its address may be another's by now.
    bool ended(uint32_t builds, uint32_t flakes)
    {
        const bool there = builds != seen_ || (drawn_ && flakes > 0);
        seen_ = builds, drawn_ = false;
        if (there) without_ = 0;
        else if (without_ <= kFrames) ++without_;
        return without_ > kFrames;
    }

    // It snows now: by the last build with flakes, or the last picture with them while the world stands still.
    static bool snowing(uint64_t now, uint64_t built_ms, uint64_t drawn_ms) { return now < built_ms + kSnowingMs || now < drawn_ms + kSnowingMs; }

private:
    uint32_t seen_ = 0;
    int without_ = 0;
    bool drawn_ = false;
};

} // namespace xmas
