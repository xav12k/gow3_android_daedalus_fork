// The automatic speed test (gpu/shim/gow3_speed_test.h): starts only in a match, measures each set, keeps the fastest.
#include "gow3_speed_test.h"
#include <cassert>
#include <cmath>
using namespace Gow3SpeedTest;

namespace {
constexpr std::array<Step, 5> steps{{{"before", 0}, {"a", 1}, {"b", 2}, {"all", 3}, {"before", 0}}};

struct Run {
    Test<5> test{steps, 3};
    Counters now{};
    int described = 0, started = 0, ended = 0;
    double frame = 0;
    // One frame: `fps[bits]` is how fast the phone is with each set.
    void Frame(const std::array<double, 4>& fps, unsigned draws) {
        now.seconds += 1.0 / fps[test.Bits()];
        now.shown += 1;
        now.draws += draws;
        now.gpu_ns += 20'000'000;
        const auto action = test.Frame(now);
        described += action == Action::Describe;
        started += action == Action::Profile;
        ended += action == Action::ProfileEnd;
    }
};
} // namespace

int main() {
    // Menus (230 draws) never start it.
    Run menu;
    for (int i = 0; i < 3000; ++i) menu.Frame({30, 30, 30, 30}, 230);
    assert(!menu.test.Done() && menu.test.Bits() == 0 && !menu.test.Diagnose());

    // Everything together is fastest.
    Run all;
    bool diagnosed = false;
    for (int i = 0; i < 6000 && !all.test.Done(); ++i) {
        all.Frame({20, 25, 21, 28}, 750);
        diagnosed |= all.test.Diagnose();
    }
    assert(all.test.Done() && all.test.Bits() == 3 && diagnosed && !all.test.Diagnose());
    assert(all.described == 1 && all.started == 1 && all.ended == 1);

    // One of them makes it slower: the best single one stays on.
    Run one;
    for (int i = 0; i < 6000 && !one.test.Done(); ++i) one.Frame({20, 27, 12, 15}, 750);
    assert(one.test.Done() && one.test.Bits() == 1);

    // As fast as the best single one (within 3 %): everything.
    Run same;
    for (int i = 0; i < 6000 && !same.test.Done(); ++i) same.Frame({20, 27, 20, 26.6}, 750);
    assert(same.test.Bits() == 3);

    // Nothing helps: as before.
    Run none;
    for (int i = 0; i < 6000 && !none.test.Done(); ++i) none.Frame({20, 19, 18, 19}, 750);
    assert(none.test.Done() && none.test.Bits() == 0);

    // Very slow pictures (1 FPS) and a stop of the picture do not break it.
    Run slow;
    for (int i = 0; i < 400 && !slow.test.Done(); ++i) slow.Frame({1, 1.2, 1, 2}, 750);
    assert(slow.test.Done() && slow.test.Bits() == 3);
    // Only measuring: nothing changes, and the profiles still run once.
    Test<5> alone{steps, 3, 1};
    Counters now{};
    int described = 0, started = 0, ended = 0;
    double begun = 0, done = 0;
    for (int i = 0; i < 6000 && !alone.Done(); ++i) {
        now.seconds += 1.0 / 30;
        now.shown += 1;
        now.draws += 750;
        const auto action = alone.Frame(now);
        assert(alone.Bits() == 0);
        if (!begun && alone.Diagnose()) begun = now.seconds;
        described += action == Action::Describe;
        started += action == Action::Profile;
        ended += action == Action::ProfileEnd;
        done = now.seconds;
    }
    assert(alone.Done() && described == 1 && started == 1 && ended == 1);
    assert(begun > 38 && begun < 44 && done - begun < 18);
    Run stopped;
    for (int i = 0; i < 100; ++i) { stopped.now.seconds += 1; stopped.test.Frame(stopped.now); }
    assert(stopped.test.Bits() == 0 && !stopped.test.Done());
    std::puts("speed test ok");
}
