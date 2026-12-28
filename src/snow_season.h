// Christmas Spirit: Christmas all year (snow_season.cpp).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace xmas::season {

constexpr uint32_t kChristmas = 2; // in the game's season flags; 1 is Halloween

// Where a world's settings keep the season, read from the game's own look at the date ("December, the 8th or later: Christmas"). 0: not found, or not the only one.
inline uint32_t field(const uint8_t* fn, size_t size)
{
    uint32_t found = 0;
    for (size_t i = 0; i + 17 <= size; ++i) {
        const uint8_t* p = fn + i;
        if (p[0] != 0x83 || p[1] != 0xFA || p[2] != 0x0B || p[3] != 0x75 || p[5] != 0x83 || p[6] != 0xF9 || p[7] != 0x08 || p[8] != 0x7C || p[10] != 0x83 || (p[11] & 0xF8) != 0x88 ||
            p[16] != kChristmas)
            continue;
        uint32_t at;
        memcpy(&at, p + 12, 4);
        if (found || at < 0x40 || at > 0x1000 || at % 4) return 0;
        found = at;
    }
    return found;
}

// The game's own Christmas, by the date of the PC in UTC.
inline bool on_the_calendar(int month_from_0, int day) { return month_from_0 == 11 && day >= 8; }

// The flags with the setting on or off. Halloween is left as it is.
inline uint32_t with(uint32_t flags, bool always, bool calendar) { return always || calendar ? flags | kChristmas : flags & ~kChristmas; }

// Somebody else may see to a Christmas out of season, too: a mod of its own, or the game's file changed. Theirs stays whatever the setting says, and only what was added here is taken away again.
class Ours {
public:
    // The settings as the game, or another mod in its place, has just made them.
    uint32_t made(uint32_t flags, bool always, bool calendar)
    {
        theirs_ = (flags & kChristmas) && !calendar;
        return change(flags, always, calendar);
    }
    // The setting may have changed since.
    uint32_t change(uint32_t flags, bool always, bool calendar)
    {
        if (theirs_) return flags;
        if ((flags & kChristmas) && !calendar && !added_) return theirs_ = true, flags; // put there meanwhile, not by us
        added_ = always && !calendar;
        return with(flags, always, calendar);
    }
    void fresh() { added_ = theirs_ = false; }
    bool theirs() const { return theirs_; }

private:
    bool added_ = false, theirs_ = false;
};

bool install();
void refresh(); // game lane: the setting may have changed

} // namespace xmas::season
