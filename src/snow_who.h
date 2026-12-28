// Christmas Spirit: who plowed the snow, in the game: the vehicles and their drivers on a server or a hosting game, and
// swml.christmas_spirit.getPlowed() for its scripts (snow_credit.h works it out).
#pragma once
#include "snow_share_net.h"

#include <array>
#include <cstdint>
#include <vector>

namespace xmas::credit {

bool install_who();
// A script asked, not long ago: else nothing is looked at.
bool wanted();
// A tile of the host's tracks went up by what `from` sent (its cells before and after).
void went_up(uint64_t from, int32_t x, int32_t z, const uint8_t* before, const uint8_t* after);
// Somebody's game sees this blade at work.
void at_work(const share::BladeSeen& blade);
// This game sees blades (each: places along it, x, y, z): whose they are, and where on them. (It has to look at the vehicles for that:
// the first time after a while there are none.)
std::vector<share::BladeSeen> whose(const std::vector<std::vector<std::array<double, 3>>>& blades);

} // namespace xmas::credit
