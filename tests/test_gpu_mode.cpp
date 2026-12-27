// The way the graphics chip draws (gpu/shim/gow3_gpu_mode.h): the fastest one is found, through heat and changing scenes.
#undef NDEBUG
#include "gow3_gpu_mode.h"
#include <cassert>
#include <cmath>

namespace {
// `cost`: microseconds of the chip for a draw with each way. Returns the way that stays.
std::uint32_t Play(std::array<double, 3> cost, bool& decided, double match = 1e9) {
    Gow3GpuMode::Test test;
    double seconds = 0, gpu = 0;
    std::uint64_t draws = 0, shown = 0;
    std::uint32_t way = 0;
    for (int i = 0; i < 40000 && !test.Done(); ++i) {
        const bool playing = seconds < match;
        const double scene = playing ? 700 + 200 * std::sin(seconds / 7) : 200;
        const double heat = seconds > 60 ? 2.8 : 1.0; // the phone slows the chip down in between
        const double time = scene * cost[way] * heat;  // microseconds
        seconds += std::max(time / 1e6, 1.0 / 30);
        gpu += time * 1e3;
        draws += std::uint64_t(scene);
        ++shown;
        way = test.Frame(seconds, draws, shown, std::uint64_t(gpu));
    }
    assert(test.Done());
    decided = test.Decided();
    return way;
}
} // namespace

int main() {
    bool decided = false;
    assert(Play({30, 22, 31}, decided) == 1 && decided);
    assert(Play({30, 33, 24}, decided) == 2 && decided);
    assert(Play({30, 26, 21}, decided) == 2 && decided);
    assert(Play({30, 21, 26}, decided) == 1 && decided);
    assert(Play({30, 30, 30}, decided) == 0 && decided); // a driver that does not know them
    assert(Play({30, 29.5, 30.5}, decided) == 0 && decided);
    assert(Play({30, 20, 20}, decided, 20) == 0 && !decided); // no match was long enough: tried again the next time
    std::puts("graphics chip mode: OK");
}
