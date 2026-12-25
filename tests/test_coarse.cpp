// When the arena loses detail and gets it back (gpu/shim/gow3_coarse.h). The chip is made up: level 1 takes a share
// of its time away, level 2 more. Nothing here waits.
#undef NDEBUG
#include "gow3_coarse.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <vector>

struct Phone {
    Gow3Coarse::Control control;
    double seconds = 100;
    std::uint64_t gpu = 5'000'000'000ull;
    int changes = 0;
    int most = 0;
    // `ms`: at full detail; pictures come at the rate, or as fast as the chip can.
    void Play(double length, double ms, unsigned rate, std::array<double, 3> share = {1, 0.85, 0.75}) {
        for (const double end = seconds + length; seconds < end;) {
            const double needed = ms * share[control.Level()];
            seconds += std::max(needed, rate ? 1000.0 / rate : 1.0) / 1000;
            gpu += std::uint64_t(needed * 1e6);
            changes += control.Frame(seconds, gpu, rate);
            most = std::max(most, control.Level());
        }
    }
};

int main() {
    { // The match of 2026-12-25: 34.5 ms of 33.3. One step is enough, and it stays: no back and forth.
        Phone p;
        p.Play(60, 34.5, 30);
        assert(p.control.Level() == 1 && p.changes == 1);
    }
    { // One step is not enough.
        Phone p;
        p.Play(60, 40, 30);
        assert(p.control.Level() == 2 && p.changes == 2);
    }
    { // Fast enough: never.
        Phone p;
        p.Play(60, 28, 30);
        p.Play(60, 10, 60);
        assert(p.changes == 0);
    }
    { // A close-up in between, then a light scene: detail comes back.
        Phone p;
        p.Play(20, 37, 30);
        assert(p.control.Level() == 1);
        p.Play(20, 20, 30);
        assert(p.control.Level() == 0 && p.changes == 2);
    }
    { // The picture must not change all the time, even when a step takes more away than expected.
        Phone p;
        p.Play(300, 34, 30, {1, 0.6, 0.5});
        assert(p.changes <= 14);
    }
    { // Back in the menu (another rate): full detail at once.
        Phone p;
        p.Play(20, 40, 30);
        assert(p.control.Level() == 2);
        p.Play(0.02, 9, 60);
        assert(p.control.Level() == 0);
    }
    { // Loading: a picture every second says nothing. No limit: nothing to compare with.
        Phone p;
        for (int i = 0; i < 30; ++i) {
            p.seconds += 1;
            p.gpu += 200'000'000;
            assert(!p.control.Frame(p.seconds, p.gpu, 30));
        }
        p.Play(20, 50, 0);
        assert(p.most == 0);
    }
    { // Frame generation: only when the detail is gone and the chip is still late, and longer each time.
        Gow3Coarse::Extra extra;
        double t = 0;
        const auto play = [&](int windows, double ms, bool least) {
            int changes = 0;
            for (int i = 0; i < windows; ++i) changes += extra.Window(t += 1, ms, 33.3, least);
            return changes;
        };
        assert(play(100, 40, false) == 0 && extra.Allowed()); // first the detail
        assert(play(100, 32, true) == 0 && extra.Allowed());  // in time
        assert(play(2, 36, true) == 0 && play(1, 30, true) == 0 && play(2, 36, true) == 0); // a short moment
        assert(play(1, 36, true) == 1 && !extra.Allowed() && extra.Seconds() == 20);
        assert(play(19, 28, true) == 0 && play(1, 28, true) == 1 && extra.Allowed());
        assert(play(3, 36, true) == 1 && !extra.Allowed() && extra.Seconds() == 40);
        assert(play(40, 28, true) == 1 && play(3, 36, true) == 1 && extra.Seconds() == 80);
        assert(play(80, 28, true) == 1 && play(3, 36, true) == 1 && extra.Seconds() == 160);
        assert(play(160, 28, true) == 1 && play(3, 36, true) == 1 && extra.Seconds() == 160);
        assert(play(160, 28, true) == 1 && play(70, 28, true) == 0 && play(3, 36, true) == 1 && extra.Seconds() == 20);
    }
    std::puts("coarse shading: OK");
}
