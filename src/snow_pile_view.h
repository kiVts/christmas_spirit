// Christmas Spirit: the banks and heaps that lie (snow_piles.h), drawn into the game's surfaces before they are lit.
#pragma once
#include "snow_ground.h"
#include "snow_piles.h"
#include "snow_render.h"

#include <array>
#include <cstdint>
#include <vector>

namespace xmas {

class PileView {
public:
    using Log = void (*)(const char*);
    explicit PileView(Log log) : log_(log) {}
    static constexpr double kNear = 26, kFar = 138; // metres: in 7 cm cells, and as far as they are drawn
    bool init();                                    // once (else with the first pile)
    // What lies around the eye onto the graphics card: what changed, and what came near, a few tiles a frame. The caller keeps a
    // SavedState around both.
    void update(Piles& piles, V3 eye);
    // Into the surfaces: draw buffers 0 colour, 1 normals; the depth is tested and written. lying: how much of all snow lies.
    void draw(const Frame& f, V3 eye, const MapView& map, unsigned noise, float lying);
    bool nothing() const { return shown_.empty(); }
    size_t tiles() const { return shown_.size(); }
    size_t blocks() const { return drawn_; }        // in the last draw
    int parts = 7;                                  // 1 the shade, 2 the banks, 4 the clods (all, but where one is timed alone); 8: what is out of the picture too (for the checks)
    void forget();                                  // another world: nothing of what is there is of use


private:
    struct Slot {
        uint64_t key = 0;
        uint32_t seen = 0;                          // the heights it has
        bool used = false;
        uint64_t blocks = 0, wanted = 0;            // wanted: the last frame it was shown in
        double level = 0, since = -1e9;             // when it was last brought up to date
        std::array<float, 64> middle{}, uneven{};   // Piles::ground_of
        double scale = 1;                           // Piles::Look::scale its heights are for
        float left = 1;                             // ... and how much of them there is now
        std::vector<share::PileStep> steps;
    };
    struct Level {
        int cells, apron, across;                   // a tile's cells here; its neighbours' on each side; slots in a row
        int side() const { return cells + 2 * apron; }
        unsigned texture = 0;
        std::vector<Slot> slots;
    };
    struct Shown {
        const Level* level;
        int slot;
    };
    Slot* slot_for(Level& l, uint64_t key);
    bool bring(Piles& piles, Level& l, Slot& s, uint64_t key, bool all);

    Log log_;
    bool init_ = false, ready_ = false;
    unsigned program_ = 0, clods_ = 0, shade_ = 0, vao_ = 0, corners_ = 0, blocks_tex_ = 0;
    Level near_{Piles::kTile, Piles::kApron, 10, 0, {}}, far_{Piles::kTile / 2, Piles::kApron / 2, 20, 0, {}};
    std::vector<Piles::Look> around_;
    std::vector<Shown> shown_;
    std::vector<float> texels_;
    uint64_t frame_ = 0;
    uint32_t clears_ = 0;                           // Piles::clears() when it was last asked
    double clock_ = 0;
    size_t drawn_ = 0;
};

} // namespace xmas
