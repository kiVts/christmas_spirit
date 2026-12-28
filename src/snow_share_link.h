// Christmas Spirit: tracks shared through the server, in the game. A dedicated server keeps everyone's tracks (for its save,
// across restarts); a game hosting keeps them while others are in it; a game that joined sends its own and draws the others'.
// Needs Christmas Spirit on both sides. SWML carries the messages, or Network Fixes where both sides run it (and with a SWML from
// before it did, only Network Fixes); without a way between them each game keeps its own tracks, as alone.
#pragma once
#include "snow_ground.h"
#include "snow_piles.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace xmas::share { struct BladeSeen; }
namespace xmas::link {

// What a SWML that carries mods' messages itself says among its capabilities; one from before never sets it.
constexpr uint64_t kSwmlCarries = 1ull << 7;

// Once, at install. server: this is a dedicated server (it hosts; nothing is drawn). False: nothing is shared (logged).
bool start(bool server);

// The drawing side: the render thread, the main view, every frame (also when no snow lies).
struct Drawing {
    V3 eye;                   // world
    Piles* piles = nullptr;   // what blades pushed aside
    bool weather = false;     // this place has weather: its snow is told (else nothing)
    bool arriving = false;    // just come to this world: what lies here isn't known yet, and not told
    double level = 0;         // Settled::level, 0..1
    double snowfall = 0;      // how hard it snows here now, 0..1
};
// What the host of a shared game says of the snow.
struct HostSays {
    double lying = -1;        // Settled::level (-1: not shared)
    double melt_minutes = 0;  // how long all of it takes to melt there
    bool falls = false;       // a game hosted elsewhere, and it snows where somebody of the others is: they know how much lies
};
// Before GroundMap::frame: sets map.sharing; while shared the host's snow count fills the tracks (refill becomes 0) and the
// host says when everything melted (the map melts).
void before(GroundMap& map, const Drawing& d, double& refill, HostSays& host);
// After GroundMap::frame: what this game pressed goes out, what came in goes into the map (a few tiles a frame).
void after(GroundMap& map, const Drawing& d);
// The note on SWML's version line while tracks could be shared but nothing carries them: a SWML that doesn't itself, and Network
// Fixes isn't running. Null: none.
// shared: start() went well; tracks: this game has snow on the ground that takes tracks.
inline const char* missing_note(bool shared, bool tracks, bool swml_carries, bool network_fixes)
{
    return shared && tracks && !swml_carries && !network_fixes ? "Synced snow needs Network Fixes" : nullptr;
}
// Someone wants to know whose blades are at work (a script of the host's), and: these are.
bool asks_who();
void at_work(const std::vector<share::BladeSeen>& blades);
// Shared now: the host decides when the snow has melted, not this game.
bool sharing();
// A new world here (a game hosting starts afresh).
void world_changed();
// The track_minutes setting (a host fills everyone's tracks at its pace).
void set_track_minutes(double minutes);
// The melt_minutes setting (a host's counts for everyone).
void set_melt_minutes(double minutes);
// The save_snow setting: a dedicated server keeps the snow and the tracks for its next start.
void set_keep(bool keep);

} // namespace xmas::link
