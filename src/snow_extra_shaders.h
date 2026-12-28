// Christmas Spirit: the shaders of everything around the flakes (GLSL 3.30; see snow_extras.h).
//
// Settled snow (kSettleFragment, kTiltFragment) is painted into the game's surface colours and normals before the game
// lights them, so it gets the game's own sun, shadows, headlights and ambient occlusion. Everything about it is fixed to the
// world. The air pass (kGlowFragment at a quarter of the size, kVeilFragment at an eighth, kAirFragment at full size) runs on the lit image, under the
// flakes.
#pragma once
#include "snow_marks.h"
#include "snow_ground.h"
#include "snow_shaders.h"

namespace xmas {

// `world` is the camera in the world: x and z wrapped at 1024 m (a multiple of every pattern's size), y the height above the
// sea. surface_tex (1024 x 1024, tiles): R soft mounds, G grains, B mounds of another kind, A grains of another kind.
// noise_tex (256 x 256): R and G two soft noises for the air.
#define XMAS_SURFACE XMAS_DISTANCE R"(
uniform sampler2D noise_tex;
uniform vec3 world;
uniform vec3 rays[3];         // the line of sight through a place in the picture (see Frame)
uniform vec3 row3;            // view depth of a camera-relative point: dot(row3, p)
vec3 view_dir(vec2 ndc) {
    return normalize(rays[0] * ndc.x + rays[1] * ndc.y + rays[2]);
}
float distance_of(float depth, vec3 dir) { return distance_along(depth, dir, dot(row3, dir)); }
// The shaders that store distances also bend the world down from 500 m on: how far, metres.
float bent_down(vec3 rel) {
    float past = max(length(rel.xz) - 500.0, 0.0);
    return depth_ray == 0 ? 0.0 : past * past * 0.0000022;
}
)"

// Dark grey ground (roads, runways) shows through the snow a little; grass, as dark but green, doesn't. Colours are linear.
#define XMAS_UNDER R"(
float dark_grey(vec3 c) {
    float most = max(c.r, max(c.g, c.b)), least = min(c.r, min(c.g, c.b));
    return (1.0 - smoothstep(0.035, 0.075, most)) * smoothstep(0.15, 0.40, (least + 0.004) / (most + 0.004));
}
)"
// Put in front of kSettleFragment: how the game's surfaces are read (plain or multisampled). A multisampled colour can't be
// read while it is drawn to: the pass for the first samples goes first and leaves how dark the ground is.
constexpr const char* kSettleSingle = "#version 330 core\n#define SURFACE sampler2D\n#define READ(t) texelFetch(t, ivec2(gl_FragCoord.xy), 0)\nuniform sampler2D surface_under;\n" XMAS_UNDER
    "float under() { return dark_grey(READ(surface_under).rgb); }\n";
// The same straight onto the game's surfaces while they are read (a pixel only its own; see Extras::settle_onto).
constexpr const char* kSettleOnto = "#version 330 core\n#define ONTO_GAME\n#define SURFACE sampler2D\n#define READ(t) texelFetch(t, ivec2(gl_FragCoord.xy), 0)\nuniform sampler2D surface_under;\n" XMAS_UNDER
    "float under() { return dark_grey(READ(surface_under).rgb); }\n";
constexpr const char* kSettleSample0 = "#version 330 core\n#define SURFACE sampler2DMS\n#define READ(t) texelFetch(t, ivec2(gl_FragCoord.xy), 0)\n#define ONLY_UNDER\nuniform sampler2DMS surface_under;\n" XMAS_UNDER
    "float under() { return dark_grey(READ(surface_under).rgb); }\n";
constexpr const char* kSettlePerSample = "#version 400 core\n#define SURFACE sampler2DMS\n#define READ(t) texelFetch(t, ivec2(gl_FragCoord.xy), gl_SampleID)\nuniform sampler2D surface_under;\n"
    "float under() { return texelFetch(surface_under, ivec2(gl_FragCoord.xy), 0).r; }\n";

// A full-screen triangle with the line of sight through each place, as kSkyVertex.
constexpr const char* kRayVertex = R"(#version 330 core
out vec3 ray;
uniform vec3 rays[3];
void main() {
    vec2 ndc = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2) * 2.0 - 1.0;
    gl_Position = vec4(ndc, 0.0, 1.0);
    ray = rays[0] * ndc.x + rays[1] * ndc.y + rays[2];
}
)";

constexpr const char* kSettleFragment = XMAS_MARKS XMAS_MAP XMAS_DEPTH XMAS_SURFACE R"(
in vec3 ray;
layout(location = 0) out vec4 out_color;   // over the surface colour, premultiplied
layout(location = 1) out vec4 out_tilt;    // what to add to the normal (see kTiltFragment)
layout(location = 2) out vec4 out_cover;   // snow cover and level open ground
uniform SURFACE surface_depth, surface_normal;
uniform sampler2D surface_tex, map_lay, wide_tracks;
uniform sampler2D map_water;  // water on the ground: depth, ..., wet (as the tracks lie)
uniform int use_water;
uniform vec4 wide_at;         // the camera's place in the wide tracks, where their texture starts
uniform sampler2D distant_tracks; // what is cleared beyond them: 45 cm cells
uniform int use_distant;
uniform vec4 distant_at;
uniform float settled;        // 0..1
uniform int people;
uniform vec4 person[12];      // a ball around each, relative to the camera
uniform vec4 skin[144];       // twelve places on each body
uniform float depth_look;     // how strong mounds and tracks look
uniform float see_through;    // how much dark ground shows
uniform float thin;           // how much of any ground shows through the snow
uniform vec3 to_sun;
uniform float sun_share;      // how much of the light is direct sun
uniform float fine_pixel;     // metres a pixel spans at one metre

// How far below its level top the snow's surface is here, metres: mounds, grains, tracks. deep: how deep the snow lies.
float below(vec2 at, vec2 uv, float lod, float deep) {
    vec4 s = textureLod(surface_tex, at / 4.0, max(lod, 0.0));
    vec2 track = track_at(uv);
    float press = smoothstep(0.05, 0.36, track.r + (s.b - 0.5) * 0.14 * step(0.02, track.r)), ridge = track.g * (1.0 - press);
    float mounds = ((1.0 - s.r) * 0.036 + (1.0 - s.g) * 0.005) * min(deep * 14.0 + 0.15, 1.0);
    // (a print shows even in thin snow; a ridge is lumps piled over the top)
    return mix(mounds, max(deep, 0.045) * 0.95 + mounds * 0.15, press) - smoothstep(0.0, 0.75, ridge) * (0.25 + s.b * 0.9 + s.r * 0.35) * 0.12;
}
// The same where no track is near.
float below_untrodden(vec2 at, float lod, float deep) {
    vec2 s = textureLod(surface_tex, at / 4.0, max(lod, 0.0)).rg;
    return ((1.0 - s.r) * 0.036 + (1.0 - s.g) * 0.005) * min(deep * 14.0 + 0.15, 1.0);
}
// Melted away altogether (1 in both, see kMeltedFragment; a wheel or a plow leaves a trace of snow): bare ground.
float bare_at(vec2 track) { return smoothstep(0.94, 0.985, min(track.r, track.g)); }
// How much of the ground a layer this deep hides.
float hides(float deep) { return smoothstep(0.0, 0.020, deep); }

// A pixel that gets nothing is discarded: it would add nothing to the colour, and the surface is cleared before.
void main() {
    float depth = READ(surface_depth).r;
    if (depth >= 0.9999) discard;
    vec4 nl = READ(surface_normal);
    float dark = under();                                      // (here, with the other surfaces: later on it is slower)
    if (nl.a < 0.25) discard;                                  // lamps, screens, particles: not lit, no snow
    if (marked(nl.a)) discard;                                 // marked while it was drawn: a vehicle
    vec3 n = normalize(nl.xyz);
    if (!(n.y > 0.5)) discard;
    vec3 dir = normalize(ray);
    float dist = distance_of(depth, dir);
    vec3 rel = dir * dist;
    float keep = (1.0 - smoothstep(3000.0, 8000.0, dist)) * smoothstep(0.15, 0.9, world.y + rel.y + bent_down(rel));
    if (keep <= 0.0) discard;

    vec2 slope = clamp(-n.xz / n.y, -2.0, 2.0);              // how the surface rises along x and z
    float steep = length(slope);
    vec2 uv = map_uv(rel);
    float known = in_map(uv), ground = 1.0, open = 1.0, full = 0.07;
    if (known > 0.0) {
        float over = rel.y - ground_at(uv);                   // above what stands here: a vehicle, a crate, a tree
        if (use_movers != 0 && over > 0.02 + steep * 0.05) {  // nothing on what moves (its edges: the places beside it too)
            for (int i = 0; i < 5; ++i) {
                vec2 o = i == 0 ? vec2(0.0) : vec2(i < 3 ? -1.5 : 1.5, (i & 1) == 0 ? -1.5 : 1.5) / 2048.0;
                vec2 m = textureLod(map_movers, uv + o, 0.0).rg;
                float slack = i == 0 ? 0.03 : 0.10;
                if (m.x > -900.0 && rel.y < map_heights.y + m.x + slack && rel.y > map_heights.y - m.y - slack) discard;
            }
        }
        if (ground_at(uv) < -9e4) known = 0.0;                // no ground in the map here (too far below, the sea): as outside it
        else if (abs(over) < 0.3 + steep * 0.12) {            // the ground itself: worked out beforehand
            vec4 lay = textureLod(map_lay, uv, 0.0);
            open = lay.g;
            if (lay.a > 0.5) ground = 0.0;                    // put down on top of tracks: they are under it
            else full = lay.r * 0.3;
        } else if (over < 0.0) {                              // under a roof: snow blows in at its edge only
            ground = 0.0;
            open = textureLod(map_lay, uv, 0.0).b;
            full = 0.05 * open;
        } else {                                              // a tree, or whatever the map doesn't have: open to the sky
            ground = 0.0;
            open = mover_top(uv) > rel.y + 0.4 ? 0.0 : 1.0;
        }
    }
    for (int i = 0; i < people; ++i) {                        // nothing on people (the ground they stand on keeps its own)
        if (distance(rel, person[i].xyz) > person[i].w || abs(rel.y - ground_at(uv)) < 0.05) continue;
        for (int k = 0; k < 12; ++k) if (distance(rel, skin[i * 12 + k].xyz) < 0.26) discard;
    }
    if (known < 1.0) open = mix(far_open(rel, slope), open, known);
    // What is right in front of the eye and neither ground nor vehicle is the player's own hands.
    if (dist < 1.0) {
        if (rel.y > ground_at(uv) + 0.3) keep *= smoothstep(0.35, 1.0, dist);
    }
    if (open <= 0.0 || keep <= 0.0) discard;
    if (known < 1.0 && ground > 0.0) full = mix(depth_in_the_open(uv * MAP_SIZE), full, known);
    float deep = full * settled;

    vec2 at = world.xz + rel.xz;
    float span = dist * fine_pixel, lod = log2(max(span / sqrt(max(-dir.y, 0.08)), 1e-5) * 256.0); // in texels of 4 mm
    // Two samples of the pattern turned against each other and mixed by place: no tile to be seen.
    vec4 one = textureLod(surface_tex, at / 4.0, max(lod, 0.0)), two = textureLod(surface_tex, vec2(0.8 * at.x - 0.6 * at.y, 0.6 * at.x + 0.8 * at.y) / 6.4 + 0.37, max(lod - 0.7, 0.0));
    float turn = texture(noise_tex, at / 16.0).g;
    vec4 grain = mix(one, two, smoothstep(0.40, 0.60, turn));
    float side_on = smoothstep(0.5, 1.0, steep);
    if (side_on > 0.0) {                                      // on steep slopes seen from the side: from above it would be smeared
        vec2 wall = abs(n.x) > abs(n.z) ? vec2(world.z + rel.z, world.y + rel.y) : vec2(world.x + rel.x, world.y + rel.y);
        one = mix(one, textureLod(surface_tex, wall / 4.0 + 0.19, max(lod, 0.0)), side_on);
        grain = mix(grain, one, side_on);
    }

    // Depth in the surface: the line of sight goes on below the snow's top until it meets mounds or the floor of a track.
    float relief = ground * depth_look * (1.0 - smoothstep(0.6, 1.1, steep)) * smoothstep(0.03, 0.14, -dir.y) * (1.0 - smoothstep(12.0, 20.0, dist)), press = 0.0, shade = 1.0, low = 0.0;
    vec2 tilt = vec2(0.0);
    float track = ground * known;
    if (relief > 0.0) {
        vec2 slide = dir.xz / -dir.y;
        // Long steps over untouched snow, short ones where a track crosses the line of sight.
        float reach = max(deep, 0.045) * 0.95 + 0.01;
        vec2 far_uv = slide * reach / MAP_SIZE;
        vec2 t0 = track_at(uv), t1 = track_at(uv + far_uv * 0.5), t2 = track_at(uv + far_uv);
        bool tracked = max(max(t0.r + t0.g, t1.r + t1.g), t2.r + t2.g) > 0.01;
        if (!tracked) reach = min(reach, 0.045);
        float layer = reach / (tracked ? 8.0 : 3.0), z = 0.0, d, last;
        if (tracked) {
            d = last = below(at, uv, lod, deep);
            for (int i = 0; i < 8 && z < d; ++i) {
                last = d;
                z += layer;
                d = below(at + slide * z, uv + slide * z / MAP_SIZE, lod, deep);
            }
            for (int i = 0; i < 3 && z >= d; ++i) {           // closer to where a track's wall really is
                float half_way = z - layer * 0.5, h = below(at + slide * half_way, uv + slide * half_way / MAP_SIZE, lod, deep);
                layer *= 0.5;
                if (half_way >= h) z = half_way, d = h;
                else last = h;
            }
        } else {
            d = last = below_untrodden(at, lod, deep);
            for (int i = 0; i < 3 && z < d; ++i) {
                last = d;
                z += layer;
                d = below_untrodden(at + slide * z, lod, deep);
            }
        }
        float back = clamp((z - d) / max((z - d) + (last - z + layer), 1e-5), 0.0, 1.0);
        z = max(z - layer * back, 0.0) * relief;
        at += slide * z;
        uv += slide * z / MAP_SIZE;
        float e = max(0.010, span * 1.2);
        if (tracked) {
            low = below(at, uv, lod, deep);
            tilt = vec2(below(at + vec2(e, 0.0), uv + vec2(e, 0.0) / MAP_SIZE, lod, deep), below(at + vec2(0.0, e), uv + vec2(0.0, e) / MAP_SIZE, lod, deep)) - low;
        } else {
            low = below_untrodden(at, lod, deep);
            tilt = vec2(below_untrodden(at + vec2(e, 0.0), lod, deep), below_untrodden(at + vec2(0.0, e), lod, deep)) - low;
        }
        tilt /= e;
        tilt = tilt / (1.0 + length(tilt) * 0.5) * 0.85 * relief;
        // Walls of tracks and mounds keep the sun off what is behind them.
        if (tracked && sun_share > 0.02 && to_sun.y > 0.03) {
            vec2 toward = to_sun.xz / max(to_sun.y, 0.12);
            float block = 0.0;
            for (int i = 1; i <= 3; ++i) {
                float up = low * float(i) / 3.5;
                block = max(block, (low - up) - below(at + toward * up, uv + toward * up / MAP_SIZE, lod, deep));
            }
            shade = 1.0 - clamp(block * 90.0, 0.0, 1.0) * 0.6 * sun_share * relief;
        }
        shade *= 1.0 - clamp(low / 0.07, 0.0, 1.0) * (tracked ? 0.46 : 0.32) * relief;
    }
    if (ground * known > 0.5 && dist < 60.0) {
        // Drifts swell and fall off.
        float e = 0.16;
        vec2 rise = vec2(textureLod(map_lay, uv + vec2(e, 0.0) / MAP_SIZE, 0.0).r - textureLod(map_lay, uv - vec2(e, 0.0) / MAP_SIZE, 0.0).r,
                         textureLod(map_lay, uv + vec2(0.0, e) / MAP_SIZE, 0.0).r - textureLod(map_lay, uv - vec2(0.0, e) / MAP_SIZE, 0.0).r) * 0.3 / (2.0 * e);
        tilt -= rise * settled * 2.2 * (1.0 - smoothstep(35.0, 60.0, dist));
    }
)" R"(    // Beyond the sharp tracks the wide ones go on. (In two strings: one alone can't be as long.)
    vec2 track_here = track > 0.0 ? track_at(uv) : vec2(0.0);
    float raw = track_here.r * track, distant = 0.0;         // distant: how far it is the distant tracks' (they have only what is a lane)
    if (ground > 0.0 && known < 1.0) {
        vec2 w = wide_at.xy + rel.xz / 458.752;
        vec2 edge = abs(w - 0.5);
        float most = max(edge.x, edge.y);
        if (most < 0.45) raw += (1.0 - known) * textureLod(wide_tracks, w + wide_at.zw, 0.0).r * (1.0 - smoothstep(0.42, 0.45, most));
        if (most > 0.42 && use_distant != 0) {
            vec2 d = distant_at.xy + rel.xz / 1835.008;
            edge = abs(d - 0.5);
            float out_ = max(edge.x, edge.y);
            distant = smoothstep(0.42, 0.45, most);
            if (out_ < 0.47) raw += (1.0 - known) * textureLod(distant_tracks, d + distant_at.zw, 0.0).r * distant * (1.0 - smoothstep(0.44, 0.47, out_));
        }
    }
    press = smoothstep(0.05, 0.36, raw);
    float ridge = track_here.g * track * (1.0 - press);
    float bare = bare_at(track_here) * track;
    vec4 pool = use_water != 0 && track > 0.0 ? textureLod(map_water, uv + map_eye.zw, 0.0) * track : vec4(0.0);

    // What is left of the snow hides the ground or lets it through: deep places turn white first, thin ones last and never
    // quite; a wheel packs it, what is dragged or plows clears it down to a trace.
    float uneven = grain.r * 0.5 + grain.b * 0.3 + grain.g * 0.2 - 0.5, weight = 0.0, left = deep;
    if (raw + ridge > 0.0) {                                  // (untouched snow, most of what is seen, is done with here)
        weight = smoothstep(0.66, 0.86, raw);
        // Where it is as pressed all around, a plow was here and no wheel: a lane. It goes white slowly at first and sooner at the end; by
        // itself a lane half snowed in is as pressed as a wheel's track, and would look as one long before.
        float lane = 0.0;
        if (distant > 0.5) lane = 1.0;
        else if (raw > 0.02 && raw < 0.86) {
            // (in the wide tracks, whose cells are 11 cm: its border comes out soft)
            for (int i = 0; i < 12; ++i) {
                float a = float(i) * 2.3999632, r = 0.55 * sqrt((float(i) + 0.8) / 12.0);
                lane += min(textureLod(wide_tracks, wide_at.xy + (rel.xz + vec2(cos(a), sin(a)) * r) / 458.752 + wide_at.zw, 0.0).r / raw, 1.0);
            }
            lane = smoothstep(0.55, 0.95, lane / 12.0);
        }
        // (of an hour and a quarter's snow on a cleared road hardly any stays, and most of it comes at the end)
        weight = mix(weight, 1.0 - pow(1.0 - clamp((raw - 0.04) / 0.84, 0.0, 1.0), 1.9), lane);
        float patches = textureLod(noise_tex, at.yx / 8.0, max(lod - 3.0, 0.0)).r;
        float film = min(deep, 0.0005 + 0.007 * smoothstep(0.35, 0.85, patches));
        // Wheels roll it flat: a packed layer with the ground showing here and there.
        float flat_snow = min(deep, 0.005 + 0.013 * patches + deep * 0.05);
        float filled = mix(deep * (1.0 - press * 0.72), flat_snow, smoothstep(0.46, 0.58, raw));
        filled = mix(filled, max(deep * (1.0 - smoothstep(0.02, 0.34, raw) * 0.72), flat_snow), lane); // (never less than a moment ago)
        left = mix(filled, film, weight) + ridge * 0.08;
    }
    left = (left + uneven * mix(0.010, 0.007, weight) * min(deep * 60.0, 1.0)) * (1.0 - bare);
    float seen = see_through > 0.0 ? dark * ground : 0.0; // (less where it lies deep, not the same everywhere)
    if (seen > 0.0) seen *= (1.0 - 0.6 * smoothstep(0.06, 0.20, left)) * (0.65 + 0.7 * textureLod(noise_tex, at.yx / 32.0, max(lod - 5.0, 0.0)).r);
    float hold = smoothstep(0.50, 0.72, n.y);
    float cover = hides(left) * hold * keep * smoothstep(0.10, 0.80, open + uneven * 0.3 * (1.0 - open)) * (0.97 - thin);
    vec3 snow = mix(vec3(0.76, 0.80, 0.865), vec3(0.89, 0.905, 0.93), clamp(0.35 + uneven * 0.7 + smoothstep(0.02, 0.09, deep) * 0.35 + (turn - 0.5) * 0.3, 0.0, 1.0));
    // Broken lumps: their sides are darker whatever the light.
    if (ridge > 0.05) snow *= 1.0 - smoothstep(0.05, 0.6, ridge) * (0.10 + 0.26 * smoothstep(0.35, 1.1, length(tilt)) + 0.16 * (1.0 - smoothstep(0.35, 0.65, one.b)));
    snow *= mix(1.0, 0.74, press) * shade * mix(vec3(1.0), vec3(0.93, 0.965, 1.0), 1.0 - shade);
    snow *= mix(vec3(1.0), vec3(0.60, 0.66, 0.72), smoothstep(0.0, 0.004, pool.r)); // soaked
    snow *= 1.0 - min(see_through * seen, 0.9);
    // What shows through thin and packed snow is wet and dirty: bright road paint doesn't shine through tracks. Where the snow
    // was cleared away the ground is bare, only a little damp. (untouched snow that is thin on a steep slope isn't dirt)
    float reach_wet = ground * keep * open * smoothstep(0.002, 0.012, deep) * mix(hold * hold * (1.0 - side_on), 1.0, press) * (1.0 - bare);
    float wet = mix(1.0, mix(0.42, 0.85, weight), reach_wet) * mix(1.0, 0.45, pool.b * bare); // (what melted dries)
    out_color = vec4(snow * cover, 1.0 - (1.0 - cover) * wet);
#ifdef ONLY_UNDER
    out_color = vec4(see_through > 0.0 ? dark : 0.0);
#endif
    // Normals stay no longer than one, however the tilt is rounded: the game's lamps blow up on longer ones.
    bool tilted = dot(tilt * cover, tilt * cover) > 1e-6;
    vec3 leaning = normalize(nl.xyz + vec3(tilt.x, 0.0, tilt.y) * cover);
#ifdef ONTO_GAME
    out_tilt = vec4(tilted ? leaning - nl.xyz : vec3(0.0), 0.0); // (blended as the colour is: alpha 0 adds, 1 replaces)
#else
    out_tilt = tilted ? vec4((floor(clamp(leaning * 0.998 - nl.xyz, -1.0, 1.0) * 511.0 + 0.5) + 512.0) / 1023.0, 1.0) : vec4(0.0);
#endif
    out_cover = vec4(cover * ground, keep * open * ground * smoothstep(0.85, 0.95, n.y), 0.0, 1.0);
}
)";

// The settled snow's colour (premultiplied, worked out by kSettleFragment into a texture of the mod's) over the game's surface
// colour, on the game's own framebuffer.
constexpr const char* kBlendOnFragment = R"(#version 330 core
out vec4 color;
uniform sampler2D snow;
void main() {
    vec4 c = texelFetch(snow, ivec2(gl_FragCoord.xy), 0);
    if (c == vec4(0.0)) discard;
    color = c;
}
)";

// The tilt of mounds and tracks, added to the surface normals: in 1/511, 512 for none; alpha 0 where there is none at all.
constexpr const char* kTiltFragment = R"(#version 330 core
out vec4 out_tilt;
uniform sampler2D tilt;
void main() {
    vec4 t = texelFetch(tilt, ivec2(gl_FragCoord.xy), 0);
    if (t.a == 0.0) discard;
    out_tilt = vec4((floor(t.xyz * 1023.0 + 0.5) - 512.0) / 511.0, 0.0);
}
)";

// How open the air is at a place: 1 outdoors, falling smoothly to 0 under a roof.
#define XMAS_AIR R"(
float open_air(vec3 rel) {
    vec2 uv = map_uv(rel);
    float known = in_map(uv);
    float wide = known < 1.0 ? far_open(rel, vec2(0.0)) : 1.0;
    if (known <= 0.0) return wide;
    float open = 0.0;
    for (int i = 0; i < 4; ++i) {
        vec2 o = vec2(i < 2 ? -0.35 : 0.35, (i & 1) == 0 ? -0.35 : 0.35) / MAP_SIZE;
        open += 1.0 - smoothstep(0.0, 1.5, ground_at(uv + o) - rel.y);
    }
    return mix(wide, open * 0.25, known);
}
)"

// Light of the lamps scattered toward the camera by the snow in the air: along each line of sight, a few samples per
// lamp, packed around the point nearest the lamp. Alpha: the distance the line ends at.
constexpr const char* kGlowFragment = "#version 330 core\n" XMAS_COMMON XMAS_LAMPS XMAS_MAP XMAS_SURFACE XMAS_AIR R"(
in vec2 ndc;
out vec4 out_color;
uniform sampler2D scene_depth;
uniform float thickness;      // share of the light a metre of snowy air scatters
void main() {
    ivec2 size = textureSize(scene_depth, 0);
    vec3 dir = view_dir(ndc);
    float far_end = distance_of(texelFetch(scene_depth, min(ivec2(gl_FragCoord.xy) * 4 + 2, size - 1), 0).r, dir), end = min(far_end, 160.0);
    // Four neighbouring pixels take the samples at four different places; the full-size pass averages exactly those.
    ivec2 cell = ivec2(gl_FragCoord.xy) & 1;
    float jitter = (float(cell.x * 2 + (cell.x ^ cell.y)) + 0.5) * 0.25;
    float outside = open_air(vec3(0.0));                      // in a building only the air outside it glows
    vec3 sum = vec3(0.0);
    for (int i = 0; i < lamp_count; ++i) {
        vec3 to = lamp_pos[i].xyz;
        float range = lamp_pos[i].w, near = dot(to, dir);
        float off = length(to - dir * near);
        if (off >= range) continue;
        float half_chord = sqrt(range * range - off * off);
        float t0 = max(near - half_chord, 0.4), t1 = min(near + half_chord, end);
        if (t1 <= t0) continue;
        off = max(off, 0.12);
        float a0 = atan((t0 - near) / off), a1 = atan((t1 - near) / off);
        const int STEPS = 8;
        for (int s = 0; s < STEPS; ++s) {
            float a = mix(a0, a1, (float(s) + jitter) / float(STEPS)), x = off * tan(a), t = near + x;
            vec3 p = dir * t;
            float weight = (a1 - a0) / float(STEPS) * (off * off + x * x) / off; // metres this sample stands for
            float open = open_air(p), air = mix(open, mix(0.4, 1.0, open), outside);
            sum += min(lamp_at(i, p), vec3(40.0)) * weight * air * exp(-t * fog_density);
        }
    }
    sum = min(sum * thickness * albedo, vec3(8.0));
    if (any(isnan(sum)) || any(isinf(sum))) sum = vec3(0.0);
    out_color = vec4(sum, min(far_end, 30000.0));
}
)";

// The curtains of thicker snow at an eighth of the size: how thick each of the four sheets is along this line of sight
// (they change slowly across the picture). Whether a sheet is in front of what is seen is left to the full-size pass.
constexpr const char* kVeilFragment = "#version 330 core\n" XMAS_COMMON XMAS_LAMPS XMAS_MAP XMAS_SURFACE XMAS_AIR R"(
in vec3 ray;
out vec4 out_color;
uniform float veils;          // strength of the curtains
uniform vec2 veil_drift;      // where the wind has carried them
uniform vec2 wind_dir;        // unit vector (x, z)
void main() {
    vec3 dir = normalize(ray);
    vec4 v;
    for (int i = 0; i < 4; ++i) {
        float t = i == 0 ? 16.0 : i == 1 ? 34.0 : i == 2 ? 68.0 : 125.0;
        vec3 p = dir * t;
        vec2 q = world.xz + p.xz - veil_drift + wind_dir * p.y * 0.45;
        float n = texture(noise_tex, q / 128.0).r * 0.6 + texture(noise_tex, q / 32.0).g * 0.4;
        v[i] = smoothstep(0.46, 0.78, n) * veils * open_air(p);
    }
    out_color = v;
}
)";

// Put in front of it: the lamps' halos and the streams over the ground are left out unless they are on (they are off by default).
constexpr const char* kAirPlain = "#version 330 core\n";
constexpr const char* kAirAll = "#version 330 core\n#define HALOS_AND_STREAMS\n";
constexpr const char* kAirFragment = XMAS_COMMON XMAS_LAMPS XMAS_MAP XMAS_SURFACE XMAS_AIR XMAS_HAZE R"(
in vec3 ray;
out vec4 out_color;
uniform sampler2D scene_depth;
uniform sampler2D surface;    // settled snow: cover, level open ground
uniform sampler2D glow;       // lamps in the snowy air, quarter size
uniform sampler2D veil_tex;   // the curtains' four sheets, an eighth of the size (kVeilFragment)
uniform int use_surface, use_glow;
uniform float veils;          // strength of the curtains
uniform vec2 veil_drift;      // where the wind has carried them
uniform float drifting;       // strength of the snow streams over the ground
uniform vec2 wind_dir;        // unit vector (x, z)
uniform vec2 stream_phase[2]; // per layer: the camera in the stream pattern (along, across the wind)
uniform float glitter;
uniform float fine_pixel;     // metres a pixel spans at one metre

// One layer of streams a little above the ground: long thin wisps that wander sideways.
float streams(vec2 rel_xz, int layer, float scale) {
    vec2 p = vec2(dot(rel_xz, wind_dir), dot(rel_xz, vec2(-wind_dir.y, wind_dir.x)));
    vec2 q = (stream_phase[layer] + p / scale);
    float wander = texture(noise_tex, q * vec2(0.5, 0.5)).g - 0.5;
    float n = texture(noise_tex, vec2(q.x * 0.5, q.y * 6.0 + wander * 1.1)).r * 0.6 +
              texture(noise_tex, vec2(q.x, q.y * 14.0 + wander * 2.4)).g * 0.4;
    float gust = texture(noise_tex, q * vec2(0.25, 0.25) + 0.37).g;
    return smoothstep(0.44, 0.74, n) * smoothstep(0.32, 0.62, gust);
}

void main() {
    vec3 dir = normalize(ray);
    float depth = texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r;
    float dist = distance_of(depth, dir);
    vec3 rel = dir * dist;
    vec3 rgb = vec3(0.0);
    float a = 0.0;
    vec3 white = albedo * (light_ambient + light_moon + light_sun * 0.85);

    // (only the glitter up close and the streams ask for it)
    vec2 cover = use_surface != 0 && depth < 0.9999 && (dist < 28.0 || drifting > 0.0) ? texelFetch(surface, ivec2(gl_FragCoord.xy), 0).rg : vec2(0.0);
#ifdef HALOS_AND_STREAMS
    float ground = cover.g;
    if (ground > 0.02 && drifting > 0.0 && dist < 140.0 && dir.y < -0.004) {
        // Two layers, at 4 and 30 cm: seen from above they slide over each other.
        float lift = -rel.y;
        vec2 low = rel.xz * max(1.0 - 0.04 / max(lift, 0.3), 0.0), high = rel.xz * max(1.0 - 0.30 / max(lift, 0.6), 0.0);
        float s = streams(low, 0, 24.0) * 0.85 + streams(high, 1, 40.0) * 0.6;
        float k = clamp(s * drifting, 0.0, 0.8) * ground * smoothstep(1.0, 4.0, dist) * (1.0 - smoothstep(70.0, 140.0, dist));
        if (k > 0.002) {
            vec3 c = mix(fog_color(dir), white * 1.06 + albedo * lamp_light(rel + vec3(0.0, 0.15, 0.0)), exp(-dist * fog_density));
            rgb = c * k;
            a = k;
        }
    }
#endif
    if (veils > 0.0 && dist > 16.0) {
        // Curtains: sheets of thicker snowfall at four distances, upright and leaning with the wind. Only those wholly in
        // front of what is seen count, so none is cut off by a wall.
        float clear = 1.0;
        vec4 sheet = texture(veil_tex, gl_FragCoord.xy * 0.125 / vec2(textureSize(veil_tex, 0)));
        for (int i = 0; i < 4; ++i) {
            float t = i == 0 ? 16.0 : i == 1 ? 34.0 : i == 2 ? 68.0 : 125.0;
            float in_front = smoothstep(t, t * 1.6, dist);
            if (in_front <= 0.0) break;
            clear *= 1.0 - clamp(sheet[i] * in_front, 0.0, 0.5);
        }
        float k = 1.0 - clear;
        vec3 c = mix(fog_color(dir), white, 0.55);
        rgb = rgb * (1.0 - k) + c * k;
        a += (1.0 - a) * k;
    }
#ifdef HALOS_AND_STREAMS
    if (use_glow != 0) {
        // Up from the quarter size, from neighbours at about this distance: no light over the edge of a building.
        vec2 pos = gl_FragCoord.xy * 0.25 - 0.5;
        ivec2 c = ivec2(floor(pos + 0.5)), last = textureSize(glow, 0) - 1;
        vec3 sum = vec3(0.0);
        float total = 0.0, here = min(dist, 30000.0);
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                ivec2 at = c + ivec2(x, y);
                vec4 g = texelFetch(glow, clamp(at, ivec2(0), last), 0);
                vec2 d = abs(vec2(at) - pos);
                vec2 b = 0.5 * (max(1.0 - abs(d - 0.5), 0.0) + max(1.0 - abs(d + 0.5), 0.0)); // evens out the 2 x 2 sampling
                float w = b.x * b.y * (0.0005 + exp(-abs(g.a - here) / (here * 0.22 + 0.15)));
                sum += g.rgb * w;
                total += w;
            }
        rgb += sum / max(total, 1e-6);
    }
#endif
    if (glitter > 0.0 && cover.r > 0.3 && dist < 28.0) {
        // Glitter: single crystals that flash when they mirror the light into the eye. It scales the light already on the
        // snow (a negative alpha brightens what is there), so shade stays calm and a headlight's beam sparkles.
        vec2 at = world.xz + rel.xz;
        float cell = max(0.012, exp2(ceil(log2(dist * fine_pixel * 1.6 / 0.012))) * 0.012);
        ivec2 id = ivec2(floor(at / cell));
        vec4 h = rnd(uvec4(uint(id.x), uint(id.y), uint(cell * 1000.0), 77u));
        vec2 in_cell = fract(at / cell) - 0.5 - (h.zw - 0.5) * 0.5;
        // The flash changes as the eye moves past the crystal, a few degrees at a time.
        float turn = fract(h.x + dot(dir, normalize(h.yzw - 0.5)) * 5.0);
        float flash = smoothstep(0.965, 1.0, turn) * step(0.86, h.y) * (1.0 - smoothstep(0.25, 0.5, length(in_cell)));
        a -= (1.0 - a) * flash * glitter * 2.5 * smoothstep(0.3, 0.8, cover.r) * (1.0 - smoothstep(12.0, 28.0, dist));
    }
    if (haze_k > 0.0) {                                       // over all of it
        float hz = haze_at(dir, dist);
        if (hz > 0.0) {
            rgb = haze_color(dir) * hz + rgb * (1.0 - hz);
            a = 1.0 - (1.0 - a) * (1.0 - hz);
        }
    }
    if (a == 0.0 && rgb == vec3(0.0)) discard;
    out_color = vec4(rgb, a);
}
)";

} // namespace xmas
