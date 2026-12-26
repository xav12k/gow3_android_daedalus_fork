// What the phone is told about the work for a picture (gow3_power_hint.h).
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include "gow3_power_hint.h"
int main() {
    using namespace Gow3PowerHint;
    constexpr std::int64_t ms = 1'000'000, target = 33 * ms;
    static_assert(Work({33 * ms, 20 * ms, 25 * ms}, target) == 20 * ms);  // in time: the rest is rest
    static_assert(Work({36 * ms, 20 * ms, 10 * ms}, target) == 20 * ms);  // a little late does not count
    static_assert(Work({50 * ms, 20 * ms, 48 * ms}, target) == 20 * ms);  // the graphics chip is the limit: no use to heat the processor
    static_assert(Work({50 * ms, 20 * ms, 25 * ms}, target) == 50 * ms);  // threads that wait for each other
    static_assert(Work({50 * ms, 60 * ms, 25 * ms}, target) == 60 * ms);
    const std::int64_t wall = 5000 * ms;
    assert((Pick({{7, 4000 * ms}, {3, 900 * ms}, {5, 100 * ms}, {9, 500 * ms}}, wall) == std::vector<std::int32_t>{3, 7, 9}));
    assert((Pick({{7, 4000 * ms}, {3, 900 * ms}, {9, 1000 * ms}}, wall, 2) == std::vector<std::int32_t>{7, 9}));
    assert(Pick({}, wall).empty());
    std::puts("power hint: ok");
}
