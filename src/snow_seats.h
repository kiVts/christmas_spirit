// Christmas Spirit: where the game keeps who sits where, read from the game's own code: the function a script asks which vehicle
// a character sits in, and two of a seat's (the four controls it hands on, and who sits in it as scripts are told).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace xmas::credit {

struct Seats {
    uint32_t objects = 0;
    uint32_t handle = 0;      // object: pointer to a pointer to the character
    uint32_t seat = 0;        // character
    uint32_t vehicle = 0;     // seat: the vehicle's number
    uint32_t player = 0;      // seat: the player's number (16 bits, 0xffff: none)
    uint32_t controls[4] = {}; // seat: floats
    bool known() const { return objects && handle && seat && vehicle && player && controls[0]; }
};

// "48 8b ?? ...": whether the code starts with it. The bytes at each run of four ?? go to `out`, one after another.
inline bool code_is(const uint8_t* code, size_t size, const char* pattern, uint32_t* out = nullptr)
{
    size_t at = 0;
    int wild = 0;
    uint32_t value = 0;
    for (const char* p = pattern; *p;) {
        if (*p == ' ') { ++p; continue; }
        if (at >= size) return false;
        if (*p == '?') {
            value |= uint32_t(code[at]) << (8 * wild);
            if (++wild == 4) {
                if (out) *out++ = value;
                wild = 0, value = 0;
            }
        } else {
            const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
            if (code[at] != uint8_t(digit(p[0]) << 4 | digit(p[1]))) return false;
        }
        p += 2, ++at;
    }
    return true;
}

// Which vehicle a character sits in (this, its number, where to put the answer).
inline bool read_whose(const uint8_t* code, size_t size, Seats& s)
{
    uint32_t v[8] = {};
    if (!code_is(code, size,
                 "48 89 5c 24 08 48 89 74 24 10 48 89 7c 24 18 4c 89 74 24 20 48 8b 41 10 4d 8b f0 44 8b da 44 8b 90 ?? ?? ?? ?? 45 85 d2 74 62 45 33 c9 "
                 "41 83 ea 01 78 59 8b 98 ?? ?? ?? ?? 8b b8 ?? ?? ?? ?? 48 8b b0 ?? ?? ?? ?? 66 66 0f 1f 84 00 00 00 00 00 41 8b c2 41 2b c1 99 2b c2 33 d2 "
                 "d1 f8 45 8d 04 01 42 8d 04 03 f7 f7 48 8b 04 d6 44 39 98 ?? ?? ?? ?? 74 2f 41 8d 48 ff 41 0f 46 ca 41 8d 40 01 44 0f 46 c8 44 8b d1 44 3b c9 "
                 "7e c4 32 c0 48 8b 5c 24 08 48 8b 74 24 10 48 8b 7c 24 18 4c 8b 74 24 20 c3 48 85 c0 74 e4 48 8b 88 ?? ?? ?? ?? 48 85 c9 74 d8 48 8b 01 "
                 "48 85 c0 74 d0 48 8b 88 ?? ?? ?? ?? 48 85 c9 74 c4 8b 81 ?? ?? ?? ?? 41 89 06 b0 01", v)) return false;
    if (v[0] != v[3] + 0x10 || v[1] != v[3] + 0xc || v[2] != v[3] + 8) return false;
    s.objects = v[3], s.handle = v[5], s.seat = v[6], s.vehicle = v[7];
    return true;
}
// A seat's four controls, put aside for the next time.
inline bool read_controls(const uint8_t* code, size_t size, Seats& s)
{
    uint32_t v[8] = {};
    if (!code_is(code, size, "8b 81 ?? ?? ?? ?? 89 81 ?? ?? ?? ?? 8b 81 ?? ?? ?? ?? 89 81 ?? ?? ?? ?? 8b 81 ?? ?? ?? ?? 89 81 ?? ?? ?? ?? 8b 81 ?? ?? ?? ?? 89 81 ?? ?? ?? ?? c3", v)) return false;
    const uint32_t step = v[2] - v[0];
    for (int i = 1; i < 4; ++i) if (v[2 * i] != v[0] + i * step || v[2 * i + 1] != v[1] + 4 * i) return false;
    for (int i = 0; i < 4; ++i) s.controls[i] = v[2 * i];
    return true;
}
// Who sits there: the character's number, and further on the player's.
inline bool read_player(const uint8_t* code, size_t size, Seats& s)
{
    uint32_t character = 0;
    for (size_t i = 0; i < size && i < 0x140; ++i) {
        uint32_t v[2] = {};
        if (!character && code_is(code + i, size - i, "8b 86 ?? ?? ?? ?? ba ff ff ff ff 3b c2", v)) character = v[0];
        else if (character && code_is(code + i, size - i, "0f b7 86 ?? ?? ?? ?? ba ff ff 00 00 66 3b c2", v)) {
            if (character != v[0] + 4) return false;
            s.player = v[0];
            return true;
        }
    }
    return false;
}

// at(slot, size): the code of a class's virtual function (null: no more of them).
template <class Scripts, class Seat>
Seats read_seats(Scripts&& scripts, Seat&& seat)
{
    Seats s;
    size_t size = 0;
    int whose = 0, controls = 0, player = 0; // (each has to be there once)
    for (int i = 0; i < 400; ++i) {
        const uint8_t* const code = scripts(i, size);
        if (!code) break;
        whose += read_whose(code, size, s);
    }
    for (int i = 0; i < 400; ++i) {
        const uint8_t* const code = seat(i, size);
        if (!code) break;
        controls += read_controls(code, size, s), player += read_player(code, size, s);
    }
    return whose == 1 && controls == 1 && player == 1 ? s : Seats{};
}

} // namespace xmas::credit
