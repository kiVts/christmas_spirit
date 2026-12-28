// Christmas Spirit: which world is played, by the game's own weather objects.
#pragma once
#include <atomic>
#include <cstdint>

namespace xmas {

// The main menu and every world have a weather object of their own (the workbench has the world's). It is known from its first
// tick on, whether it snows there or not: a world known only by its first snow would be taken for one just come to when it
// starts to snow, however long the player has been there, and be white at once.
class WorldNow {
public:
    static constexpr uint64_t kStoodMs = 3000, kOtherMs = 1500;

    void* object() const { return now_.load(std::memory_order_acquire); }
    // The game's thread, once a tick of any of them. True: it is the one that is played.
    bool ticked(void* w, uint64_t ms)
    {
        if (!w) return false;
        void* const ours = object();
        if (w != ours) {
            const uint64_t last = ticked_.load(std::memory_order_relaxed);
            if (ours && (!last || ms - last <= kStoodMs)) return false;
            // The world last seen stands still and another runs (the next one may get the same place in memory).
            now_.store(w, std::memory_order_release);
            if (ours) left_.store(true, std::memory_order_release);
        }
        ticked_.store(ms, std::memory_order_relaxed);
        return true;
    }
    // Its snow is built: it is drawn.
    void built(void* w, uint64_t ms)
    {
        if (now_.exchange(w, std::memory_order_acq_rel) != w) ticked_.store(ms, std::memory_order_relaxed);
    }
    // The drawing thread, once a frame: another one since the last call.
    bool changed(uint64_t ms)
    {
        const bool left = left_.exchange(false, std::memory_order_acq_rel);
        void* const w = object();
        if (!ours_) ours_ = w;
        const bool other = w != ours_ && ms - seen_ > kOtherMs; // (not just for a moment)
        if (left || other) ours_ = w;
        if (w == ours_) seen_ = ms;
        return left || other;
    }

private:
    std::atomic<void*> now_{nullptr};
    std::atomic<uint64_t> ticked_{0};
    std::atomic<bool> left_{false};
    void* ours_ = nullptr; // the drawing thread's
    uint64_t seen_ = 0;
};

} // namespace xmas
