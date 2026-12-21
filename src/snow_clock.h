// Christmas Spirit: how long the snow's parts take, on the graphics card and on the processor (the `timings` setting).
#pragma once
#include "snow_gl.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <share.h>
#include <string>

namespace xmas {

class SnowClock {
public:
    // map, surface: the whole of each (stands, movers and tracks are inside map; settle and tilt inside surface)
    enum Part { map, surface, air, flakes, settle, tilt, stands, movers, tracks, kParts };
    explicit SnowClock(void (*log)(const char*)) : log_(log) {}
    bool on = false;

    void take(double (&gpu)[kParts], double (&cpu)[kParts])
    {
        for (int i = 0; i < kParts; ++i) {
            gpu[i] = row_[i].gpu_n ? row_[i].gpu / row_[i].gpu_n : -1, cpu[i] = row_[i].cpu_n ? row_[i].cpu / row_[i].cpu_n : 0;
            row_[i] = {};
        }
    }

    // One part of one frame, from here to the end of its life. Never waits for the graphics card.
    class Span {
    public:
        Span(SnowClock& c, Part p) : c_(c.on ? &c : nullptr), p_(p)
        {
            if (c_) c_->begin(p_);
        }
        ~Span()
        {
            if (c_) c_->end(p_);
        }
        Span(const Span&) = delete;
        Span& operator=(const Span&) = delete;

    private:
        SnowClock* c_;
        Part p_;
    };

private:
    static constexpr int kRing = 8;
    struct Pair {
        gl::GLuint q[2] = {};
        bool waiting = false;
    };
    struct Sum {
        double gpu = 0, gpu_most = 0, cpu = 0, cpu_most = 0;
        int gpu_n = 0, cpu_n = 0;
    };
    static double now_ms()
    {
        LARGE_INTEGER f, c;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&c);
        return double(c.QuadPart) * 1000.0 / double(f.QuadPart);
    }
    void begin(Part p)
    {
        using namespace gl;
        Pair& r = ring_[p][at_[p] % kRing];
        if (!r.q[0]) glGenQueries(2, r.q);
        if (r.waiting) {
            GLint ready = 0;
            glGetQueryObjectiv(r.q[1], QUERY_RESULT_AVAILABLE, &ready);
            if (ready) {
                uint64_t a = 0, b = 0;
                glGetQueryObjectui64v(r.q[0], QUERY_RESULT, &a);
                glGetQueryObjectui64v(r.q[1], QUERY_RESULT, &b);
                const double ms = double(b - a) * 1e-6;
                row_[p].gpu += ms, ++row_[p].gpu_n;
                sum_[p].gpu += ms, sum_[p].gpu_most = std::max(sum_[p].gpu_most, ms), ++sum_[p].gpu_n;
                r.waiting = false;
            }
        }
        started_[p] = now_ms();
        if (!r.waiting) glQueryCounter(r.q[0], TIMESTAMP);
        skip_[p] = r.waiting;
    }
    void end(Part p)
    {
        Pair& r = ring_[p][at_[p]++ % kRing];
        if (!skip_[p]) gl::glQueryCounter(r.q[1], gl::TIMESTAMP), r.waiting = true;
        const double now = now_ms(), ms = now - started_[p];
        row_[p].cpu += ms, ++row_[p].cpu_n;
        sum_[p].cpu += ms, sum_[p].cpu_most = std::max(sum_[p].cpu_most, ms), ++sum_[p].cpu_n;
        if (!since_) since_ = now;
        if (now - since_ > 10000) {
            static constexpr const char* kName[kParts] = {"map", "surface", "air", "flakes", "settle", "tilt", "stands", "movers", "tracks"};
            char text[1024];
            int n = snprintf(text, sizeof text, "snow: ms a frame (worst), graphics card / processor:");
            for (int i = 0; i < kParts; ++i) {
                const Sum& s = sum_[i];
                if (n > 0 && n < int(sizeof text))
                    n += snprintf(text + n, sizeof text - size_t(n), " %s %.2f (%.2f) / %.2f (%.2f)", kName[i], s.gpu_n ? s.gpu / s.gpu_n : 0,
                                  s.gpu_most, s.cpu_n ? s.cpu / s.cpu_n : 0, s.cpu_most);
                sum_[i] = {};
            }
            log_(text);
            since_ = now;
        }
    }

    void (*log_)(const char*);
    Pair ring_[kParts][kRing];
    int at_[kParts] = {};
    bool skip_[kParts] = {};
    double started_[kParts] = {}, since_ = 0;
    Sum sum_[kParts], row_[kParts];
};

// Where a frame's time goes, the game's parts as well as the snow's: timestamps on the graphics card and the processor at
// five places of the main view, read a few frames later (never waited for). Segments, each to the next place:
//   roof     the roof map's pass begins (the frame's first)   -> surfaces: the game's shadow maps, roof map and surfaces
//   surfaces the main view's surfaces are drawn                -> settled: the snow's map, settled snow and its relief
//   settled  the snow is in the surfaces                       -> scene: the game's lights, water, glass ... up to tonemap
//   scene    the scene event (tonemap)                         -> done: the snow's air and flakes
//   done     the scene event is over                           -> next roof: the game's after effects, UI, present, waiting
// Every 10 s a log line (averages and the worst frame); every frame a line in `csv` when it is set (at most 64 MB).
class FrameMarks {
public:
    enum Mark { roof, surfaces, settled, scene, done, kMarks };
    explicit FrameMarks(void (*log)(const char*)) : log_(log) {}
    bool on = false;
    std::wstring csv;             // the per-frame file, empty: none

    void mark(Mark m)
    {
        if (!on) return;
        using namespace gl;
        if (m == roof) {
            // (only the frame's first roof map: a camera screen's may come before the main view; one that never got to its scene
            // event, a menu's, is left after 100 ms)
            if (open_ && now_ms() - slot_[at_ % kRing].cpu[roof] < 100) return;
            next_frame();
            open_ = true;
        }
        if (!open_) return;
        Slot& s = slot_[at_ % kRing];
        if (s.set[m]) return;
        if (!s.q[m]) glGenQueries(1, &s.q[m]);
        glQueryCounter(s.q[m], TIMESTAMP);
        s.set[m] = true, s.cpu[m] = now_ms();
        if (m == done) open_ = false;
    }

private:
    static constexpr int kRing = 8;
    static constexpr const char* kSeg[kMarks + 1] = {"game: shadows, roof map, surfaces", "snow: map and settled snow",
                                                     "game: lights .. tonemap", "snow: air and flakes", "game: after effects, present",
                                                     "whole frame"};
    struct Slot {
        gl::GLuint q[kMarks] = {};
        bool set[kMarks] = {}, read = false;
        uint64_t gpu[kMarks] = {};
        double cpu[kMarks] = {};
    };
    struct Sum {
        double gpu = 0, gpu_most = 0, cpu = 0, cpu_most = 0;
    };
    static double now_ms()
    {
        LARGE_INTEGER f, c;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&c);
        return double(c.QuadPart) * 1000.0 / double(f.QuadPart);
    }
    bool complete(const Slot& s) const
    {
        for (bool b : s.set)
            if (!b) return false;
        return true;
    }
    // The timestamps of the places set (the last one set is the last to arrive).
    static bool fetch(Slot& s)
    {
        using namespace gl;
        if (s.read) return true;
        int last = -1;
        for (int i = 0; i < kMarks; ++i)
            if (s.set[i]) last = i;
        if (last < 0) return false;
        GLint ready = 0;
        glGetQueryObjectiv(s.q[last], QUERY_RESULT_AVAILABLE, &ready);
        if (!ready) return false;
        for (int i = 0; i < kMarks; ++i)
            if (s.set[i]) glGetQueryObjectui64v(s.q[i], QUERY_RESULT, &s.gpu[i]);
        return s.read = true;
    }
    // A frame is taken once it and the one after it (for where the next one begins) are read: oldest first.
    void next_frame()
    {
        while (taken_ < at_) {                // frames up to at_ have all their marks set (at_: the one just over)
            Slot& a = slot_[taken_ % kRing];
            if (!complete(a)) {                // (a frame without every place: no main view, no scene event)
                ++incomplete_, reset(a), ++taken_;
                continue;
            }
            Slot& b = slot_[(taken_ + 1) % kRing]; // (taken_ + 1 <= at_: begun)
            if (!b.set[roof] || !fetch(a) || !fetch(b)) break;
            double g[kMarks + 1], c[kMarks + 1];
            for (int i = 0; i < kMarks; ++i) {
                const uint64_t from = a.gpu[i], to = i + 1 < kMarks ? a.gpu[i + 1] : b.gpu[roof];
                g[i] = to >= from ? double(to - from) * 1e-6 : 0;
                c[i] = (i + 1 < kMarks ? a.cpu[i + 1] : b.cpu[roof]) - a.cpu[i];
            }
            g[kMarks] = b.gpu[roof] >= a.gpu[roof] ? double(b.gpu[roof] - a.gpu[roof]) * 1e-6 : 0, c[kMarks] = b.cpu[roof] - a.cpu[roof];
            add(g, c);
            reset(a);
            ++taken_;
        }
        ++at_;                                 // the frame starting now
        if (at_ - taken_ >= kRing - 1) {       // (the graphics card is that far behind: the oldest is given up)
            reset(slot_[taken_ % kRing]);
            ++taken_, ++late_;
        }
        reset(slot_[at_ % kRing]);
    }
    static void reset(Slot& s)
    {
        for (int i = 0; i < kMarks; ++i) s.set[i] = false;
        s.read = false;
    }
    void add(const double (&g)[kMarks + 1], const double (&c)[kMarks + 1])
    {
        for (int i = 0; i <= kMarks; ++i) {
            Sum& s = sum_[i];
            s.gpu += g[i], s.cpu += c[i], s.gpu_most = std::max(s.gpu_most, g[i]), s.cpu_most = std::max(s.cpu_most, c[i]);
        }
        ++frames_;
        slow_ += c[kMarks] > 9.0; // (later than one refresh at 165 Hz)
        if (!csv.empty() && written_ < (64u << 20)) {
            if (!file_ && !failed_) {
                file_ = _wfsopen(csv.c_str(), L"w", _SH_DENYWR);
                failed_ = !file_;
                if (file_) {
                    fputs("# ms a frame, graphics card (g) and processor (c); segments as in snow_clock.h FrameMarks\n"
                          "time_ms,g_game_surfaces,g_snow_settled,g_game_lights,g_snow_air,g_game_after,g_whole,c_game_surfaces,c_snow_settled,"
                          "c_game_lights,c_snow_air,c_game_after,c_whole\n",
                          file_);
                }
            }
            if (file_) {
                int n = fprintf(file_, "%.1f", now_ms());
                for (double v : g) n += fprintf(file_, ",%.3f", v);
                for (double v : c) n += fprintf(file_, ",%.3f", v);
                n += fputs("\n", file_) >= 0 ? 1 : 0;
                written_ += size_t(std::max(n, 0));
            }
        }
        const double now = now_ms();
        if (!since_) since_ = now;
        if (now - since_ < 10000) return;
        char text[1400];
        int n = snprintf(text, sizeof text, "snow: frame by parts, ms avg (worst) graphics card / processor, %d frames, %d later than 9 ms:", frames_,
                         slow_);
        for (int i = 0; i <= kMarks && n > 0 && n < int(sizeof text); ++i) {
            const Sum& s = sum_[i];
            n += snprintf(text + n, sizeof text - size_t(n), "%s %s %.2f (%.2f) / %.2f (%.2f)", i ? ";" : "", kSeg[i], s.gpu / frames_, s.gpu_most,
                          s.cpu / frames_, s.cpu_most);
            sum_[i] = {};
        }
        if (n > 0 && n < int(sizeof text) && (incomplete_ || late_))
            snprintf(text + n, sizeof text - size_t(n), "; %d frames without every place, %d given up", incomplete_, late_);
        log_(text);
        if (file_) fflush(file_);
        frames_ = slow_ = incomplete_ = late_ = 0, since_ = now;
    }

    void (*log_)(const char*);
    Slot slot_[kRing];
    uint64_t at_ = 0, taken_ = 1;  // (frame 0 is never drawn)
    bool open_ = false, failed_ = false;
    Sum sum_[kMarks + 1];
    int frames_ = 0, slow_ = 0, incomplete_ = 0, late_ = 0;
    double since_ = 0;
    FILE* file_ = nullptr;
    size_t written_ = 0;
};

// The clock to time with: the one given, or one that is always off.
inline SnowClock& clock_or_off(SnowClock* c)
{
    static SnowClock off(nullptr);
    return c ? *c : off;
}

} // namespace xmas
