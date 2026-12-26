// How often a thread that waits for a label asks in a tenth of a second, on an ARM64 computer (.github/workflows/aot-check.yml):
// it must rest between, and still see the label soon. The old way is in here to compare.
#include "gow3_labels.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <sys/auxv.h>

static void Old(const std::uint32_t* address, std::uint32_t seen) {
    std::uint32_t now;
    __asm__ volatile("ldaxr %w0, [%1]" : "=&r"(now) : "r"(address) : "memory");
    if (now == seen) {
        __asm__ volatile("wfe" : : : "memory");
    }
    __asm__ volatile("clrex" : : : "memory");
}

int main() {
    using Clock = std::chrono::steady_clock;
    alignas(64) static std::atomic<std::uint32_t> label{0};
    const auto* address = reinterpret_cast<const std::uint32_t*>(&label);
    std::printf("regular events of the timer: %s\n", getauxval(AT_HWCAP) & 4 ? "yes" : "no");
    const auto count = [&](auto&& rest) {
        unsigned long rounds = 0;
        for (const auto end = Clock::now() + std::chrono::milliseconds(100); Clock::now() < end; ++rounds) {
            rest(address, 0);
        }
        return rounds;
    };
    const auto old_way = count(Old), new_way = count([](auto* a, auto s) { Gow3Labels::Rest(a, s); });
    const auto busy = count([](auto*, auto) {});
    std::printf("asked in 100 ms: without a rest %lu, old way %lu, new way %lu\n", busy, old_way, new_way);
    double worst = 0, all = 0;
    for (int i = 0; i < 200; ++i) {
        label = 0;
        static std::atomic<Clock::time_point> written;
        std::thread writer([] {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            written = Clock::now();
            label = 1;
        });
        while (label != 1) {
            Gow3Labels::Rest(address, 0);
        }
        const double us = std::chrono::duration<double, std::micro>(Clock::now() - written.load()).count();
        writer.join();
        worst = std::max(worst, us);
        all += us;
    }
    std::printf("the label is seen after %.1f us, at most %.1f us\n", all / 200, worst);
    // Several places: the core rests too, and a change of any of them is seen soon, also without a call of Wake().
    alignas(64) static std::atomic<std::uint32_t> others[3]{};
    Gow3Labels::Places places;
    places.Add(address, label);
    for (auto& other : others) places.Add(reinterpret_cast<const std::uint32_t*>(&other), 0);
    unsigned long waits = 0, rests = 0;
    for (const auto end = Clock::now() + std::chrono::milliseconds(100); Clock::now() < end; ++waits) {
        rests += places.Wait([] { return false; });
    }
    double worst_of_many = 0, all_of_many = 0;
    for (int i = 0; i < 200; ++i) {
        auto& other = others[i % 3];
        static std::atomic<Clock::time_point> written;
        std::thread writer([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            written = Clock::now();
            other = 1;
        });
        while (!places.Changed()) places.Wait([] { return false; });
        const double us = std::chrono::duration<double, std::micro>(Clock::now() - written.load()).count();
        writer.join();
        other = 0;
        worst_of_many = std::max(worst_of_many, us);
        all_of_many += us;
    }
    std::printf("four places: %lu waits and %lu rests in 100 ms, seen after %.1f us, at most %.1f us\n", waits, rests,
                all_of_many / 200, worst_of_many);
    return new_way < busy / 20 && all / 200 < 200 && waits < 5000 && all_of_many / 200 < 200 ? 0 : 1;
}
