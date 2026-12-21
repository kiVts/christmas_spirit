// Christmas Spirit: steps in snow. A dozen recorded steps, each played a little higher or lower and louder or softer, never
// the same one twice in a row.
#pragma once
#include "snow_math.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace xmas {

// Which step comes next and how it sounds (no audio here).
class StepChoice {
public:
    struct Step {
        int sound = 0;
        float pitch = 1, gain = 1;
    };
    explicit StepChoice(uint32_t seed = 0x5eed) : state_(seed ? seed : 1) {}
    Step next(int sounds);

private:
    uint32_t roll();
    uint32_t state_;
    int last_[3] = {-1, -1, -1};
};

// 4-bit IMA ADPCM, low half first.
std::vector<int16_t> decode_step(const uint8_t* data, uint32_t bytes);

// How loud a step is left and right for a listener (world metres; right: unit vector to the listener's right).
void place_step(V3 step, V3 listener, V3 right, float& left_gain, float& right_gain);

class StepPlayer {
public:
    using Log = void (*)(const char*);
    explicit StepPlayer(Log log);
    ~StepPlayer();
    // Opens the sound device on a thread of its own; steps are silent until it is there.
    void start();
    bool ready() const { return ready_.load(std::memory_order_acquire); }
    void play(float left_gain, float right_gain); // any thread; 1 = a step right beside the listener

private:
    struct Device;
    void open();
    Log log_;
    std::atomic<bool> started_{false}, ready_{false};
    std::mutex lock_;
    std::unique_ptr<Device> device_;
    StepChoice choice_;
};

} // namespace xmas
