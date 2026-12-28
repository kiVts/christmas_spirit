# Christmas Spirit

[![Join Discord](https://swml.kivts.net/brand/badges/dark/discord.svg)](https://discord.gg/bX4RzunsxC)
[![Requires SWML](https://swml.kivts.net/brand/badges/dark/requires-swml.svg)](https://github.com/kiVts/swml/releases/latest)
[![SWML website](https://swml.kivts.net/brand/badges/dark/website.svg)](https://swml.kivts.net/)
[![GitHub releases](https://swml.kivts.net/brand/badges/dark/github.svg)](https://github.com/kiVts/christmas_spirit/releases)
[![Support on Buy Me a Coffee](https://swml.kivts.net/brand/badges/dark/coffee.svg)](https://buymeacoffee.com/kivts)

Replaces the game's falling snow with much prettier snow. It mostly changes how snow looks on your screen, and other players don't need it. On a server that runs it too, everyone shares the same tracks and plowed snow.

**Snowflakes:** tens of thousands of small flakes instead of big grey diamonds. Up close they are real crystals (dendrites, stars, plates, needles), further away soft clumps, and in the distance snow keeps falling. Every flake sways, spins and tumbles on its own and drifts with the wind; tumbling flakes catch the sun in short glints, and they streak when you drive or fly fast.

the graphics card draws all of it in one go, which translates to snow being more performant than vanilla.

Amount, flake size, brightness, fall speed, sway, glints, streaks, distant snow, haze and wind can each be changed in the mod's settings; `enabled=0` brings back the game's own snow.

## For server hosts: pay players for plowing

Addon scripts on your server can ask who plowed snow, and how much:

```lua
local ticks = 0

function onTick()
    ticks = ticks + 1
    if ticks % 60 ~= 0 then return end                            -- about once a second
    if not (swml and swml.christmas_spirit) then return end       -- the mod isn't running

    for _, job in pairs(swml.christmas_spirit.getPlowed() or {}) do
        if job.peer_id >= 0 then
            pay(job.peer_id, job.square_metres * 2)               -- your own money function
        end
    end
end
```

`getPlowed()` returns everything plowed since your script last asked. Each entry has:

| Field | Meaning |
| --- | --- |
| `peer_id` | The player driving (-1: nobody) |
| `vehicle_id` | The vehicle they sit in |
| `square_metres` | How much snow the blade cleared |
| `x`, `y`, `z` | Where |

- Every script gets its own full count, so let only one script pay. Within a script, call it in one place.
- Use `pairs`, not `ipairs`. The first call returns an empty table: counting starts there.
- Ask at least every two hours, or counting starts over.
- Only snow pushed away by a blade counts, not tyre tracks or melted snow.
- The server and at least one player near the plow need version 0.3.5 or newer. Without such a player the server can only guess who plowed.
- If a game update breaks it, it returns `nil, "unavailable"`.

To use, install [SWML](https://github.com/kiVts/swml) and add the zip from releases here. I also recommend you install [No Crash Uploads](https://github.com/kiVts/no_crashlog_upload) so you don't upload a crash report with an injected DLL to Geometa (a crash is overwhelmingly likely to be due to one of these mods). Consider other mods as well!

[Editor QOLs](https://github.com/kiVts/editor_qols)
[Rotation Keybinds](https://github.com/kiVts/editor_rotation_rings)
[Performance Mod](https://github.com/kiVts/physics_fixes)
