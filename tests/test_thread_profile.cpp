// The CPU profile of a thread (gpu/shim/gow3_thread_profile.h): its samples name the busy function.
#include "gow3_thread_profile.h"
#include <cassert>
#include <cmath>
#include <chrono>

__attribute__((noinline)) double Busy(double value, int rounds) {
    for (int i = 0; i < rounds; ++i) value = std::sqrt(value * 1.0001 + 1.0) + 1e-9 * i;
    return value;
}

int main() {
    assert(Gow3ThreadProfile::Start());
    assert(!Gow3ThreadProfile::Start());
    volatile double sink = 1;
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(600);
    while (std::chrono::steady_clock::now() < end) sink = Busy(sink, 100000);
    Gow3ThreadProfile::Stop("test");
    Gow3ThreadProfile::Stop("test"); // once is enough
    const auto taken = Gow3ThreadProfile::count.load();
    assert(taken >= 20);
    unsigned busy = 0;
    const auto from = reinterpret_cast<std::uintptr_t>(&Busy);
    for (unsigned i = 0; i < taken; ++i) busy += Gow3ThreadProfile::samples[i] - from < 512;
    assert(busy * 10 > taken * 7);
    // It can run again.
    assert(Gow3ThreadProfile::Start());
    Gow3ThreadProfile::Stop("again");
}
