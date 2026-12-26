// SPDX-License-Identifier: GPL-2.0-or-later
// Tells Android how much of the time for a picture the game works (the performance hints of the NDK, Android 13 and newer). The phone
// then need not guess its clocks from the load: lower ones while there is time left, which keeps it cooler, and higher ones when a
// picture would be late. That CPU time is what must be told while the graphics chip is the limit, not the time a picture took, is from
// Outlast for Android by VinTeRuS: the processor got hot there for nothing, and the graphics chip slow with it.
// A session names threads, so the busiest ones are looked up again from time to time. GOW3_POWER_HINT=0 turns it off.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Gow3PowerHint {

/// What a picture took on average, in nanoseconds: on the clock, of the busiest thread, of the graphics chip.
struct Picture {
    std::int64_t wall = 0, cpu = 0, gpu = 0;
};

/// The time to report. Usually the busiest thread's: what is left of a picture's time is rest. But threads also wait for each other:
/// when pictures come late and the graphics chip is not what they wait for, the whole chain is too slow.
constexpr std::int64_t Work(const Picture& p, std::int64_t target) {
    const bool late = p.wall * 10 > target * 11, graphics = p.gpu * 10 > p.wall * 9;
    return late && !graphics ? std::max(p.cpu, p.wall) : p.cpu;
}

struct Load {
    int thread = 0;
    std::int64_t cpu = 0; ///< nanoseconds since the last look
};

/// The threads worth a session: the busiest ones, up to `most`, that worked for at least a tenth of the time. In order of their number.
inline std::vector<std::int32_t> Pick(std::vector<Load> loads, std::int64_t wall, std::size_t most = 8) {
    std::erase_if(loads, [&](const Load& l) { return l.cpu * 10 < wall; });
    std::sort(loads.begin(), loads.end(), [](const Load& a, const Load& b) { return a.cpu > b.cpu; });
    loads.resize(std::min(loads.size(), most));
    std::vector<std::int32_t> threads;
    for (const Load& l : loads) {
        threads.push_back(l.thread);
    }
    std::sort(threads.begin(), threads.end());
    return threads;
}

/// Starts the thread that reports, once; does nothing where the phone has no such hints.
void Start();

} // namespace Gow3PowerHint
