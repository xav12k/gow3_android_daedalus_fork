// SPDX-License-Identifier: GPL-2.0-or-later
// Labels the recording thread writes later (gpu/shim/gow3_labels.h): a queue may go on when its label is on the way, but
// never because of a label that the game has seen and cleared already.
#include "gow3_labels.h"

#include <cassert>
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>

namespace {
/// The recording thread: runs what it is given, in order.
class Recorder {
public:
    Recorder() : thread{[this] { Run(); }} {}
    ~Recorder() {
        Post({});
        thread.join();
    }
    void Post(std::function<void()> task) {
        std::scoped_lock lock{mutex};
        tasks.push(std::move(task));
        ready.notify_one();
    }

private:
    void Run() {
        while (true) {
            std::unique_lock lock{mutex};
            ready.wait(lock, [this] { return !tasks.empty(); });
            const auto task = std::move(tasks.front());
            tasks.pop();
            lock.unlock();
            if (!task) {
                return;
            }
            task();
        }
    }
    std::mutex mutex;
    std::condition_variable ready;
    std::queue<std::function<void()>> tasks;
    std::thread thread;
};
} // namespace

int main() {
    Gow3Labels::Deferred labels;
    std::uint32_t value = 7;

    // The newest label of an address counts, and labels of 8 bytes are read by halves.
    const auto first = labels.Add(0x1000, 1, 4), second = labels.Add(0x1000, 2, 4);
    const auto wide = labels.Add(0x2000, 0x1122334455667788, 8);
    assert(labels.Find(0x1000, value) && value == 2);
    assert(labels.Find(0x2000, value) && value == 0x55667788);
    assert(labels.Find(0x2004, value) && value == 0x11223344);
    assert(!labels.Find(0x1004, value) && !labels.Find(0x2008, value) && !labels.Find(0xffc, value));
    assert(labels.Overlaps(0xffc, 8) && labels.Overlaps(0x2007, 1) && !labels.Overlaps(0xffc, 4) && !labels.Overlaps(0x2008, 64));
    labels.Begin(first);
    assert(labels.Find(0x1000, value) && value == 2);
    labels.Begin(second);
    assert(!labels.Find(0x1000, value) && labels.Find(0x2000, value) && !labels.Empty());
    labels.Begin(wide);
    assert(!labels.Find(0x2000, value) && labels.Empty() && !labels.Overlaps(0, ~0ull));

    // The game waits for a label, clears it and uses it again: from then on it must not count as on the way.
    Recorder recorder;
    std::atomic<std::uint32_t> label{0};
    const auto address = reinterpret_cast<std::uint64_t>(&label);
    unsigned coming = 0;
    for (unsigned round = 0; round < 200000; ++round) {
        const auto number = labels.Add(address, 1, 4);
        recorder.Post([&labels, &label, number] {
            labels.Begin(number);
            label.store(1, std::memory_order_relaxed);
        });
        // A queue that waits now goes on, or finds the value in memory.
        const bool found = labels.Find(address, value) && value == 1;
        coming += found;
        while (label.load(std::memory_order_relaxed) != 1) { // the game
            Gow3Labels::Rest(reinterpret_cast<const std::uint32_t*>(&label), 0);
            std::this_thread::yield();
        }
        std::atomic_thread_fence(std::memory_order_seq_cst);
        label.store(0, std::memory_order_relaxed);
        assert(!labels.Find(address, value) && labels.Empty());
    }
    std::printf("labels ok, %u of 200000 were on the way\n", coming);
}
