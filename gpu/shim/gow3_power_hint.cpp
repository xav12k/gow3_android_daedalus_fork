// SPDX-License-Identifier: GPL-2.0-or-later
#include "gow3_power_hint.h"

#ifndef __ANDROID__
void Gow3PowerHint::Start() {}
#else

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <utility>
#include <thread>
#include <ctime>
#include <dirent.h>
#include <dlfcn.h>
#include "common/thread.h"
#include "gow3_toggles.h"

namespace Gow3PowerHint {
namespace {

// android/performance_hint.h; looked up at run time, as the app also runs on older versions of Android.
struct Manager;
struct Session;
struct Duration;
struct Functions {
    Manager* (*manager)() = nullptr;
    Session* (*create)(Manager*, const std::int32_t*, std::size_t, std::int64_t) = nullptr;
    int (*target)(Session*, std::int64_t) = nullptr;
    int (*report)(Session*, std::int64_t) = nullptr;
    void (*close)(Session*) = nullptr;
    // Android 14
    int (*threads)(Session*, const std::int32_t*, std::size_t) = nullptr;
    // Android 15: processor and graphics chip apart
    Duration* (*duration)() = nullptr;
    void (*start)(Duration*, std::int64_t) = nullptr;
    void (*total)(Duration*, std::int64_t) = nullptr;
    void (*cpu)(Duration*, std::int64_t) = nullptr;
    void (*gpu)(Duration*, std::int64_t) = nullptr;
    int (*report_both)(Session*, Duration*) = nullptr;

    bool Load() {
        void* library = dlopen("libandroid.so", RTLD_NOW);
        const auto find = [&]<typename F>(F& function, const char* name) {
            function = library ? reinterpret_cast<F>(dlsym(library, name)) : nullptr;
            return function != nullptr;
        };
        find(threads, "APerformanceHint_setThreads");
        if (!(find(duration, "AWorkDuration_create") && find(start, "AWorkDuration_setWorkPeriodStartTimestampNanos") &&
              find(total, "AWorkDuration_setActualTotalDurationNanos") && find(cpu, "AWorkDuration_setActualCpuDurationNanos") &&
              find(gpu, "AWorkDuration_setActualGpuDurationNanos") &&
              find(report_both, "APerformanceHint_reportActualWorkDuration2"))) {
            report_both = nullptr;
        }
        return find(manager, "APerformanceHint_getManager") && find(create, "APerformanceHint_createSession") &&
               find(target, "APerformanceHint_updateTargetWorkDuration") &&
               find(report, "APerformanceHint_reportActualWorkDuration") && find(close, "APerformanceHint_closeSession");
    }
};

std::int64_t Nanoseconds(clockid_t clock) {
    timespec t{};
    return clock_gettime(clock, &t) == 0 ? std::int64_t(t.tv_sec) * 1'000'000'000 + t.tv_nsec : -1;
}
/// The time a thread has used the processor for, -1 when it is gone. The number of its clock is what pthread_getcpuclockid gives.
std::int64_t Used(int thread) {
    return Nanoseconds(clockid_t((~unsigned(thread) << 3) | 6u));
}

/// A file that is there only while the phone gets its first session. When the game ends in between, the next start finds it and
/// leaves the hints out (run-bionic.sh), as VCFG does with a feature that did not survive its first try.
void Trying(bool on) {
    const char* path = std::getenv("GOW3_POWER_HINT_TRYING");
    if (!path || !*path) {
        return;
    }
    if (!on) {
        std::remove(path);
    } else if (FILE* file = std::fopen(path, "we")) {
        std::fclose(file);
    }
}

std::vector<int> Threads() {
    std::vector<int> threads;
    if (DIR* folder = opendir("/proc/self/task")) {
        while (const dirent* entry = readdir(folder)) {
            if (const int thread = std::atoi(entry->d_name); thread > 0) {
                threads.push_back(thread);
            }
        }
        closedir(folder);
    }
    return threads;
}

void Run() {
    Common::SetCurrentThreadName("gow3:PowerHint");
    Functions api;
    if (!api.Load()) {
        std::printf("Power hints: this version of Android has none\n");
        return;
    }
    Manager* const manager = api.manager();
    if (!manager) {
        std::printf("Power hints: this phone has none\n");
        return;
    }
    using namespace std::chrono_literals;
    Session* session = nullptr;
    Duration* const duration = api.report_both ? api.duration() : nullptr;
    std::vector<std::int32_t> members;
    std::map<int, std::int64_t> looked, before; // time used: of all threads at the last look, of the members at the last report
    std::int64_t looked_at = 0, then = Nanoseconds(CLOCK_MONOTONIC), asked = 0, sum_wall = 0, sum_work = 0, sum_gpu = 0;
    std::uint64_t pictures = Gow3Stats::flips.load(), busy = Gow3Stats::gpu_busy_ns.load(), told = 0;
    unsigned reports = 0, refused = 0;
    while (true) {
        std::this_thread::sleep_for(100ms);
        const std::int64_t now = Nanoseconds(CLOCK_MONOTONIC);
        if (now - looked_at >= 5'000'000'000) {
            std::map<int, std::int64_t> used;
            std::vector<Load> loads;
            for (const int thread : Threads()) {
                const std::int64_t time = Used(thread);
                if (time < 0) {
                    continue;
                }
                used[thread] = time;
                if (const auto old = looked.find(thread); old != looked.end()) {
                    loads.push_back({thread, time - old->second});
                }
            }
            auto picked = Pick(std::move(loads), now - looked_at);
            looked = std::move(used);
            looked_at = now;
            if (!picked.empty() && picked != members) {
                const std::int64_t first = 30'000'000;
                if (!session || !api.threads || api.threads(session, picked.data(), picked.size()) != 0) {
                    if (session) {
                        api.close(session);
                    }
                    static bool tried = false;
                    if (!std::exchange(tried, true)) {
                        Trying(true);
                    }
                    session = api.create(manager, picked.data(), picked.size(), asked ? asked : first);
                    if (!session) {
                        Trying(false);
                        std::printf("Power hints: the phone does not take them\n");
                        return;
                    }
                    static bool once = false;
                    if (!std::exchange(once, true)) {
                        std::printf("Power hints: on, %zu threads%s\n", picked.size(), duration ? ", graphics chip too" : "");
                    }
                }
                members = std::move(picked);
                before.clear();
            }
        }
        const std::uint64_t shown = Gow3Stats::flips.load(std::memory_order_relaxed), new_pictures = shown - pictures;
        const std::uint64_t gpu = Gow3Stats::gpu_busy_ns.load(std::memory_order_relaxed);
        if (!new_pictures && now - then < 500'000'000) {
            continue; // the next round has the picture
        }
        std::int64_t busiest = 0;
        for (const int thread : members) {
            const std::int64_t time = Used(thread);
            if (const auto old = before.find(thread); old != before.end() && time > old->second) {
                busiest = std::max(busiest, time - old->second);
            }
            before[thread] = time;
        }
        if (session && new_pictures && busiest > 0) {
            unsigned rate = Gow3Rate::limit.load(std::memory_order_relaxed);
            if (const unsigned cap = Gow3Rate::cap.load(std::memory_order_relaxed); cap && (!rate || cap < rate)) {
                rate = cap;
            }
            const std::int64_t time = 1'000'000'000 / (rate ? rate : 30), n = std::int64_t(new_pictures);
            // A tenth less than there is, so that a picture that takes a little longer is not late at once.
            if (const std::int64_t target = time * 9 / 10; target != asked && api.target(session, target) == 0) {
                asked = target;
            }
            const Picture p{.wall = (now - then) / n, .cpu = busiest / n, .gpu = std::int64_t(gpu - busy) / n};
            const std::int64_t work = Work(p, time);
            int result = -1;
            if (duration) {
                api.start(duration, now - p.wall);
                api.total(duration, std::max(work, p.gpu));
                api.cpu(duration, work);
                api.gpu(duration, p.gpu);
                result = api.report_both(session, duration);
            }
            if (result != 0) {
                result = api.report(session, work);
            }
            if (static bool first_report = true; std::exchange(first_report, false)) {
                Trying(false);
            }
            refused += result != 0;
            ++reports;
            sum_wall += p.wall;
            sum_work += work;
            sum_gpu += p.gpu;
        }
        then = now;
        pictures = shown;
        busy = gpu;
        if (reports && std::uint64_t(now) - told >= 30'000'000'000) {
            told = std::uint64_t(now);
            std::printf("Power hints: a picture took %.1f ms, told %.1f ms of work (graphics %.1f), wanted %.1f; %zu threads%s\n",
                        double(sum_wall) / reports / 1e6, double(sum_work) / reports / 1e6, double(sum_gpu) / reports / 1e6,
                        double(asked) / 1e6, members.size(), refused ? ", some refused" : "");
            reports = refused = 0;
            sum_wall = sum_work = sum_gpu = 0;
        }
    }
}

} // namespace

void Start() {
    static std::once_flag once;
    const char* wanted = std::getenv("GOW3_POWER_HINT");
    if (wanted && wanted[0] == '1') {
        std::call_once(once, [] { std::thread(Run).detach(); });
    }
}

} // namespace Gow3PowerHint
#endif
