// Christmas Spirit: tracks shared through the server, in the game (see snow_share_link.h).
//
// Threads: messages and the send results come on the game lane, as does a task every 50 ms (peers, sending, the host's
// snow, the server's save); the drawing side is the render thread. Everything shared is behind one lock, held briefly:
// tiles are copied out under it and drawn after.
#include "snow_share_link.h"

#include "snow_share_net.h"
#include "snow_share_save.h"
#include "snow_who.h"

#include "game.h"
#include "log.h"
#include "sdk.h"
#include "sdk_v2.hpp"

#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace xmas::link {
namespace {
using namespace share;

constexpr const char* kTopic = "christmas_spirit.tracks";
constexpr const char* kResults = "christmas_spirit.net.result";
constexpr uintptr_t kIsHost = 0x140ceb6ff;     // the game's "this game hosts" flag (as Network Fixes and Physics Fixes read it)
constexpr size_t kInFlight = 64;               // messages of ours the transport may have at once (it has 256 for every mod)
constexpr size_t kInFlightEach = 16;           // ... for each player, where there are more than two
constexpr size_t kSlowEach = 4;                // ... where they don't go out
constexpr uint64_t kSlowMs = 250, kLostMs = 30000; // not gone out for so long: the line is slow; nothing is heard of it any more
constexpr uint64_t kTaskMs = 50;
constexpr double kNear = 230;                  // metres to each side: tiles that can be in the maps (the wide one, a square, reaches 229 m)
constexpr double kWantNear = 96;               // metres: tiles asked for (and their changes followed)
constexpr uint64_t kWantMs = 30000;            // all of them asked for again this often (the host follows each for a minute)
constexpr double kWantMoved = 20;              // ... and after this many metres, those not asked for within kWantMs
constexpr int kPutsPerFrame = 2, kWidesPerFrame = 8;
constexpr int kDistantPerFrame = 6, kDistantFullPerFrame = 1; // into the distant tracks: far forms; full tiles (each has to be made one first)
constexpr uint64_t kDistantLookMs = 300;
constexpr uint64_t kJoinsMs = 15000;           // a game that joined: what is pressed until the host answers is kept for it so long
constexpr size_t kServerStore = 100u << 20;    // a server's store (in files of a few megabytes: Store's parts)

std::mutex g_lock;
bool g_server = false, g_started = false, g_hosting_told = false;
const volatile uint8_t* g_host_flag = nullptr;
std::unordered_map<uint64_t, swml_peer> g_peers; // by our number for them
std::unique_ptr<Host> g_host;
std::unique_ptr<PileClient> g_own_piles;       // a hosting game's own side of the piles
std::unique_ptr<Client> g_client;
uint64_t g_client_host = 0, g_client_ms = 0;    // when it was made
uint32_t g_clients = 0;                        // how many were made
bool g_tell_tracks = false;                    // this game was alone and hosts now: its tracks are to be told
HostSnow g_weather;
uint64_t g_weather_ms = 0;
// What the transport has of ours and hasn't told of yet, by player: when each was given to it (they go out in order).
std::unordered_map<uint64_t, std::deque<uint64_t>> g_on_way;
std::atomic<double> g_track_minutes{150}, g_melt_minutes{15};
std::atomic<bool> g_keep{true}; // a server keeps its snow for the next start (save_snow)
bool g_world_changed = false;
// What the drawing side told (a game hosting counts its own snow too).
SnowState g_own;
uint64_t g_own_ms = 0;
bool g_own_told = false;
// The drawing side's own (render thread, under the lock).
uint32_t g_applied_session = 0;
uint64_t g_applied_filled = 0, g_seen_melts = 0, g_want_ms = 0;
uint32_t g_seen_client = 0;                    // g_clients
uint32_t g_seen_thaws = 0;
V3 g_want_at;
long long g_near_x = 1ll << 40, g_near_z = 0;
// What the last look for tiles to put saw: unchanged (and none left over), there is nothing new to put.
uint64_t g_looked_epoch = ~0ull;
uint32_t g_looked_newest = ~0u, g_looked_wide = ~0u;
const void* g_looked_source = nullptr;
std::vector<std::pair<int32_t, int32_t>> g_near, g_want_list;
// What still goes into the distant tracks (the nearest last), and what the look for it saw.
struct FarAway { int32_t x, z; uint32_t version; bool full; };
std::vector<FarAway> g_far_away;
uint64_t g_far_epoch = ~0ull, g_far_ms = 0;
uint32_t g_far_newest = ~0u, g_far_wide = ~0u;
long long g_far_x = 1ll << 40, g_far_z = 0;
const void* g_far_source = nullptr;
std::unordered_map<uint64_t, uint64_t> g_asked; // tile, when last asked for
// The server's save.
std::wstring g_save_name;
Saving g_saving;
std::atomic<int> g_write_result{0}; // from the writing thread: 1 written, -1 failed (0: nothing new)
// ... of the piles, in files of their own: what each has (PileStore::changes()), and gets.
std::array<uint64_t, PileStore::kFiles> g_piles_file{}, g_piles_written{};
bool g_piles_writing = false;
uint64_t g_piles_ms = 0;
std::atomic<int> g_piles_result{0};
// For the log.
uint64_t g_log_ms = 0;
size_t g_sent_tiles = 0, g_put_tiles = 0, g_put_wides = 0, g_wants = 0, g_frames = 0, g_shared_frames = 0;

uint64_t now_ms() { return GetTickCount64(); }

uint64_t peer_number(const swml_peer& p)
{
    uint64_t h = 1469598103934665603ull;
    for (uint8_t b : p.identity) h = (h ^ b) * 1099511628211ull;
    for (int i = 0; i < 8; ++i) h = (h ^ uint8_t(p.generation >> (8 * i))) * 1099511628211ull;
    return h ? h : 1;
}

uint32_t new_session()
{
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    uint64_t h = uint64_t(c.QuadPart) ^ (uint64_t(GetCurrentProcessId()) << 32) ^ GetTickCount64();
    h ^= h >> 33, h *= 0xff51afd7ed558ccdull, h ^= h >> 33;
    const uint32_t s = uint32_t(h);
    return s ? s : 1;
}

// Under g_lock (game lane or render thread): a message to a peer. False: not now (the transport is full); a peer that is gone
// takes nothing (true: dropped).
// How many of them wait for the transport itself; what waits for one player's slow line says nothing about the others'.
size_t on_way()
{
    const uint64_t now = now_ms();
    size_t n = 0;
    for (const auto& [peer, sent] : g_on_way) n += size_t(sent.end() - std::partition_point(sent.begin(), sent.end(), [&](uint64_t at) { return now >= at + kSlowMs; }));
    return n;
}
// Whether a player takes another one.
bool room_for(uint64_t to)
{
    const auto it = g_on_way.find(to);
    if (it == g_on_way.end() || it->second.empty()) return true;
    const uint64_t waits = now_ms() - std::min(now_ms(), it->second.front());
    if (waits >= kLostMs) return it->second.clear(), true;
    return it->second.size() < (waits >= kSlowMs ? kSlowEach : g_peers.size() < 2 ? kInFlight : g_peers.size() == 2 ? kInFlight / 2 : kInFlightEach);
}
bool send_to(uint64_t to, const std::vector<uint8_t>& m)
{
    const auto it = g_peers.find(to);
    if (it == g_peers.end()) return true;
    if (!room_for(to) || on_way() >= kInFlight) return false;
    swml_handle op = 0;
    const swml_result r = swml2::send(it->second, kTopic, m.data(), uint32_t(m.size()), op);
    if (r == SWML_LIMIT) return false;
    if (r == SWML_OK) g_on_way[to].push_back(now_ms());
    return true;
}

void on_message(const swml_event* e, void*)
{
    if (!e || e->data_size < sizeof(swml_peer) + sizeof(uint32_t)) return;
    const auto* m = static_cast<const swml_network_message*>(e->data);
    if (m->data_size > SWML_NET_MAX_PAYLOAD || e->data_size < offsetof(swml_network_message, data) + m->data_size) return;
    const uint64_t from = peer_number(m->peer);
    std::lock_guard guard(g_lock);
    if (g_host) {
        g_peers.emplace(from, m->peer);
        g_host->receive(from, m->data, m->data_size, now_ms());
    } else if (g_client && from == g_client_host) {
        g_client->receive(m->data, m->data_size);
    }
}

void on_result(const swml_event* e, void*)
{
    if (!e || !e->data || e->data_size < sizeof(swml_network_result)) return;
    swml_network_result r;
    std::memcpy(&r, e->data, sizeof r);
    std::lock_guard guard(g_lock);
    const auto it = g_on_way.find(peer_number(r.peer));
    if (it != g_on_way.end() && !it->second.empty()) it->second.pop_front();
}

// The server's save: one file per save of each server (its folder and save_name), so another save or server never gets
// these tracks. Empty when the server has no save name (a new world each start: tracks for the session only).
std::wstring save_file_name()
{
    int n = 0;
    wchar_t** args = CommandLineToArgvW(GetCommandLineW(), &n);
    std::wstring dir;
    for (int i = 0; args && i + 1 < n; ++i)
        if (!wcscmp(args[i], L"+server_dir")) dir = args[i + 1];
    if (args) LocalFree(args);
    if (dir.empty()) {
        wchar_t appdata[MAX_PATH]{};
        const DWORD got = GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH);
        if (!got || got >= MAX_PATH) return {};
        dir = std::wstring(appdata) + L"\\Stormworks";
    }
    const std::wstring config = dir + L"\\server_config.xml";
    HANDLE f = CreateFileW(config.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    std::string text(64 * 1024, '\0');
    DWORD read = 0;
    const bool ok = ReadFile(f, text.data(), DWORD(text.size()), &read, nullptr) != 0;
    CloseHandle(f);
    if (!ok) return {};
    text.resize(read);
    const size_t data = text.find("<server_data");
    const size_t end = data == std::string::npos ? std::string::npos : text.find('>', data);
    if (end == std::string::npos) return {};
    const std::string tag = text.substr(data, end - data);
    size_t at = tag.find(" save_name=\"");
    if (at == std::string::npos) return {};
    at += 12;
    const size_t close = tag.find('"', at);
    if (close == std::string::npos || close == at) return {};
    const std::string save = tag.substr(at, close - at);
    // (named by a number made from both: any characters in them, and a short name)
    std::wstring key = dir;
    for (auto& c : key) c = wchar_t(towlower(c));
    uint64_t h = 1469598103934665603ull;
    for (wchar_t c : key) h = (h ^ uint16_t(c)) * 1099511628211ull;
    h = (h ^ '|') * 1099511628211ull;
    for (char c : save) h = (h ^ uint8_t(c)) * 1099511628211ull;
    wchar_t name[64];
    swprintf(name, 64, L"tracks-%016llx.bin", static_cast<unsigned long long>(h));
    return name;
}

// The file's bytes from what is kept (on the writing thread: a copy), and what is kept from the file's bytes (false: not
// a file of ours, or damaged; nothing changed).
std::vector<uint8_t> file_bytes(const Store::Part& part, float lying) { return with_snow(lying, Store::bytes_of(part)); }
bool take_file(const std::vector<uint8_t>& bytes, Store& tracks, float& lying, uint32_t part)
{
    const size_t at = snow_of(bytes, lying);
    return tracks.add_from(bytes.data() + at, bytes.size() - at, part);
}

void save_if_due(uint64_t now, bool at_once)
{
    if (g_save_name.empty() || !g_host) return;
    if (const int result = g_write_result.exchange(0)) g_saving.done(result > 0);
    if (!g_keep.load(std::memory_order_relaxed)) return;
    const Store& st = g_host->store();
    const float lying = g_weather.state().lying;
    if (!g_saving.due(st, lying, now, at_once)) return;
    const uint32_t which = g_saving.parts_due(st);
    g_saving.writing(st, lying, now);
    // What changed, as it is now (the store changes on), the files' bytes and checksums off the game's thread (megabytes).
    try {
        std::thread([parts = std::make_shared<const std::vector<Store::Part>>(st.parts(which)), count = st.count(), lying, name = g_save_name] {
            int result = -1;
            try {
                swml_result r = SWML_OK;
                size_t written = 0;
                for (auto part = parts->rbegin(); part != parts->rend() && r == SWML_OK; ++part) { // (the first one last)
                    const std::vector<uint8_t> bytes = file_bytes(*part, lying);
                    r = swml2::write(part_name(name, part->number).c_str(), bytes.data(), uint32_t(bytes.size()));
                    written += bytes.size();
                }
                if (r == SWML_OK) result = 1, swlog("snow tracks: %zu tiles saved (%zu KB in %zu of its files)", count, written / 1024, parts->size());
                else swlog("snow tracks: couldn't save the tracks (%d): trying again in a minute", int(r));
            } catch (const std::exception&) {
                swlog("snow tracks: couldn't save the tracks (no memory for it): trying again in a minute");
            }
            g_write_result = result;
        }).detach();
    } catch (const std::exception&) { // (no thread, or no memory for the copy)
        g_saving.done(false);
    }
}

// "tracks-1.bin" -> "piles-1.p07.bin"
std::wstring piles_name(uint32_t file) { return part_name(L"piles" + g_save_name.substr(6), file); }

void save_piles_if_due(uint64_t now, bool at_once)
{
    if (g_save_name.empty() || !g_host) return;
    if (const int result = g_piles_result.exchange(0)) {
        if (result > 0) g_piles_file = g_piles_written;
        g_piles_writing = false;
    }
    if (g_piles_writing || !g_keep.load(std::memory_order_relaxed) || (!at_once && now - g_piles_ms < Saving::kEveryMs)) return;
    PileStore& st = g_host->piles();
    auto files = std::make_shared<std::vector<PileStore::File>>();
    g_piles_written = g_piles_file;
    for (uint32_t f = 0; f < PileStore::kFiles; ++f)
        if (st.changes(f) != g_piles_file[f]) files->push_back(st.file(f, g_host->store().filled())), g_piles_written[f] = st.changes(f);
    if (files->empty()) return;
    g_piles_ms = now, g_piles_writing = true;
    try {
        std::thread([files, count = st.count()] {
            int result = -1;
            try {
                swml_result r = SWML_OK;
                size_t written = 0;
                for (auto f = files->begin(); f != files->end() && r == SWML_OK; ++f) {
                    const uint32_t number = f->number;
                    const std::vector<uint8_t> bytes = PileStore::file_bytes(std::move(*f));
                    r = swml2::write(piles_name(number).c_str(), bytes.data(), uint32_t(bytes.size()));
                    written += bytes.size();
                }
                if (r == SWML_OK) result = 1, swlog("snow piles: %zu tiles saved (%zu KB in %zu of their files)", count, (written + 1023) / 1024, files->size());
                else swlog("snow piles: couldn't save them (%d): trying again in a minute", int(r));
            } catch (const std::exception&) {
                swlog("snow piles: couldn't save them (no memory for it): trying again in a minute");
            }
            g_piles_result = result;
        }).detach();
    } catch (const std::exception&) {
        g_piles_writing = false;
    }
}

// The piles of this save, at the start, after its tracks. (One that can't be read or used is written over by the next: the
// tracks are what the snow is about.) keep: else what is there goes.
void open_piles(bool keep)
{
    std::vector<uint8_t> bytes;
    size_t bad = 0, had = 0;
    uint64_t filled = g_host->store().filled();
    for (uint32_t f = 0; f < PileStore::kFiles; ++f) {
        swml_result r = SWML_OK;
        for (int i = 0; i < 5; ++i) {              // (another program may have it open for a moment)
            if (i) Sleep(100);
            if ((r = swml2::read(piles_name(f).c_str(), bytes)) != SWML_IO_ERROR) break;
        }
        if (r != SWML_OK) { bad += r != SWML_NOT_FOUND; continue; }
        if (!keep) {
            const std::vector<uint8_t> nothing = PileStore::file_bytes({f, 0, 0, {}});
            if (bytes != nothing) swml2::write(piles_name(f).c_str(), nothing.data(), uint32_t(nothing.size()));
        } else if (g_host->piles().add_file(bytes.data(), bytes.size(), f, filled)) {
            ++had;
        } else {
            ++bad, swml2::write((piles_name(f) + L".unreadable").c_str(), bytes.data(), uint32_t(bytes.size()));
        }
    }
    if (!keep) return;
    g_host->store().set_filled(filled);
    for (uint32_t f = 0; f < PileStore::kFiles; ++f) g_piles_file[f] = g_host->piles().changes(f);
    if (had) swlog("snow piles: %zu tiles of pushed snow kept from before", g_host->piles().count());
    if (bad) swlog("snow piles: %zu of their files can't be used: starting without what was in them", bad);
}

// The file of this save, at the start. False: this run saves nothing (its tracks last until the server stops).
bool open_kept(Store& tracks)
{
    int result = SWML_OK;
    float lying = 0, part_lying = 0;
    uint32_t part = 0;
    std::wstring file = g_save_name;
    const auto open_one = [&] { return open_file(
        [&](std::vector<uint8_t>& bytes) {
            for (int i = 0; i < 5; ++i) { // (another program may have it open for a moment)
                if (i) Sleep(100);
                result = swml2::read(file.c_str(), bytes);
                if (result != SWML_IO_ERROR) break;
            }
            return result == SWML_OK ? FileRead::ok : result == SWML_NOT_FOUND ? FileRead::missing : FileRead::failed;
        },
        [&](const std::vector<uint8_t>& bytes) { return take_file(bytes, tracks, part ? part_lying : lying, part); },
        [&](const std::vector<uint8_t>& bytes) {
            result = swml2::write((file + L".unreadable").c_str(), bytes.data(), uint32_t(bytes.size()));
            return result == SWML_OK;
        }); };
    const Opened opened = open_one();
    const wchar_t* name = g_save_name.c_str();
    for (part = 1; part < kParts && opened != Opened::left; ++part) {
        file = part_name(g_save_name, part);
        const Opened more = open_one();
        if (more == Opened::set_aside) swlog("snow tracks: a part of the kept tracks (%ls) can't be used: now in %ls.unreadable, starting without it", file.c_str(), file.c_str());
        if (more == Opened::left) {
            swlog("snow tracks: a part of the kept tracks (%ls) can't be read (%d): the files stay as they are, this run's tracks last until the server stops", file.c_str(), result);
            g_weather.lies(lying);
            return false;
        }
    }
    if (opened == Opened::none) swlog("snow tracks: no tracks kept for this save yet (%ls)", name);
    if (opened == Opened::taken) {
        g_saving.holds(tracks, lying);
        g_weather.lies(lying);
        swlog("snow tracks: %zu tiles of tracks kept from before, %.0f %% of the full snow lying (%ls)", tracks.count(), double(lying) * 100, name);
    }
    if (opened == Opened::set_aside) swlog("snow tracks: the kept tracks (%ls) can't be used: now in %ls.unreadable, starting without them", name, name);
    if (opened == Opened::left) swlog("snow tracks: the kept tracks (%ls) can't be read (%d): the file stays as it is, this run's tracks last until the server stops", name, result);
    return opened != Opened::left;
}

// save_snow is off: this start is without what an earlier run kept, and so is every one after it.
void forget_kept()
{
    std::vector<uint8_t> bytes;
    const std::vector<uint8_t> nothing = file_bytes(Store{}.parts(1)[0], 0);
    for (uint32_t part = 0; part < kParts; ++part) {
        const std::wstring name = part_name(g_save_name, part);
        if (swml2::read(name.c_str(), bytes) == SWML_OK && bytes != nothing) swml2::write(name.c_str(), nothing.data(), uint32_t(nothing.size()));
    }
    swlog("snow tracks: starting without the snow of the last run, and not keeping this one's (save_snow=0 in the settings)");
}

void log_counts(uint64_t now)
{
    if (now - g_log_ms < 60000) return;
    g_log_ms = now;
    if (g_host) {
        const Counts& c = g_host->counts();
        swlog("snow tracks: host, %zu players, %zu tiles (%zu KB), snow count %llu, lying %.2f, snowfall %.2f, thaws %u, filled in after %.0f min, melts in %.0f min; in %llu (%llu KB), "
              "out %llu (%llu KB; %llu whole tiles, %llu far forms, %llu again), refused %llu, over a player's limit %llu, dropped %llu, not queued %llu",
              g_host->peers(), g_host->store().count(), g_host->store().bytes() / 1024, static_cast<unsigned long long>(g_host->store().filled()),
              double(g_weather.state().lying), double(g_weather.state().cover), g_weather.state().thaws, g_track_minutes.load(std::memory_order_relaxed), g_melt_minutes.load(std::memory_order_relaxed),
              static_cast<unsigned long long>(c.in),
              static_cast<unsigned long long>(c.bytes_in / 1024), static_cast<unsigned long long>(c.out), static_cast<unsigned long long>(c.bytes_out / 1024),
              static_cast<unsigned long long>(c.tiles), static_cast<unsigned long long>(c.wides), static_cast<unsigned long long>(c.again), static_cast<unsigned long long>(c.refused), static_cast<unsigned long long>(c.limited), static_cast<unsigned long long>(c.dropped), static_cast<unsigned long long>(c.queued_away));
        if (g_host->piles().count()) swlog("snow piles: %zu tiles (%zu KB)", g_host->piles().count(), g_host->piles().bytes() / 1024);
    } else if (g_client) {
        const Counts& c = g_client->counts();
        swlog("snow tracks: %s, %zu tiles here (%zu KB), snow count %llu; in %llu (%llu KB), out %llu (%llu KB), refused %llu, dropped %llu, "
              "not queued %llu; %s, %zu far forms here; %zu tiles of ours read back, %zu put in, %zu far; %zu asks, %zu KB waiting, %u at the transport; %zu of %zu frames shared",
              g_client->joined() ? "joined" : "asking the host", g_client->received().count(), g_client->received().bytes() / 1024,
              static_cast<unsigned long long>(g_client->received().filled()), static_cast<unsigned long long>(c.in), static_cast<unsigned long long>(c.bytes_in / 1024),
              static_cast<unsigned long long>(c.out), static_cast<unsigned long long>(c.bytes_out / 1024), static_cast<unsigned long long>(c.refused),
              static_cast<unsigned long long>(c.dropped), static_cast<unsigned long long>(c.queued_away), g_client->packs() ? "packed" : "the host is older: not packed", g_client->wides(), g_sent_tiles, g_put_tiles, g_put_wides, g_wants,
              g_client->queued() / 1024, unsigned(on_way()), g_shared_frames, g_frames);
    }
}

void on_task(const swml_event*, void*)
{
    const uint64_t now = now_ms();
    std::vector<swml_peer> peers;
    const bool listed = swml2::peers(peers) == SWML_OK;
    std::lock_guard guard(g_lock);
    if (listed) {
        g_peers.clear();
        for (const swml_peer& p : peers) g_peers.emplace(peer_number(p), p);
        std::erase_if(g_on_way, [](const auto& w) { return !g_peers.count(w.first); });
        if (g_host) g_host->here([](uint64_t peer) { return g_peers.count(peer) != 0; }, now);
    }
    if (g_server && !g_hosting_told) {
        g_hosting_told = true;
        const bool carried = (swml2::api()->capabilities() & kSwmlCarries) || GetModuleHandleW(L"network_fixes.dll");
        swlog(carried ? "snow tracks: hosting: players with Christmas Spirit see each other's tracks"
                      : "snow tracks: hosting, but players can't be reached: this server needs a newer SWML, or Network Fixes");
    }
    if (!g_server) {
        const bool hosting = g_host_flag && *g_host_flag;
        if (hosting) {
            g_client.reset();
            if (g_world_changed) g_host.reset(), g_own_piles.reset();
            if (!g_host && (!g_peers.empty() || credit::wanted())) { // (alone, once a script asks who plows)
                g_host = std::make_unique<Host>(new_session(), &send_to), g_host->room = &room_for;
                g_own_piles = std::make_unique<PileClient>();
                g_own_piles->send = [](PileMail&& m) { return g_host && g_host->from_own(m); };
                g_own_piles->tells_all = true;     // (what was made while this game was alone)
                g_host->own_piles = g_own_piles.get();
                g_weather = HostSnow{}, g_weather_ms = now;
                g_tell_tracks = true;
                swlog("snow tracks: hosting: the tracks of everyone here are shared");
            }
        } else {
            if (g_host) swlog("snow tracks: no longer hosting");
            g_host.reset(), g_own_piles.reset();
            if (g_peers.size() == 1) {
                const uint64_t host = g_peers.begin()->first;
                if (!g_client || g_client_host != host) {
                    g_client = std::make_unique<Client>(host, &send_to), g_client_host = host, g_client_ms = now, ++g_clients;
                    swlog("snow tracks: in a game hosted elsewhere: asking the host to share tracks");
                }
            } else if (g_peers.empty() && g_client) {
                g_client.reset();
                swlog("snow tracks: left the game: tracks are this game's own again");
            }
        }
        g_world_changed = false;
    }
    if (g_host) {
        g_host->store().rose = credit::wanted() ? &credit::went_up : nullptr, g_host->on_who = credit::wanted() ? &credit::at_work : nullptr;
        SnowState most;
        bool told = g_host->told(now, most);
        if (!g_server && g_own_told && now < g_own_ms + Client::kReportMs) // (a game hosting: its own snow counts too, while it draws)
            told = true, most.lying = std::max(most.lying, g_own.lying), most.cover = std::max(most.cover, g_own.cover);
        const double dt = double(now - g_weather_ms) / 1000;
        g_weather_ms = now;
        const uint64_t steps = g_weather.step(dt, told, most, g_track_minutes.load(std::memory_order_relaxed), g_melt_minutes.load(std::memory_order_relaxed));
        if (steps) g_host->store().set_filled(g_host->store().filled() + steps);
        const uint32_t thaws = g_weather.state().thaws;
        g_host->set_snow(g_weather.state(), now);
        if (thaws != g_seen_thaws && g_server) swlog("snow tracks: all the snow melted: the tracks went with it");
        g_host->tick(now);
        if (g_server) save_if_due(now, thaws != g_seen_thaws), save_piles_if_due(now, thaws != g_seen_thaws);
        if (g_server) g_seen_thaws = thaws;
    }
    if (g_client) g_client->tick(now);
    log_counts(now);
}

} // namespace

bool start(bool server)
{
    std::lock_guard guard(g_lock);
    if (g_started) return true;
    g_server = server;
    if (!server) {
        g_host_flag = game_ptr<const volatile uint8_t*>(kIsHost);
        if (!g_host_flag) {
            swlog("snow tracks: not shared (which game hosts isn't known on this build): each game keeps its own");
            return false;
        }
    }
    swml_handle topic = 0, results = 0, task = 0;
    if (!swml2::api() || swml2::on(kTopic, &on_message, nullptr, topic) != SWML_OK || swml2::on(kResults, &on_result, nullptr, results) != SWML_OK ||
        swml2::task(SWML_LANE_GAME, &on_task, nullptr, task, kTaskMs, kTaskMs) != SWML_OK) {
        swml2::cancel(topic), swml2::cancel(results);
        swlog("snow tracks: not shared (the SDK's network or task service isn't here): each game keeps its own");
        return false;
    }
    if (server) {
        g_host = std::make_unique<Host>(new_session(), &send_to, kServerStore), g_host->room = &room_for;
        g_weather_ms = now_ms(), g_saving.start(now_ms()), g_piles_ms = now_ms();
        g_save_name = save_file_name();
        if (g_save_name.empty()) swlog("snow tracks: this server has no save name, so the tracks last until it stops");
        else if (!g_keep.load(std::memory_order_relaxed)) forget_kept(), open_piles(false);
        else if (!open_kept(g_host->store())) g_save_name.clear();
        else open_piles(true);
        // (that it hosts is said when the first task runs: on a server whose game loop mods can't reach, none ever does)
        swlog("snow tracks: waiting for the server's game loop");
    } else {
        swlog("snow tracks: shared in multiplayer (with Christmas Spirit on both sides)");
    }
    g_started = true;
    return true;
}

bool asks_who()
{
    std::lock_guard guard(g_lock);
    return g_host ? credit::wanted() : g_client && g_client->asks_who();
}
void at_work(const std::vector<BladeSeen>& blades)
{
    std::lock_guard guard(g_lock);
    if (g_client) g_client->at_work(blades);
    else if (g_host && credit::wanted()) for (const BladeSeen& b : blades) credit::at_work(b);
}

bool sharing()
{
    std::lock_guard guard(g_lock);
    return g_host || (g_client && g_client->joined());
}

void set_track_minutes(double minutes) { g_track_minutes.store(minutes, std::memory_order_relaxed); }
void set_melt_minutes(double minutes) { g_melt_minutes.store(minutes, std::memory_order_relaxed); }
void set_keep(bool keep) { g_keep.store(keep, std::memory_order_relaxed); }

void world_changed()
{
    std::lock_guard guard(g_lock);
    g_world_changed = true;
    if (g_client) g_client->piles.start_over(); // (what was here of them went with the world)
}

void before(GroundMap& map, const Drawing& d, double& refill, HostSays& host)
{
    host = {};
    std::lock_guard guard(g_lock);
    ++g_frames;
    g_own = SnowState{float(std::clamp(d.level, 0.0, 1.0)), float(std::clamp(d.snowfall, 0.0, 1.0))};
    g_own_told = d.weather, g_own_ms = now_ms();
    if (g_client) d.weather && !d.arriving ? g_client->report(g_own, g_own_ms) : g_client->report_none();
    const bool client = g_client && g_client->joined();
    if (g_seen_client != g_clients) g_seen_client = g_clients, g_seen_melts = 0, g_looked_epoch = g_far_epoch = ~0ull, g_far_away.clear(), map.share_anew(); // (its versions begin anew)
    if (!client && !g_host) {
        map.sharing = g_client && now_ms() - g_client_ms < kJoinsMs;
        return;
    }
    map.sharing = true;
    if (std::exchange(g_tell_tracks, false) && g_host) map.share_all();
    ++g_shared_frames;
    refill = 0; // (the host's count fills them)
    const uint32_t session = client ? g_client->session() : g_host->session();
    const uint64_t filled = client ? g_client->received().filled() : g_host->store().filled();
    if (session != g_applied_session) { // (just joined, or another host: its count starts here)
        g_applied_session = session, g_applied_filled = filled;
        g_seen_melts = g_client ? g_client->melts() : 0;
        g_seen_thaws = g_weather.state().thaws;
        g_want_ms = 0, g_asked.clear();
        g_far_away.clear(), g_far_epoch = ~0ull;
    }
    if (filled > g_applied_filled) {
        const uint64_t steps = std::min<uint64_t>(filled - g_applied_filled, 255);
        map.fill_by(steps), g_applied_filled = filled;
        if (d.piles) d.piles->fall(double(steps));
    }
    if (client) {
        if (g_client->melts() != g_seen_melts) {
            g_seen_melts = g_client->melts();
            map.melt();
            if (d.piles) d.piles->clear();
            swlog("snow tracks: the host says all the snow melted: the tracks went with it");
        }
        host.lying = g_client->snow().lying, host.melt_minutes = g_client->snow().melt_minutes, host.falls = g_client->snow().cover > kFalls;
    } else {
        if (!g_server && g_weather.state().thaws != g_seen_thaws) {
            g_seen_thaws = g_weather.state().thaws;
            map.melt();
            if (d.piles) d.piles->clear();
            swlog("snow tracks: all the snow melted here and with everyone: the tracks went with it");
        }
        host.lying = g_weather.state().lying, host.melt_minutes = g_melt_minutes.load(std::memory_order_relaxed);
    }
}

// Under g_lock. Whether something came since before() that the tracks and piles here have yet to follow (another host's snow, or all of it
// melted): what they still hold is none of this snow's.
static bool behind(bool client)
{
    if (client) return g_client->session() != g_applied_session || g_client->melts() != g_seen_melts;
    return g_host && (g_host->session() != g_applied_session || (!g_server && g_weather.state().thaws != g_seen_thaws));
}

void after(GroundMap& map, const Drawing& d)
{
    std::vector<GroundMap::PressedTile> pressed;
    bool shared = false;
    {
        std::lock_guard guard(g_lock);
        const bool client = g_client && g_client->joined();
        shared = client || g_host;
        if (shared && behind(client)) return;
    }
    if (shared) map.take_pressed(pressed);                       // (not joined yet: they wait)
    struct Put {
        int32_t x, z;
        uint32_t version;
        std::vector<uint8_t> cells;
    };
    std::vector<Put> puts, wides, distant;
    {
        std::lock_guard guard(g_lock);
        const bool client = g_client && g_client->joined();
        if (behind(client)) return;
        if (d.piles) {
            // (a hosting game in a world that just changed: its host starts anew in a moment)
            PileClient* mine = client ? (g_client->takes_piles() ? &g_client->piles : nullptr) : g_host && !g_world_changed ? g_own_piles.get() : nullptr;
            d.piles->giving = mine != nullptr;
            if (mine) {
                if (!client) g_host->own_is_at(int32_t(std::floor(d.eye.x / kTileMetres)), int32_t(std::floor(d.eye.z / kTileMetres)));
                mine->exchange(*d.piles, d.eye, g_applied_filled, now_ms());
            }
        }
        // (nothing of them is wanted here, by the settings: should that change, everything comes anew)
        else if (g_client) g_client->piles.start_over();
        if (!client && !g_host) return;
        Store& source = client ? g_client->received() : g_host->store();
        // This game's own tracks out.
        for (const auto& t : pressed) {
            const uint32_t before = source.version(t.x, t.z);
            if (client) g_client->pressed(t.x, t.z, t.cells.data());
            else g_host->pressed(t.x, t.z, t.cells.data(), now_ms());
            map.shared_is(t.x, t.z, before, source.version(t.x, t.z));
            ++g_sent_tiles;
        }
        // What came in, nearest first.
        const long long ex = (long long)std::floor(d.eye.x / kTileMetres), ez = (long long)std::floor(d.eye.z / kTileMetres);
        const bool moved = ex != g_near_x || ez != g_near_z;
        if (moved) g_near_x = ex, g_near_z = ez, GroundMap::tiles_near(d.eye, kNear, g_near, true);
        if (moved || map.share_epoch() != g_looked_epoch || source.newest() != g_looked_newest || &source != g_looked_source ||
            (client && g_client->newest_wide() != g_looked_wide)) {
            for (const auto& [x, z] : g_near) {
                const uint32_t w = client && int(wides.size()) < kWidesPerFrame ? g_client->wide_version(x, z) : 0;
                if (w && map.wants_wide(x, z, w)) {
                    Put p{x, z, w, std::vector<uint8_t>(kWideBytes)};
                    if (g_client->wide(x, z, p.cells.data())) wides.push_back(std::move(p));
                }
                const uint32_t v = int(puts.size()) < kPutsPerFrame ? source.version(x, z) : 0;
                if (int(puts.size()) >= kPutsPerFrame && int(wides.size()) >= kWidesPerFrame) break;
                if (!v || !map.wants_shared(x, z, v)) continue;
                Put p{x, z, v, std::vector<uint8_t>(kBytes)};
                if (!source.get(x, z, p.cells.data())) continue;
                puts.push_back(std::move(p));
            }
            // (all found: look again only when something changes; some left: next frame)
            if (int(puts.size()) < kPutsPerFrame && int(wides.size()) < kWidesPerFrame) g_looked_epoch = map.share_epoch(), g_looked_newest = source.newest(), g_looked_source = &source, g_looked_wide = client ? g_client->newest_wide() : 0;
            else g_looked_epoch = ~0ull;
        }
        // Far away: the far forms of all that lies beyond the wide tracks.
        if (const uint32_t newest_wide = client ? g_client->newest_wide() : 0; g_far_away.empty() && now_ms() - g_far_ms >= kDistantLookMs &&
            (map.distant_epoch() != g_far_epoch || source.newest() != g_far_newest || newest_wide != g_far_wide || &source != g_far_source || ex != g_far_x || ez != g_far_z)) {
            // (the full tile that is here may be from when this game was there last: what came of it since is in its far form)
            const bool only_tiles = map.distant_epoch() == g_far_epoch && newest_wide == g_far_wide && &source == g_far_source && ex == g_far_x && ez == g_far_z;
            g_far_ms = now_ms(), g_far_epoch = map.distant_epoch(), g_far_newest = source.newest(), g_far_wide = newest_wide, g_far_source = &source, g_far_x = ex, g_far_z = ez;
            source.each([&](int32_t x, int32_t z, uint32_t v) {
                if (client) v = g_client->far_number(x, z);
                if (map.wants_distant(x, z, v)) g_far_away.push_back({x, z, v, true});
            });
            if (client && !only_tiles)
                g_client->each_wide([&](int32_t x, int32_t z, uint32_t) {
                    if (source.version(x, z)) return;
                    if (const uint32_t v = g_client->far_number(x, z); map.wants_distant(x, z, v)) g_far_away.push_back({x, z, v, false});
                });
            const auto away = [&](const FarAway& f) { return std::max(std::llabs(f.x - ex), std::llabs(f.z - ez)); };
            std::sort(g_far_away.begin(), g_far_away.end(), [&](const FarAway& a, const FarAway& b) { return away(a) > away(b); });
        }
        for (int fulls = kDistantFullPerFrame; int(distant.size()) < kDistantPerFrame && !g_far_away.empty();) {
            const FarAway f = g_far_away.back();
            if (f.full && fulls-- <= 0) break;
            g_far_away.pop_back();
            Put p{f.x, f.z, f.version, std::vector<uint8_t>(kWideBytes)};
            if (client) {
                if (!g_client->far_look(f.x, f.z, p.cells.data())) continue;
            } else {
                std::vector<uint8_t> cells(kBytes);
                if (!source.get(f.x, f.z, cells.data())) continue;
                wide_of(cells.data(), p.cells.data());
            }
            distant.push_back(std::move(p));
        }
        // A host that packs only has to know where this game is. An older one: ask for the tiles around (and follow them).
        if (client) g_client->here_is(int32_t(ex), int32_t(ez));
        const uint64_t t = now_ms();
        const bool all = !g_want_ms || t - g_want_ms >= kWantMs;
        if (client && !g_client->packs() && (all || len(d.eye - g_want_at) > kWantMoved)) {
            g_want_at = d.eye;
            if (all) g_want_ms = t;
            GroundMap::tiles_near(d.eye, kWantNear, g_want_list);
            if (!all) { // (moved: only what is new around)
                std::erase_if(g_want_list, [&](const auto& k) {
                    const auto it = g_asked.find(tile_key(k.first, k.second));
                    return it != g_asked.end() && t - it->second < kWantMs;
                });
            }
            for (const auto& [x, z] : g_want_list) g_asked[tile_key(x, z)] = t;
            if (g_asked.size() > 4096) std::erase_if(g_asked, [&](const auto& a) { return t - a.second >= kWantMs; });
            if (!g_want_list.empty()) g_client->want(g_want_list), ++g_wants;
        }
    }
    for (const Put& p : wides) map.put_wide(p.x, p.z, p.cells.data(), p.version), ++g_put_wides;
    for (const Put& p : distant) map.put_distant(p.x, p.z, p.cells.data(), p.version);
    for (const Put& p : puts) map.put_shared(p.x, p.z, p.cells.data(), p.version), ++g_put_tiles;
}

} // namespace xmas::link
