// Christmas Spirit: Christmas all year.
//
// The game has its Christmas from the 8th to the 31st of December: snow instead of rain everywhere, presents, decorated places, Santa hats. It looks at the date when the main menu is
// built and when a server starts, and keeps the answer in the world's settings. With [snow] always_christmas=1 the answer is always yes. A host and a server hand their season to
// everyone who joins, with this mod or without; a player who has joined keeps the host's, whatever is set here: both have to have the same things standing around.
// A change of the setting counts at once in the main menu; a running world keeps its season.
// Other mods do the same. With one that changes this very function the hook here steps aside, whichever came first, and a Christmas that somebody else has put there is left as it is.
#include "snow_season.h"

#include "game.h"
#include "hooks.h"
#include "log.h"
#include "sdk_v4.hpp"

#include <windows.h>
#include <atomic>
#include <map>
#include <string>
#include <utility>

namespace xmas::season {
namespace {
constexpr uintptr_t kStandard = 0x140294580; // (settings, look at the date): a world's settings back to the standard ones
using Standard_t = void(__fastcall*)(uint8_t* settings, uint64_t date);

Standard_t g_standard = nullptr;
uint32_t g_field = 0;
std::atomic<uint8_t*> g_menu{nullptr}; // the settings while the main menu is there; nothing in a world and on a dedicated server
std::atomic<uint8_t*> g_all{nullptr}; // the settings, always: only looked at
uint32_t g_said = ~0u;
Ours g_ours; // game lane
bool g_wanted = true; // as it was when last looked at (game lane)

bool wanted() { return swml2::boolean(L"snow", L"always_christmas", true); }

void put(uint8_t* settings, bool always, bool made)
{
    SYSTEMTIME t;
    GetSystemTime(&t);
    auto* flags = reinterpret_cast<uint32_t*>(settings + g_field);
    const bool calendar = on_the_calendar(t.wMonth - 1, t.wDay), before = g_ours.theirs();
    const uint32_t now = made ? g_ours.made(*flags, always, calendar) : g_ours.change(*flags, always, calendar);
    if (now != *flags) *flags = now;
    if (g_ours.theirs() && !before) swlog("season: it is Christmas already, by another mod or a changed game: left to that");
}

void __fastcall standard_detour(uint8_t* settings, uint64_t date)
{
    g_standard(settings, date);
    g_all = settings;
    const bool menu = settings && uint8_t(date); // else a world begins, with the season the menu or its host gave it
    g_menu = menu && !dedicated_server() ? settings : nullptr;
    if (!menu) return;
    g_ours.fresh();
    put(settings, wanted(), true);
}

// --- the switch in the game's Settings > General -----------------------------------------------------------------------------
std::map<swml_ui_handle, swml_ui_handle> g_rows; // page -> switch (UI lane)
swml_handle g_watch = 0;

void show(swml_ui_handle row)
{
    const char* const now = wanted() ? "true" : "false";
    char text[8]{};
    uint32_t needed = 0;
    if (swml4::api()->ui_value_get(swml_self(), row, text, sizeof text, &needed) != SWML_OK || strcmp(text, now)) swml4::api()->ui_value_set(swml_self(), row, now);
}

void page(const swml_ui_event* e, void*)
{
    if (e->kind == SWML_UI_UNMOUNT) return void(g_rows.erase(e->root));
    if (e->kind == SWML_UI_MOUNT) {
        if (!g_all) return; // (the hook was never asked: another mod took its place)
        auto desc = swml4::ui::description(SWML_UI_NAMED_TOGGLE, {0, 0, 0, 0, SWML_UI_TOP_LEFT}, wanted() ? "true" : "false"); // the size of the game's own rows
        desc.widget.text = "Always Christmas";
        desc.widget.foreground = 0xffe6e6e6;
        desc.widget.font_size = 1;
        desc.widget.visible = desc.widget.enabled = 1;
        swml_ui_handle row = 0;
        const swml_result r = swml4::ui::append_settings_control(e->root, desc, row);
        if (r == SWML_OK) g_rows[e->root] = row;
        else swlog("season: no switch in the game's settings (%d): it is in the SWML window", int(r));
        return;
    }
    const auto found = g_rows.find(e->root);
    if (found == g_rows.end()) return;
    if (e->kind == SWML_UI_UPDATE) {
        if (swml4::ui::sync_settings_control(e->root, found->second) != SWML_OK) return void(g_rows.erase(found));
        show(found->second); // (changed in the SWML window)
    } else if (e->kind == SWML_UI_CHANGE && e->element == found->second) {
        char text[8]{};
        uint32_t needed = 0;
        if (swml4::api()->ui_value_get(swml_self(), found->second, text, sizeof text, &needed) != SWML_OK) return;
        if (swml4::set("always_christmas", swml_json::Value(!strcmp(text, "true"))) != SWML_OK) show(found->second);
    }
}
} // namespace

bool install()
{
    const uintptr_t fn = game_live(kStandard);
    g_field = fn ? field(reinterpret_cast<const uint8_t*>(fn), 0x260) : 0;
    if (!g_field) {
        swlog("season: off (the game's look at the date isn't as expected): Christmas is the game's own, 8 to 31 December");
        return true;
    }
    if (const HookYield hooked = hook_address_yielding(fn, reinterpret_cast<void*>(&standard_detour), reinterpret_cast<void**>(&g_standard)); hooked != HookYield::hooked) {
        swlog(hooked == HookYield::stepped_aside ? "season: another mod sees to the season: left to it" : "season: off (the game's look at the date couldn't be followed): Christmas is the game's own");
        g_field = 0;
        return true; // the snow has nothing to do with it
    }
    g_wanted = wanted();
    swlog("season: Christmas %s", g_wanted ? "all year" : "from 8 to 31 December, as in the game");
    if (!dedicated_server() && swml3::ui::watch(swml4::ui::general_settings_tab, &page, nullptr, g_watch) != SWML_OK)
        swlog("season: no switch in the game's settings: it is in the SWML window");
    return true;
}

void refresh()
{
    if (const uint8_t* const settings = g_all; settings && g_field) { // for the log: what a joined player got from the host shows here, too
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(settings + g_field);
        if (std::exchange(g_said, flags) != flags)
            swlog("season: %s now%s", flags & kChristmas ? "Christmas" : flags & 1 ? "Halloween" : "none", flags & kChristmas && !g_menu ? " (in this world)" : "");
    }
    const bool now = wanted();
    if (!g_field || now == g_wanted) return;
    g_wanted = now;
    uint8_t* const menu = g_menu;
    if (menu) put(menu, now, false);
    swlog("season: Christmas %s%s", now ? "all year" : "from 8 to 31 December", menu ? "" : ", from the next main menu or start of the server on");
}
} // namespace xmas::season
