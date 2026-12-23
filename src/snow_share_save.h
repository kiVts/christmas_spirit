// Christmas Spirit: tracks shared through the server, when a server's tracks are written to disk and what happens to the file
// found at the start. No files here: the caller reads and writes.
#pragma once
#include "snow_share_store.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace xmas::share {

enum class FileRead { ok, missing, failed };
// The file at the start.
enum class Opened {
    none,      // there is none yet
    taken,     // its tracks are back
    set_aside, // it can't be used (damaged, or a newer version's): now under another name, and this run starts without it
    left       // it couldn't be read, or not be set aside: this run must not write, or whatever is in it is gone
};
// read(bytes): FileRead; take(bytes): false when they can't be used; set_aside(bytes): writes them under another name, false
// when that failed.
template <class Read, class Take, class SetAside>
Opened open_file(Read&& read, Take&& take, SetAside&& set_aside)
{
    std::vector<uint8_t> bytes;
    const FileRead r = read(bytes);
    if (r != FileRead::ok) return r == FileRead::missing ? Opened::none : Opened::left;
    if (take(bytes)) return Opened::taken;
    return set_aside(bytes) ? Opened::set_aside : Opened::left;
}

// The file: how much snow lies (Settled::level), then the tracks. (Files from before that have only the tracks: they lay in
// full snow, which melts if it doesn't snow.) snow_of: where the tracks begin.
constexpr uint8_t kSnowMark[4] = {'C', 'S', 'w', '1'};
inline std::vector<uint8_t> with_snow(float lying, const std::vector<uint8_t>& tracks)
{
    std::vector<uint8_t> out(kSnowMark, kSnowMark + 4);
    out.resize(8 + tracks.size());
    std::memcpy(out.data() + 4, &lying, 4);
    std::copy(tracks.begin(), tracks.end(), out.begin() + 8);
    return out;
}
inline size_t snow_of(const std::vector<uint8_t>& file, float& lying)
{
    lying = 1;
    if (file.size() < 8 || !std::equal(kSnowMark, kSnowMark + 4, file.begin())) return 0;
    std::memcpy(&lying, file.data() + 4, 4);
    if (!(lying >= 0 && lying <= 1)) lying = 0; // (damaged)
    return 8;
}

// A big store is in several files (Store's parts): the first has the plain name and the lying snow that counts.
// `one` with the number in it: "tracks-1.bin" -> "tracks-1.p07.bin".
inline std::wstring part_name(const std::wstring& one, uint32_t part)
{
    if (!part) return one;
    const size_t dot = one.rfind(L'.');
    const std::wstring number{L'.', L'p', wchar_t(L'0' + part / 10), wchar_t(L'0' + part % 10)};
    return dot == std::wstring::npos ? one + number : one.substr(0, dot) + number + one.substr(dot);
}

// When to write: what isn't in the file yet, once a minute; every five minutes when only snow fell into the tracks. A write
// that failed counts for nothing: the next one comes a minute later.
class Saving {
public:
    static constexpr uint64_t kEveryMs = 60000, kFilledMs = 300000;
    void start(uint64_t now_ms) { tried_ms_ = now_ms; }
    // The file has just this (taken from it at the start).
    void holds(const Store& s, float lying) { file_ = mark(s, lying); } // (parts it filled anew while reading are still to be written)
    // at_once: something big happened (everything melted): not only a minute after the last write.
    bool due(const Store& s, float lying, uint64_t now_ms, bool at_once = false) const
    {
        const Mark m = mark(s, lying);
        const bool parts = parts_due(s) != 1;
        if (writing_ || (m == file_ && !parts) || (!m.count && !m.lies && !file_.count && !file_.lies && !parts)) return false; // (nothing, and nothing in the file)
        const bool only_snow = !parts && m.newest == file_.newest && m.count == file_.count && m.lies == file_.lies;
        return at_once || now_ms - tried_ms_ >= (only_snow ? kFilledMs : kEveryMs);
    }
    // The parts whose files don't have what the store has (a bit for each). The first always: it has the snow. It is written last,
    // so that what moved out of it (a file from before there were parts) is never only in memory.
    uint32_t parts_due(const Store& s) const
    {
        uint32_t which = 1;
        for (uint32_t p = 1; p < kParts; ++p) which |= uint32_t(s.changes(p) != file_parts_[p]) << p;
        return which;
    }
    void writing(const Store& s, float lying, uint64_t now_ms)
    {
        writing_ = true, written_ = mark(s, lying), tried_ms_ = now_ms;
        for (uint32_t p = 0; p < kParts; ++p) written_parts_[p] = s.changes(p);
    }
    void done(bool ok)
    {
        if (writing_ && ok) file_ = written_, file_parts_ = written_parts_;
        writing_ = false;
    }

private:
    struct Mark {
        uint32_t newest = 0, lies = 0; // lies: how much snow, in tenths
        size_t count = 0;
        uint64_t filled = 0;
        bool operator==(const Mark&) const = default;
    };
    static Mark mark(const Store& s, float lying) { return {s.newest(), uint32_t(std::ceil(lying * 10)), s.count(), s.filled()}; }
    Mark file_, written_; // what the file has, and what is being written
    std::array<uint64_t, kParts> file_parts_{}, written_parts_{}; // ... of each part: Store::changes()
    bool writing_ = false;
    uint64_t tried_ms_ = 0;
};

} // namespace xmas::share
