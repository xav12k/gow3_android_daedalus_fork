// SPDX-License-Identifier: GPL-2.0-or-later
// Labels: the values in memory with which the queues of the console's GPU wait for each other and for the CPU.
//
// Deferred: the command thread does not write a label itself, it would first have to wait until the recording
// thread has caught up and every copy of guest memory before the label is done (8 times per picture in a match of
// WWE 2K23, 5 to 6 ms in all). The recording thread writes it when it comes to that point. A queue that waits for
// such a label can go on at once: everything it decodes from here on is recorded behind it, and there is only one
// queue on the phone's GPU, so the order is kept. The CPU of the game sees the label when it is written.
//
// Rest: while every queue waits for a value that somebody has yet to write, asking again and again keeps a core at
// full power. On ARM the core sleeps until that value changes or an event comes ("wait for event"), at most about
// 100 us, and goes on without the scheduler of the phone, which still counts the time as work: the clocks stay up.
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>

namespace Gow3Labels {

class Deferred {
public:
    /// Command thread: a label another thread will write, in order with the others. `Begin(number)` is for that thread.
    std::uint64_t Add(std::uint64_t address, std::uint64_t value, std::uint32_t bytes) {
        Drop();
        labels.push_back({address, value, bytes, ++issued});
        return issued;
    }

    /// Writing thread, right before it writes the label. From here on memory is asked: the game may use the label
    /// again as soon as it has seen it.
    void Begin(std::uint64_t number) noexcept {
        begun.store(number, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_seq_cst);
    }

    /// Command thread: what will stand at `address`, if a label for it is still to be written.
    bool Find(std::uint64_t address, std::uint32_t& value) {
        Drop();
        for (auto label = labels.rbegin(); label != labels.rend(); ++label) {
            if (address >= label->address && address + 4 <= label->address + label->bytes) {
                value = static_cast<std::uint32_t>(label->value >> ((address - label->address) * 8));
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool Empty() const noexcept {
        return labels.empty();
    }

    /// Whether a label still to be written lies in these bytes: whoever writes or reads them has to wait for it.
    bool Overlaps(std::uint64_t address, std::uint64_t bytes) {
        Drop();
        for (const Label& label : labels) {
            if (address < label.address + label.bytes && label.address < address + bytes) {
                return true;
            }
        }
        return false;
    }

private:
    struct Label {
        std::uint64_t address, value;
        std::uint32_t bytes;
        std::uint64_t number;
    };

    void Drop() {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        const std::uint64_t written = begun.load(std::memory_order_relaxed);
        while (!labels.empty() && labels.front().number <= written) {
            labels.pop_front();
        }
    }

    std::deque<Label> labels;
    std::uint64_t issued = 0;
    std::atomic<std::uint64_t> begun{0};
};

/// Rests while `*address` holds `seen`. May return at any time: ask again. False where a core cannot do that.
inline bool Rest(const std::uint32_t* address, std::uint32_t seen) {
#if defined(__aarch64__)
    std::uint32_t now;
    // The first two clear what is left of an earlier event, or the wait would end at once (as the kernel's __cmpwait does it).
    // The load arms the monitor: a write to these 64 bytes by any core ends the wait. No clrex behind it: on some cores that is
    // an event itself, and the next wait would not rest at all (the logs of 2026-12-26: half of the thread's time for nothing).
    __asm__ volatile("sevl\n\twfe\n\tldaxr %w0, [%1]" : "=&r"(now) : "r"(address) : "memory");
    if (now == seen) {
        __asm__ volatile("wfe" : : : "memory");
    }
    return true;
#else
    (void)address;
    (void)seen;
    return false;
#endif
}

/// Half a microsecond of almost nothing: for a wait on more than one place.
inline void Pause() {
#if defined(__aarch64__)
    for (int i = 0; i < 40; ++i) {
        __asm__ volatile("isb" : : : "memory");
    }
#endif
}

/// Wakes cores that rest, after something else they wait for has changed (new work, for example).
inline void Wake() {
#if defined(__aarch64__)
    __asm__ volatile("dsb ishst\n\tsev" : : : "memory");
#endif
}

} // namespace Gow3Labels
