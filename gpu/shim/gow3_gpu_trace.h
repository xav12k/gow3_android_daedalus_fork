// gow3 Mali test build: a detector for a graphics chip that stops ("device lost").
// It keeps the last GPU jobs that were recorded (compute dispatches, buffer clears, tiling, copies) and the
// submissions they went in. GOW3_MALI_GPU_TRACE=1 turns it on (run-bionic.sh does that for PanVK).
// GOW3_MALI_SYNC_SUBMIT=N: the first N submissions are waited for one by one, so the log names the exact
// submission, and the jobs in it, that the chip did not finish. On a failed assertion the list is printed too.
#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace Gow3GpuTrace {

inline bool Enabled() {
    static const bool on = [] {
        const char* env = std::getenv("GOW3_MALI_GPU_TRACE");
        return env && env[0] == '1';
    }();
    return on;
}

struct Ring {
    std::mutex mutex;
    std::array<std::array<char, 160>, 64> lines{};
    unsigned next = 0;
    unsigned long long total = 0;
};
inline Ring& Get() {
    static Ring ring;
    return ring;
}

/// One GPU job, as it is recorded (printf style). Cheap enough for every dispatch; nothing when off.
inline void Note(const char* format, ...) {
    if (!Enabled()) {
        return;
    }
    Ring& ring = Get();
    std::scoped_lock lock{ring.mutex};
    auto& line = ring.lines[ring.next];
    const int head = std::snprintf(line.data(), line.size(), "#%llu ", ring.total);
    va_list args;
    va_start(args, format);
    std::vsnprintf(line.data() + (head > 0 ? head : 0), line.size() - (head > 0 ? head : 0), format, args);
    va_end(args);
    ring.next = (ring.next + 1) % ring.lines.size();
    ++ring.total;
}

/// The last jobs, oldest first, to stdout (the game log).
inline void Dump(const char* why) {
    if (!Enabled()) {
        return;
    }
    Ring& ring = Get();
    std::unique_lock lock{ring.mutex, std::try_to_lock}; // never hang a dying process on the lock
    const unsigned count = ring.total < ring.lines.size() ? unsigned(ring.total) : unsigned(ring.lines.size());
    std::printf("=== Mali GPU detector: %s; the last %u GPU jobs, oldest first ===\n", why, count);
    for (unsigned i = 0; i < count; ++i) {
        const auto& line = ring.lines[(ring.next + ring.lines.size() - count + i) % ring.lines.size()];
        std::printf("  %s\n", line.data());
    }
    std::printf("=== end of the Mali GPU detector ===\n");
    std::fflush(stdout);
}

/// How many of the first submissions are waited for one by one (0: none).
inline unsigned long long SyncSubmissions() {
    static const unsigned long long n = [] {
        const char* env = std::getenv("GOW3_MALI_SYNC_SUBMIT");
        return env && *env ? std::strtoull(env, nullptr, 10) : 0ull;
    }();
    return Enabled() ? n : 0;
}

} // namespace Gow3GpuTrace
