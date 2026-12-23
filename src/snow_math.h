// Christmas Spirit: CPU side of the snow (no GL, no game): matrices, the camera, the flakes' motion.
//
// The flakes themselves live on the GPU. Each flake is a seed: its place in its shell's box, size, sway, spin and
// tumble come from a hash of its index. Motion is shared per class (kClasses classes, each with its own fall speed and
// wind response): the CPU integrates one offset per class (double precision) and hands the shader that offset minus
// the camera, wrapped into each shell's box. A flake is then at mod(seed + offset + sway, box) around the camera, so
// flakes stay put in the world while the camera moves, the box follows the camera without any flake ever being moved,
// and nothing grows without bound (the offsets wrap at a multiple of every box).
//
// Sway, spin and tumble use whole multiples of 2*pi / kPeriod as angular speeds, so the shader's clock can wrap at
// kPeriod seconds without a jump.
#pragma once
#include <cmath>
#include <cstdint>
#include <utility>

namespace xmas {

inline constexpr int kClasses = 16;
inline constexpr int kShells = 5;          // 0..2 near flakes (quads), 3..4 distant flakes (point sprites)
inline constexpr int kNearShells = 3;
inline constexpr double kPeriod = 256.0;   // shader clock wrap, seconds
inline constexpr double kOffsetWrap = 1400; // multiple of every shell box (10, 28, 70, 140, 280 m)

// Flakes: nested shells around the camera; the outer two are the distant snow, drawn as point sprites. A shell draws
// its flakes between its fade-in and fade-out radii; its box (edge = 2 * fade-out end) is where its flakes wrap, so the
// wrap is always outside the visible sphere.
struct Shell {
    float fade_in0, fade_in1;   // fade-in band (metres; negative: none)
    float fade_out0, fade_out1; // fade-out band
    float box;                  // box edge, metres
    int flakes;                 // flakes at full snowfall and amount 1
};
inline constexpr Shell kShellTable[kShells] = {
    {-2.0f, -1.0f, 4.0f, 5.0f, 10.0f, 17000},
    {4.0f, 5.0f, 12.0f, 14.0f, 28.0f, 62000},
    {12.0f, 14.0f, 30.0f, 35.0f, 70.0f, 70000},
    {30.0f, 35.0f, 60.0f, 70.0f, 140.0f, 90000},
    {60.0f, 70.0f, 120.0f, 140.0f, 280.0f, 120000},
};

// Per class: fall speed factor and wind response. Spread so neighbouring indices (class = index % kClasses) differ.
inline constexpr float kClassFall[kClasses] = {1.00f, 0.62f, 1.38f, 0.81f, 1.17f, 0.70f, 1.49f, 0.93f,
                                               1.06f, 0.66f, 1.27f, 0.87f, 1.43f, 0.75f, 1.11f, 0.98f};
inline constexpr float kClassWind[kClasses] = {0.92f, 1.10f, 0.80f, 1.02f, 0.86f, 1.14f, 0.78f, 0.97f,
                                               1.06f, 0.83f, 1.12f, 0.90f, 0.76f, 1.08f, 0.88f, 1.00f};

struct V3 {
    double x = 0, y = 0, z = 0;
};
// Share of a shell's flakes for a snowfall of 0..1. A gentler curve than the snowfall itself, so light snow still shows; and
// the heavier it snows the denser still, twice as dense at the most.
inline double flakes_at(double amount) { return std::pow(amount, 0.75) * (1 + amount * amount); }

inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline double len(V3 a) { return std::sqrt(dot(a, a)); }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

// How something drawn with a matrix (its first three columns, one after another) stands: three unit vectors at right angles that turn as
// it does, however it is stretched, sheared, mirrored or flattened (parts edited by hand). `of`: which two of its columns they are made
// from, the clearest; the same for the same thing in every frame. `flat`: 3 it has a body, or is a sheet; 1 only a line; 0 nothing.
struct Axes {
    V3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
    int first = 0, second = 1, flat = 0;
};
inline Axes axes_of(const float* m)
{
    Axes a;
    const V3 c[3] = {{m[0], m[1], m[2]}, {m[3], m[4], m[5]}, {m[6], m[7], m[8]}};
    const double size[3] = {len(c[0]), len(c[1]), len(c[2])}, most = std::max({size[0], size[1], size[2]});
    if (!(most > 1e-6) || !std::isfinite(most)) return a;
    constexpr double kGone = 1.3e-3;       // (of the longest; what is edited has whole numbers in it, nothing comes near this)
    while (a.first < 2 && size[a.first] < kGone * most) ++a.first;
    a.x = c[a.first] * (1 / size[a.first]);
    a.flat = 1;
    for (int k = 0; k < 3; ++k) {
        if (k == a.first) continue;
        const V3 off = c[k] - a.x * dot(c[k], a.x);
        if (len(off) < kGone * most) continue;
        a.second = k, a.y = off * (1 / len(off)), a.z = cross(a.x, a.y), a.flat = 3;
        return a;
    }
    // (a line: which way round it is nobody can say; level, then)
    const V3 side = cross({0, 1, 0}, a.x);
    a.y = len(side) > 1e-3 ? side * (1 / len(side)) : V3{0, 0, 1};
    a.y = a.y - a.x * dot(a.y, a.x), a.y = a.y * (1 / len(a.y)), a.z = cross(a.x, a.y);
    return a;
}

inline double wrap(double x, double period)
{
    double r = std::fmod(x, period);
    if (r < 0) r += period;
    if (r >= period) r = 0; // fmod rounding at the top end
    return r;
}

// GL matrices are column-major: element (row r, column c) is m[c * 4 + r].
inline double el(const float* m, int r, int c) { return double(m[c * 4 + r]); }
inline double el(const double* m, int r, int c) { return m[c * 4 + r]; }

// a * b, both column-major 4x4
inline void mul4(const double* a, const double* b, double* out)
{
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) {
            double s = 0;
            for (int k = 0; k < 4; ++k) s += a[k * 4 + r] * b[c * 4 + k];
            out[c * 4 + r] = s;
        }
}
inline void to_double(const float* f, double* d)
{
    for (int i = 0; i < 16; ++i) d[i] = double(f[i]);
}
inline V3 transform_point(const double* m, V3 p, double& w)
{
    w = el(m, 3, 0) * p.x + el(m, 3, 1) * p.y + el(m, 3, 2) * p.z + el(m, 3, 3);
    return {el(m, 0, 0) * p.x + el(m, 0, 1) * p.y + el(m, 0, 2) * p.z + el(m, 0, 3),
            el(m, 1, 0) * p.x + el(m, 1, 1) * p.y + el(m, 1, 2) * p.z + el(m, 1, 3),
            el(m, 2, 0) * p.x + el(m, 2, 1) * p.y + el(m, 2, 2) * p.z + el(m, 2, 3)};
}

// General 4x4 inverse (column-major). False when singular.
inline bool invert4(const double* m, double* out)
{
    double inv[16];
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    const double det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (!(std::fabs(det) > 1e-30)) return false;
    for (int i = 0; i < 16; ++i) out[i] = inv[i] / det;
    return true;
}

// The camera of a perspective view-projection matrix: the one point where clip x, y and w are all zero
// (rows 0, 1 and 3 of vp times (eye, 1)). Holds with a TAA jitter too (it adds a multiple of row 3 to rows 0 and 1).
inline bool solve_eye(const double* vp, V3& eye)
{
    const int rows[3] = {0, 1, 3};
    double a[3][3], b[3];
    for (int i = 0; i < 3; ++i) {
        for (int c = 0; c < 3; ++c) a[i][c] = el(vp, rows[i], c);
        b[i] = -el(vp, rows[i], 3);
    }
    const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                       a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    if (!(std::fabs(det) > 1e-20)) return false;
    auto col = [&](int k) {
        double t[3][3];
        for (int i = 0; i < 3; ++i)
            for (int c = 0; c < 3; ++c) t[i][c] = c == k ? b[i] : a[i][c];
        return t[0][0] * (t[1][1] * t[2][2] - t[1][2] * t[2][1]) - t[0][1] * (t[1][0] * t[2][2] - t[1][2] * t[2][0]) +
               t[0][2] * (t[1][0] * t[2][1] - t[1][1] * t[2][0]);
    };
    eye = {col(0) / det, col(1) / det, col(2) / det};
    return std::isfinite(eye.x) && std::isfinite(eye.y) && std::isfinite(eye.z);
}

// The lines of sight of a perspective view-projection matrix, camera-relative: through the place (x, y) of the picture, -1..1,
// goes out[0..2] * x + out[3..5] * y + out[6..8]. The one point where clip x, y and w are x, y and 1 (its depth isn't asked for).
inline bool sight_lines_of(const double* vp, double (&out)[9])
{
    const int rows[3] = {0, 1, 3};
    double a[3][3];
    for (int i = 0; i < 3; ++i)
        for (int c = 0; c < 3; ++c) a[i][c] = el(vp, rows[i], c);
    const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                       a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    if (!(std::fabs(det) > 1e-20)) return false;
    for (int i = 0; i < 3; ++i) { // column i of the inverse
        const int p = (i + 1) % 3, q = (i + 2) % 3;
        out[i * 3 + 0] = (a[p][1] * a[q][2] - a[p][2] * a[q][1]) / det;
        out[i * 3 + 1] = (a[p][2] * a[q][0] - a[p][0] * a[q][2]) / det;
        out[i * 3 + 2] = (a[p][0] * a[q][1] - a[p][1] * a[q][0]) / det;
    }
    return true;
}

// The renderer's space lies a whole number of kilometres beside the world, the camera within 500 m of its middle on every axis: on the
// way it jumps by one now and then. offset: as it was in the last frame; cam_g: the camera now, in that space; before: where it was in
// the world. The offset of this frame, when the camera would else have jumped by kilometres and with it hardly moved.
inline V3 offset_now(V3 offset, V3 cam_g, V3 before)
{
    constexpr double kGrid = 1000;
    const V3 jumped = cam_g - offset - before;
    const V3 by = {std::round(jumped.x / kGrid) * kGrid, std::round(jumped.y / kGrid) * kGrid, std::round(jumped.z / kGrid) * kGrid};
    if (len(by) == 0 || !(len(jumped - by) < 60)) return offset;
    return offset + by;
}

// An offset that is whole kilometres but for rounding, without the rounding.
inline V3 whole_offset(V3 offset)
{
    const V3 whole = {std::round(offset.x / 1000) * 1000, std::round(offset.y / 1000) * 1000, std::round(offset.z / 1000) * 1000};
    return len(offset - whole) < 0.1 ? whole : offset;
}

// A world matrix that is a plain translation: true with the translation, false for anything else.
inline bool translation_only(const float* m, V3& t)
{
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            if (std::fabs(el(m, r, c) - (r == c ? 1.0 : 0.0)) > 1e-4) return false;
    if (std::fabs(el(m, 3, 0)) > 1e-6 || std::fabs(el(m, 3, 1)) > 1e-6 || std::fabs(el(m, 3, 2)) > 1e-6 ||
        std::fabs(el(m, 3, 3) - 1.0) > 1e-6)
        return false;
    t = {el(m, 0, 3), el(m, 1, 3), el(m, 2, 3)};
    return std::isfinite(t.x) && std::isfinite(t.y) && std::isfinite(t.z);
}

// The motion of every class, integrated in double precision. Wind and fall speeds are in metres per second (world).
struct Motion {
    V3 offset[kClasses];   // accumulated drift of each class, wrapped at kOffsetWrap
    double clock = 0;      // seconds, wrapped at kPeriod

    void step(double dt, V3 wind, double fall)
    {
        for (int c = 0; c < kClasses; ++c) {
            V3 v = wind * kClassWind[c];
            v.y -= fall * kClassFall[c];
            offset[c] = offset[c] + v * dt;
            offset[c] = {wrap(offset[c].x, kOffsetWrap), wrap(offset[c].y, kOffsetWrap), wrap(offset[c].z, kOffsetWrap)};
        }
        clock = wrap(clock + dt, kPeriod);
    }
    // Velocity of a class (for motion streaks).
    static V3 velocity(int c, V3 wind, double fall)
    {
        V3 v = wind * kClassWind[c];
        v.y -= fall * kClassFall[c];
        return v;
    }
    // What the shader adds to a flake's seed in shell `s`: the class's drift minus the camera, wrapped into the box.
    V3 shell_offset(int s, int c, V3 eye) const
    {
        const double box = kShellTable[s].box;
        const V3 d = offset[c] - eye;
        return {wrap(d.x, box), wrap(d.y, box), wrap(d.z, box)};
    }
};

// Each view has a roof map of its own (the player's, and one for what a vehicle's camera shows). Only the player's counts: the
// meshes drawn into it make the snow map. A view draws its roof map, then its snow, and then says by its surfaces whose view it
// is: only then is it known whose roof map the snow was drawn with. Where no snow falls (it may lie: who joins a game after it
// stopped has never seen any fall) the roof map itself tells.
class MainRoof {
public:
    void pass(unsigned roof_map) { passed_ = roof_map; } // it is drawn now
    void snow(unsigned roof_map) { seen_ = roof_map; }
    void surfaces(bool main_view)
    {
        if (const unsigned map = seen_ ? seen_ : passed_; main_view && map) roof_ = map;
        seen_ = passed_ = 0;
    }
    unsigned map() const { return roof_; }

private:
    unsigned passed_ = 0, seen_ = 0, roof_ = 0;
};

// The far map (roofs out to 143 m) is made beside the one in use, an eighth of the meshes a frame, and then takes its place.
// A part gets the shadow maps' meshes of that part (the first part also the roof map's, after clearing), and then the main
// view's glass of that part: the game leaves glass out of its shadow maps (it casts none), and its roof map reaches only
// about 38 m, so the glass the player sees is the only glass further away there is. Glass is drawn after the surfaces, so
// the new map takes the old one's place only once the glass of its last part is in (or a frame went by without glass).
class FarParts {
public:
    static constexpr int kParts = 8;
    static int part_of(unsigned vertices, int first)
    {
        return int((uint64_t(vertices) * 0x9e3779b1u ^ uint64_t(uint32_t(first)) * 0x85ebca77u) >> 16 & (kParts - 1));
    }
    // Whose shadow map meshes to keep for this frame's part; -1: none now.
    int recording() const { return complete_ ? -1 : part_; }
    // The snow map's frame, before anything is drawn: true when the map made last frame takes the old one's place now.
    bool frame()
    {
        drawn_ = -1;
        return std::exchange(complete_, false);
    }
    // The snow map's frame: the part to draw now (-1: none). seen: there were shadow maps this frame.
    int draw(bool seen)
    {
        if (part_ < 0 || complete_ || !seen) return -1;
        drawn_ = part_;
        if (++part_ == kParts) part_ = -1, complete_ = true;
        return drawn_;
    }
    // After the main view's glass: the part whose glass goes in now (-1: none).
    int glass() const { return drawn_; }
    // After that: true when the new map takes the old one's place now.
    bool glass_done()
    {
        drawn_ = -1;
        return std::exchange(complete_, false);
    }
    bool making() const { return part_ >= 0 || complete_; }
    void start() { if (!making()) part_ = 0; }
    void restart() { part_ = 0, drawn_ = -1, complete_ = false; }

private:
    int part_ = 0, drawn_ = -1;
    bool complete_ = false;
};

// The glass the main view draws (after its surfaces, before the frame's picture is done). Another view (a vehicle's camera
// screen) draws glass too, before or after it, between its own surfaces and the next view's.
class MainGlass {
public:
    void surfaces(bool main_view) { taking_ = main_view; }
    bool taking() const { return taking_; }
    void picture() { taking_ = false; } // the main view's picture is done
private:
    bool taking_ = false;
};

} // namespace xmas
