// Christmas Spirit: answers that are the same nearly every time, asked for only now and then. Asking OpenGL what its state is makes
// the game's thread wait until the driver has caught up with all it was given: some hundredths of a millisecond each time.
#pragma once
#include <cstdint>
#include <unordered_map>

namespace xmas {

class Usually {
public:
    static constexpr int kSure = 8;      // the same this often in a row: believed
    static constexpr int kAgain = 120;   // believed this many times, then asked again
    static constexpr size_t kMost = 512; // keys; past that all is learned anew

    // The answer for `key`; ask() gives the real one, changing(answer) says whether that one is never to be believed.
    template <typename Ask, typename Changing>
    int operator()(uint64_t key, Ask&& ask, Changing&& changing)
    {
        if (known_.size() >= kMost && !known_.count(key)) known_.clear();
        Known& k = known_[key];
        if (k.same >= kSure && ++k.believed < kAgain) return k.answer;
        const int now = ask();
        ++asked_;
        k.same = changing(now) ? 0 : k.same > 0 && now == k.answer ? (k.same < kSure ? k.same + 1 : kSure) : 1; // (another one: learned anew)
        // (not all of them asked again in the same frame)
        k.believed = k.same >= kSure && !k.spread ? (k.spread = true, int(key * 0x9e3779b97f4a7c15ull >> 40) % kAgain) : 0;
        return k.answer = now;
    }
    void clear() { known_.clear(); }
    uint64_t asked() const { return asked_; } // so far

private:
    struct Known {
        int answer = 0, same = 0, believed = 0;
        bool spread = false;
    };
    std::unordered_map<uint64_t, Known> known_;
    uint64_t asked_ = 0;
};

} // namespace xmas
