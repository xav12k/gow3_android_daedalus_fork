// A graphics chip that got stuck at a low speed (gpu/shim/gow3_chip_rescue.h). The chip is made up: nothing here waits.
#undef NDEBUG
#include "gow3_chip_rescue.h"
#include "gow3_chip_speed.h"
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>
using Gow3Chip::Do;

struct Match {
    Gow3Chip::Rescue rescue;
    double seconds = 0;
    std::vector<Do> done;
    std::string log;
    void Play(int windows, double ms) {
        for (int i = 0; i < windows; ++i) {
            const Do what = rescue.Window(seconds += 1, ms, 33.3);
            if (what != Do::Nothing) done.push_back(what);
            if (*rescue.Said()) log += std::string(rescue.Said()) + "; ";
        }
    }
};

int main() {
    { // The match of 2026-12-28: 25 ms, then 68. Full speed helps, and is given back.
        Match m;
        m.Play(300, 25);
        m.Play(20, 33); // a heavier scene is nothing
        assert(m.done.empty());
        m.Play(1, 68); m.Play(1, 25); m.Play(1, 68); m.Play(5, 25); // a hitch
        assert(m.done.empty());
        m.Play(2, 68);
        assert(m.done == std::vector{Do::FullSpeed});
        m.Play(80, 26);
        assert(m.done.size() == 1);
        m.Play(40, 26);
        assert((m.done == std::vector{Do::FullSpeed, Do::Normal}));
    }
    { // Full speed does not help, the rest does.
        Match m;
        m.Play(30, 25); m.Play(2, 68); m.Play(4, 68);
        assert((m.done == std::vector{Do::FullSpeed, Do::Rest}));
        m.Play(100, 25);
        assert(m.done.size() == 2 && m.log.find("after the rest") != std::string::npos);
        m.Play(6, 70); // the next time it is tried again
        assert(m.done.size() == 4);
    }
    { // Nothing helps: a try a minute, not for ever, and what is usual does not become 68.
        Match m;
        m.Play(30, 25); m.Play(60, 68);
        assert(m.done.size() == 2);
        m.Play(3000, 68);
        assert(m.done.size() == 2 * Gow3Chip::Rescue::MostTries && m.rescue.Usual() < 26);
        m.Play(5, 25);
        assert(m.log.find("by itself") != std::string::npos);
    }
    { // The match ends at full speed: given back.
        Match m;
        m.Play(30, 25); m.Play(2, 68);
        assert(m.rescue.Leave() == Do::Normal && m.rescue.Leave() == Do::Nothing);
        m.Play(2, 68);
        assert(m.done.size() == 2);
    }
    { // A game that is slow from the start: nothing is known.
        Match m;
        m.Play(600, 68);
        assert(m.done.empty());
    }
    assert(gow3_chip_full_speed(0) != 0); // no such chip here
    std::puts("chip rescue: OK");
}
