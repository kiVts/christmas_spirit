// Christmas Spirit: what the mod writes into the normals' alpha (the light factor, one for nearly everything) while the game draws a
// vehicle: a hair less than one. The passes after it know by that what is ground, what is a vehicle and what is one of its wheels or a link of its tracks. Far
// enough apart for a surface of eight bits, too little to be seen.
#pragma once

namespace xmas {
constexpr float kVehicleMark = 0.9941f, kWheelMark = 0.985f, kLinkMark = 0.977f; // (the last: of a tank's track)
// GLSL: no snow lies on either; a tyre's snow is only on a wheel, a track's only on its links.
#define XMAS_MARKS R"(
bool marked(float a) { return a > 0.9735 && a < 0.9985; }
bool marked_wheel(float a) { return a > 0.9812 && a < 0.9885; }
bool marked_link(float a) { return a > 0.9735 && a < 0.9812; }
)"
} // namespace xmas
