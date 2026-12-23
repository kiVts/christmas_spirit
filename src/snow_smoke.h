#pragma once
// Slipping tyres smoke: nearly black, metres wide. On snow they don't; on a cleared road, under a roof, on a deck they do as
// ever. Each puff is looked at once, where it comes up: one that came up on snow is of no size from then on. The smoke that
// drifts over the snow beside the road stays, and so does everything else about it.
#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>

#include "snow_math.h"

namespace xmas {

struct PuffKind {             // how one kind of them looks, as the game keeps it
    const char* name;         // its file's
    int length, spare, number;
    char more[0x44 - 0x14];
    float starts, ends;       // its size, in metres
    char rest[0x68 - 0x4c];
};
static_assert(sizeof(PuffKind) == 0x68 && offsetof(PuffKind, number) == 0x10 && offsetof(PuffKind, starts) == 0x44);

struct Puff {
    double at[3], before[3];
    float starts, ends;       // times its kind's
    float speed[3];
    float left, lasts;        // 1 as it comes up .. 0 gone; seconds
    char rest[0x60 - 0x4c];
};
static_assert(sizeof(Puff) == 0x60 && offsetof(Puff, starts) == 0x30 && offsetof(Puff, left) == 0x44);

template <class T>
struct PuffRing {             // the oldest first
    T* all;
    uint32_t room, first, count;
};
struct PuffSource {           // a tyre's, an exhaust's
    const PuffKind* kind;
    char more[0x38 - 8];
    PuffRing<Puff> puffs;
};
static_assert(offsetof(PuffSource, puffs) == 0x38 && offsetof(PuffRing<Puff>, count) == 0x10);

// The sources come right after the kinds, however many of those there are: as the game's code has it. 0: not found.
inline uint32_t puff_sources_at(const uint8_t* code, size_t size)
{
    const auto has = [&](uint32_t offset) {
        uint8_t b[4];
        std::memcpy(b, &offset, 4);
        return std::search(code, code + size, b, b + 4) != code + size;
    };
    uint32_t found = 0;
    for (uint32_t kinds = 9; kinds < 400; ++kinds) {
        const uint32_t at = kinds * uint32_t(sizeof(PuffKind));
        if (!has(at) || !has(at + 8) || !has(at + 12) || !has(at + 16)) continue;
        if (found) return 0;
        found = at;
    }
    return found;
}

struct SmokeSeen {
    int on_snow = 0, elsewhere = 0; // (elsewhere: a puff may be counted twice)
};
// puffs: the game's; sources: puff_sources_at(); young: puffs that came up in the last so many seconds are looked at.
// False: it isn't as it was in the game this was made for (nothing more is done then).
inline bool smoke_off_snow(void* puffs, uint32_t sources, double young, bool (*on_snow)(V3), SmokeSeen& seen)
{
    __try {
        constexpr int kTyres = 8;
        const PuffKind* const smoke = static_cast<const PuffKind*>(puffs) + kTyres;
        if (smoke->number != kTyres || smoke->length != 14 || !smoke->name || std::memcmp(smoke->name, "tyre_smoke.xml", 14)) return false;
        const auto& all = *reinterpret_cast<const PuffRing<PuffSource**>*>(static_cast<const uint8_t*>(puffs) + sources);
        if (!all.count) return true;
        if (!all.all || all.count > all.room || all.first >= all.room) return false;
        for (uint32_t i = 0; i < all.count; ++i) {
            PuffSource* const* const held = all.all[(all.first + i) % all.room];
            const PuffSource* const s = held ? *held : nullptr;
            if (!s || s->kind != smoke || !s->puffs.count) continue;
            const PuffRing<Puff>& r = s->puffs;
            if (!r.all || r.count > r.room || r.first >= r.room) return false;
            for (uint32_t k = r.count; k-- > 0;) { // the youngest first
                Puff& p = r.all[(r.first + k) % r.room];
                if ((1.0 - p.left) * p.lasts > young) break;
                if (p.starts == 0 && p.ends == 0) continue;
                if (!on_snow({p.at[0], p.at[1], p.at[2]})) {
                    ++seen.elsewhere;
                    continue;
                }
                p.starts = p.ends = 0;
                ++seen.on_snow;
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace xmas
