// SPDX-License-Identifier: GPL-2.0-or-later
// Waiting for another thread: a short spin, then sleep until that thread calls Event::Notify(). From
// Bloodborne-Android (gpu/shim/bbport_wait.h by ducvd89). A loop that only yields keeps a phone's core
// busy and hot; one that sleeps for a fixed time wakes up late.
//
// No wake-up is lost: the waiter registers itself and then checks again; the notifier changes the state and
// then looks for waiters. A seq_cst fence on each side makes sure that one of them sees the other.
#pragma once

#include <atomic>
#include <chrono>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <thread>
#if defined(__linux__)
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace Gow3Wait {

inline void Relax() {
#if defined(__x86_64__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield");
#endif
}

/// How long a wait spins before it sleeps, in microseconds (GOW3_SPIN_US, default 20).
inline std::chrono::microseconds SpinTime() {
    static const auto time = [] {
        const char* env = std::getenv("GOW3_SPIN_US");
        const int us = env && *env ? std::atoi(env) : 20;
        return std::chrono::microseconds(us > 0 ? us : 0);
    }();
    return time;
}

/// Spins until done() or for SpinTime(); returns done().
template <typename Done>
inline bool Spin(Done&& done) {
    if (done()) {
        return true;
    }
    const auto until = std::chrono::steady_clock::now() + SpinTime();
    for (unsigned spins = 1;; ++spins) {
        Relax();
        if (done()) {
            return true;
        }
        if (!(spins & 63) && std::chrono::steady_clock::now() >= until) {
            return false;
        }
    }
}

class Event {
public:
    /// Sleeps until done(), or for `limit` at most when it is not zero; returns done().
    template <typename Done>
    bool Wait(Done&& done, std::chrono::nanoseconds limit = {}) {
#if defined(__linux__)
        timespec time{};
        time.tv_sec = static_cast<time_t>(limit.count() / 1000000000);
        time.tv_nsec = static_cast<long>(limit.count() % 1000000000);
        while (!done()) {
            const std::uint32_t seen = sequence.load(std::memory_order_acquire);
            waiters.fetch_add(1, std::memory_order_seq_cst);
            std::atomic_thread_fence(std::memory_order_seq_cst);
            if (!done()) {
                syscall(SYS_futex, reinterpret_cast<std::uint32_t*>(&sequence), FUTEX_WAIT_PRIVATE, seen,
                        limit.count() > 0 ? &time : nullptr, nullptr, 0);
            }
            waiters.fetch_sub(1, std::memory_order_release);
            if (limit.count() > 0) {
                return done();
            }
        }
        return true;
#else
        while (!done()) {
            std::this_thread::sleep_for(std::chrono::microseconds(50));
            if (limit.count() > 0) {
                return done();
            }
        }
        return true;
#endif
    }

    /// After the change that may end a wait.
    void Notify() noexcept {
#if defined(__linux__)
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (waiters.load(std::memory_order_acquire) != 0) {
            sequence.fetch_add(1, std::memory_order_release);
            syscall(SYS_futex, reinterpret_cast<std::uint32_t*>(&sequence), FUTEX_WAKE_PRIVATE, INT_MAX, nullptr,
                    nullptr, 0);
        }
#endif
    }

private:
    static_assert(sizeof(std::atomic<std::uint32_t>) == sizeof(std::uint32_t));
    alignas(64) std::atomic<std::uint32_t> sequence{0};
    std::atomic<std::uint32_t> waiters{0};
};

/// The usual wait.
template <typename Done>
inline void SpinThenWait(Event& event, Done&& done) {
    if (!Spin(done)) {
        event.Wait(done);
    }
}

} // namespace Gow3Wait
