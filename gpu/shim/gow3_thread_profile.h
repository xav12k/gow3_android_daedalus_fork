// Where the CPU time of one thread goes, on the phone itself: a timer that counts the thread's own CPU time
// interrupts it, and the handler notes where it was. Stop() writes the places in this library to the log in
// base64 (offsets of 4 bytes each, "CPU SAMPLES" lines; tools/cpu_profile.py names them with the symbols the
// build prints), and the shares of the other libraries in words. Start and stop on the thread itself.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
#ifdef __linux__
#include <csignal>
#include <ctime>
#include <dlfcn.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>
#endif

namespace Gow3ThreadProfile {
#ifdef __linux__
inline constexpr std::uint32_t MaxSamples = 8192;
inline std::array<std::uintptr_t, MaxSamples> samples;
inline std::atomic<std::uint32_t> count{0};
inline timer_t timer{};
inline bool running = false;

inline void OnTick(int, siginfo_t*, void* context) {
    const auto& machine = static_cast<const ucontext_t*>(context)->uc_mcontext;
#if defined(__aarch64__)
    const std::uintptr_t pc = machine.pc;
#elif defined(__x86_64__)
    const std::uintptr_t pc = static_cast<std::uintptr_t>(machine.gregs[REG_RIP]);
#else
    const std::uintptr_t pc = 0;
#endif
    const std::uint32_t at = count.fetch_add(1, std::memory_order_relaxed);
    if (at < MaxSamples) {
        samples[at] = pc;
    }
}

inline bool Start() {
    if (running) {
        return false;
    }
    struct sigaction action {};
    action.sa_sigaction = OnTick;
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&action.sa_mask);
    sigset_t mine;
    sigemptyset(&mine);
    sigaddset(&mine, SIGPROF);
    if (sigaction(SIGPROF, &action, nullptr) != 0 || pthread_sigmask(SIG_UNBLOCK, &mine, nullptr) != 0) {
        return false;
    }
    sigevent event{};
    event.sigev_notify = SIGEV_THREAD_ID;
    event.sigev_signo = SIGPROF;
#ifdef __BIONIC__
    event.sigev_notify_thread_id = gettid();
#else
    event._sigev_un._tid = static_cast<int>(syscall(SYS_gettid));
#endif
    if (timer_create(CLOCK_THREAD_CPUTIME_ID, &event, &timer) != 0) {
        return false;
    }
    count.store(0);
    itimerspec every{};
    every.it_interval.tv_nsec = every.it_value.tv_nsec = 1'000'000;
    running = timer_settime(timer, 0, &every, nullptr) == 0;
    if (!running) {
        timer_delete(timer);
    }
    return running;
}

inline std::string Base64(const std::uint8_t* data, std::size_t size) {
    static constexpr char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string text;
    for (std::size_t i = 0; i < size; i += 3) {
        const std::uint32_t three = data[i] << 16 | (i + 1 < size ? data[i + 1] << 8 : 0) |
                                    (i + 2 < size ? data[i + 2] : 0);
        text += digits[three >> 18];
        text += digits[three >> 12 & 63];
        text += i + 1 < size ? digits[three >> 6 & 63] : '=';
        text += i + 2 < size ? digits[three & 63] : '=';
    }
    return text;
}

inline void Stop(const char* what) {
    if (!running) {
        return;
    }
    running = false;
    timer_delete(timer);
    signal(SIGPROF, SIG_IGN); // one may still be on its way
    const std::uint32_t taken = std::min(count.load(), MaxSamples);
    Dl_info own{};
    dladdr(reinterpret_cast<void*>(&OnTick), &own);
    std::vector<std::uint32_t> places;
    std::map<std::string, std::uint32_t> others;
    for (std::uint32_t i = 0; i < taken; ++i) {
        Dl_info info{};
        if (!dladdr(reinterpret_cast<void*>(samples[i]), &info) || !info.dli_fname) {
            ++others["other code"];
        } else if (info.dli_fbase == own.dli_fbase) {
            places.push_back(static_cast<std::uint32_t>(samples[i] - reinterpret_cast<std::uintptr_t>(info.dli_fbase)));
        } else {
            const std::string file = info.dli_fname;
            ++others[file.substr(file.rfind('/') + 1) + (info.dli_sname ? std::string{" "} + info.dli_sname : "")];
        }
    }
    std::vector<std::pair<std::uint32_t, std::string>> sorted;
    for (const auto& [name, times] : others) {
        sorted.emplace_back(times, name);
    }
    std::sort(sorted.rbegin(), sorted.rend());
    const double all = std::max(taken, 1u);
    std::printf("CPU profile: %s, %u samples, %.1f%% in the renderer", what, taken, places.size() * 100 / all);
    for (std::size_t i = 0; i < std::min<std::size_t>(sorted.size(), 12); ++i) {
        std::printf(", %.1f%% %.60s", sorted[i].first * 100 / all, sorted[i].second.c_str());
    }
    std::printf("\n");
    for (std::size_t i = 0; i < places.size(); i += 48) {
        const auto text = Base64(reinterpret_cast<const std::uint8_t*>(&places[i]),
                                 std::min<std::size_t>(places.size() - i, 48) * 4);
        std::printf("CPU SAMPLES %s\n", text.c_str());
    }
    std::fflush(stdout);
}
#else
inline bool Start() { return false; }
inline void Stop(const char*) {}
#endif
} // namespace Gow3ThreadProfile
