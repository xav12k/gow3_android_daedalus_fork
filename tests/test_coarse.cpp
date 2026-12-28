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
    void Play(double length, double ms, unsigned rate, std::array<double, 5> share = {1, 0.85, 0.75, 0.68, 0.58}) {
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
    for (const char* name : Gow3Coarse::Names) assert(name && *name);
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
        p.Play(300, 34, 30, {1, 0.6, 0.5, 0.4, 0.35});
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
    { // The hot phone of 2026-12-26: even less detail, and it stays there.
        Phone p;
        p.Play(120, 46, 30);
        assert(p.control.Level() == 3 && p.changes == 3);
    }
    { // The match of 2026-12-26: the phone slows the chip down to less than half. The last level, soon.
        Phone p;
        p.Play(60, 36, 30);
        assert(p.control.Level() == 1);
        p.Play(4.5, 90, 30);
        assert(p.control.Level() == 4);
        p.Play(60, 90, 30);
        assert(p.control.Level() == 4 && p.changes == 3);
        p.Play(12, 50, 30); // still slow, but not that much: the wrestlers are sharp again, the arena is not
        assert(p.control.Level() == 3);
        p.Play(60, 30, 30); // cooler again
        assert(p.control.Level() <= 1);
    }
    { // Frame generation: only with room for it, and it ends when the chip gets late.
        Gow3Coarse::Extra extra;
        double t = 0;
        const auto play = [&](int windows, double ms) {
            int changes = 0;
            for (int i = 0; i < windows; ++i) changes += extra.Window(t += 1, ms, 33.3);
            return changes;
        };
        assert(play(300, 35) == 0 && !extra.Allowed()); // the match that got slower
        assert(play(300, 27) == 0);                     // in time, but not with 5 ms more
        assert(play(4, 22) == 0 && play(1, 30) == 0 && play(4, 22) == 0 && play(1, 22) == 1 && extra.Allowed());
        assert(play(100, 28) == 0);                     // they cost 6: learned when they started
        assert(play(1, 34) == 0 && play(1, 28) == 0 && play(2, 34) == 1 && !extra.Allowed()); // a heavier scene
        assert(extra.Reserve() > 5 && extra.Reserve() < 6);
        assert(play(18, 25) == 0 && play(12, 25) == 1 && extra.Allowed()); // back as soon as it is over (2026-12-28: nine minutes)
        assert(extra.Reserve() == 0);
        // The phone slows the chip down for a while: that says nothing about their cost, they come back afterwards.
        Gow3Coarse::Extra slowed;
        double s = 0;
        const auto chip = [&](int windows, double ms) {
            int changes = 0;
            for (int i = 0; i < windows; ++i) changes += slowed.Window(s += 1, ms, 33.3);
            return changes;
        };
        assert(chip(30, 23) == 1 && slowed.Allowed() && chip(70, 27) == 0);
        assert(chip(10, 61) == 1 && !slowed.Allowed() && chip(30, 24) == 1 && slowed.Allowed());
        // The game is late although the chip has room: a hitch is nothing, a hot phone ends them until it is even again.
        Gow3Coarse::Extra hot;
        double at = 1000;
        const auto pace = [&](int windows, double part) {
            int changes = 0;
            for (int i = 0; i < windows; ++i) changes += hot.Window(at += 1, 22, 33.3, part);
            return changes;
        };
        assert(pace(30, 1.0) == 1 && hot.Allowed());
        for (int i = 0; i < 20; ++i) assert(pace(1, 0.6) == 0 && pace(3, 1.0) == 0);
        assert(pace(60, 0.86) == 0 && hot.Allowed()); // 26 pictures of the game: 52 with them
        assert(pace(5, 0.8) == 1 && !hot.Allowed());
        assert(pace(300, 0.93) == 0 && pace(10, 1.0) == 1 && hot.Allowed());
        // While the arena can lose detail late is not the end, far too late is; and a new match begins at once.
        Gow3Coarse::Extra kept;
        double k = 0;
        const auto keep = [&](int windows, double ms, bool gives) {
            int changes = 0;
            for (int i = 0; i < windows; ++i) changes += kept.Window(k += 1, ms, 33.3, 1.0, gives);
            return changes;
        };
        assert(keep(30, 23, true) == 1 && keep(20, 37, true) == 0 && kept.Allowed() && keep(2, 37, false) == 1);
        kept.NewMatch();
        assert(keep(5, 20, true) == 1 && keep(2, 60, true) == 1 && !kept.Allowed());
    }
    { // 28 of 33.3 ms, but 5 more are wanted for the pictures in between: one step, and it stays while they are there.
        Gow3Coarse::Control control; Gow3Coarse::Extra extra;
        double seconds = 0; std::uint64_t gpu = 0; unsigned windows = 0; int changes = 0, on = 0;
        const std::array<double, 5> share{1, 0.85, 0.75, 0.68, 0.58};
        for (int i = 0; i < 30 * 120; ++i) {
            seconds += 1 / 30.0;
            gpu += std::uint64_t((28 * share[control.Level()] + (extra.Allowed() ? 3 : 0)) * 1e6);
            changes += control.Frame(seconds, gpu, 30, extra.Reserve());
            if (windows != control.Windows()) {
                windows = control.Windows();
                on += extra.Window(seconds, control.Milliseconds(), control.Budget(), 1.0, control.Level() < 3);
            }
        }
        assert(extra.Allowed() && on == 1 && control.Level() == 1 && changes == 1);
    }
    std::puts("coarse shading: OK");
}
