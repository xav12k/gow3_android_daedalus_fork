// The two drawing threads (vk_draw_pipe.h) and their waits (gow3_wait.h): every packet runs once, in order and
// whole, also around the end of the ring; Drain() waits for all of them, and a packet counts as run only after
// it has run.
#include "video_core/renderer_vulkan/vk_draw_pipe.h"
#include <cassert>
#include <cstdio>
#include <random>
#include <vector>

namespace Common {
void SetCurrentThreadName(const char*) {}
} // namespace Common
void assert_fail_impl() { std::abort(); }
[[noreturn]] void unreachable_impl() { std::abort(); }

namespace {
struct Seen {
    std::uint64_t next = 0, bytes = 0;
    std::atomic<std::uint64_t> done{0};
    bool slow = false;
};
void Run(void* context, const u8* data, u32 size) {
    auto& seen = *static_cast<Seen*>(context);
    std::uint64_t number;
    std::memcpy(&number, data, sizeof(number));
    assert(number == seen.next++);
    for (u32 i = sizeof(number); i < size; ++i) {
        assert(data[i] == u8(number * 31 + i));
    }
    seen.bytes += size;
    if (seen.slow && number % 97 == 0) {
        std::this_thread::sleep_for(std::chrono::microseconds(300));
    }
    seen.done.store(number + 1, std::memory_order_release);
}
} // namespace

int main() {
    for (const bool slow : {false, true}) {
        Seen seen;
        seen.slow = slow;
        Vulkan::DrawPipe pipe{&Run, &seen};
        std::mt19937 random{7};
        std::uint64_t bytes = 0;
        const std::uint64_t packets = slow ? 20000 : 60000;
        for (std::uint64_t n = 0; n < packets; ++n) {
            const u32 size = 8 + random() % (n % 50 == 0 ? 200000 : 3000);
            const u64 number = pipe.NextPacket();
            u8* out = pipe.Begin(size);
            std::memcpy(out, &n, sizeof(n));
            for (u32 i = sizeof(n); i < size; ++i) {
                out[i] = u8(n * 31 + i);
            }
            pipe.Commit(size);
            bytes += size;
            assert(number == n + 1);
            // Never "run" before it has run.
            if (pipe.ReachedPacket(number)) {
                assert(seen.done.load(std::memory_order_acquire) >= number);
            }
            const auto what = random() % 200;
            if (what == 0) {
                pipe.Drain();
                assert(pipe.Idle() && seen.done.load() == n + 1 && pipe.ReachedPacket(number));
            } else if (what == 1) {
                std::this_thread::sleep_for(std::chrono::microseconds(random() % 200)); // stage B falls asleep
            }
        }
        pipe.Drain();
        assert(seen.next == packets && seen.bytes == bytes);
    }

    // Two threads that wait for each other in turns: a lost wake-up would hang here.
    Gow3Wait::Event a, b;
    std::atomic<int> turn{0};
    constexpr int Rounds = 20000;
    std::thread other([&] {
        for (int i = 0; i < Rounds; ++i) {
            if (i % 3) Gow3Wait::SpinThenWait(b, [&] { return turn.load() == 2 * i + 1; });
            else b.Wait([&] { return turn.load() == 2 * i + 1; });
            turn.store(2 * i + 2);
            a.Notify();
        }
    });
    for (int i = 0; i < Rounds; ++i) {
        turn.store(2 * i + 1);
        b.Notify();
        a.Wait([&] { return turn.load() == 2 * i + 2; });
    }
    other.join();
    // A wait with a limit comes back.
    assert(!a.Wait([] { return false; }, std::chrono::milliseconds(2)));
    std::puts("draw pipe ok");
}
