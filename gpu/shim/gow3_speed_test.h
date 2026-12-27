// The phone finds its fastest settings itself: once a match runs, every speed-up of Gow3Tune is switched on
// alone, then all together, a few seconds each, and measured. The fastest set stays on, and the log says
// what each of them brought and where the time goes ("Speed test: ..." lines). One log of one match then
// answers what otherwise takes a build for each question. With a single step nothing is tried and nothing
// changes: it only measures. (On 2026-12-25 a try compared two scenes of a match with each other and left the
// slower setting on: a try needs steps that differ by more than scenes do.)
//
// GOW3_SPEED_TEST=1 turns it on, GOW3_TUNE=<bits> is what stays on in every step. Frame() runs on the GPU
// command thread at the start of every frame. No clock and no counters in here: they come in, so the test
// can be tested (tests/test_speed_test.cpp).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>

namespace Gow3SpeedTest {

/// Counters that only grow (Gow3Stats), and the time.
struct Counters {
    double seconds = 0;
    std::uint64_t shown = 0, draws = 0, reduced = 0, submits = 0;
    std::uint64_t gpu_ns = 0, cpu_us = 0, second_ns = 0; ///< second_ns: the second drawing thread
    std::uint64_t fences_ns = 0, ticks_ns = 0, submit_ns = 0, display_ns = 0, readback_ns = 0;
};

struct Step {
    const char* name;
    std::uint32_t bits;
};

/// What the caller does this frame besides applying Bits().
enum class Action { None, Profile, ProfileEnd, Describe };

template <std::size_t N>
class Test {
public:
    static constexpr double Settle = 1.5, Measure = 5.0;  ///< seconds of each step
    static constexpr double Steady = 40.0;                ///< a match runs this long before the start
    static constexpr double Threads = 6.0;                ///< the command thread is measured at the end
    static constexpr double Profile = 4.0;                ///< and then the passes
    static constexpr double Heavy = 500;                  ///< draws per frame: a match, not a menu

    /// The first and the last step are the same (nothing new on): the phone gets warm and the camera moves,
    /// so what the speed-ups bring is measured against both. `used`: only the first of the steps.
    explicit Test(const std::array<Step, N>& steps_, std::uint32_t everything_, std::size_t used_ = N)
        : steps{steps_}, everything{everything_}, used{used_}, bits{steps_[0].bits} {}

    [[nodiscard]] std::uint32_t Bits() const noexcept {
        return bits;
    }
    /// Waits are listed by place during the first step.
    [[nodiscard]] bool Diagnose() const noexcept {
        return phase == Phase::Step && index == 0;
    }
    [[nodiscard]] bool Done() const noexcept {
        return phase == Phase::Done;
    }

    Action Frame(const Counters& now) {
        switch (phase) {
        case Phase::Waiting:
            if (now.seconds - from.seconds < 1.0) {
                return Action::None;
            }
            if (now.shown <= from.shown || double(now.draws - from.draws) / double(now.shown - from.shown) < Heavy) {
                heavy_since = now.seconds;
            }
            from = now;
            if (now.seconds - heavy_since >= Steady) {
                if (used == 1) {
                    std::printf("Speed test: a match runs, it is measured for %.0f seconds\n",
                                Settle + Measure + Threads + Profile);
                } else {
                    std::printf("Speed test: a match runs, %zu settings are tried for %.0f seconds\n", used,
                                double(used) * (Settle + Measure));
                }
                index = 0;
                Start(now);
            }
            return Action::None;
        case Phase::Step:
            if (!measuring) {
                if (now.seconds - from.seconds >= Settle) {
                    measuring = true;
                    from = now;
                }
                return Action::None;
            }
            if (now.seconds - from.seconds < Measure) {
                return Action::None;
            }
            fps[index] = Print(steps[index].name, now);
            if (++index < used) {
                Start(now);
                return Action::None;
            }
            if (used > 1) {
                Choose();
            }
            phase = Phase::Profile;
            measuring = false;
            from = now;
            return Action::Describe;
        case Phase::Profile:
            if (!measuring) {
                if (now.seconds - from.seconds < Threads) {
                    return Action::None;
                }
                measuring = true;
                from = now;
                return Action::Profile;
            }
            if (now.seconds - from.seconds < Profile) {
                return Action::None;
            }
            phase = Phase::Done;
            return Action::ProfileEnd;
        case Phase::Done:
            break;
        }
        return Action::None;
    }

private:
    enum class Phase { Waiting, Step, Profile, Done };

    void Start(const Counters& now) {
        phase = Phase::Step;
        measuring = false;
        bits = steps[index].bits;
        from = now;
    }

    double Print(const char* name, const Counters& now) const {
        const double seconds = now.seconds - from.seconds;
        const double frames = double(std::max<std::uint64_t>(now.shown - from.shown, 1));
        const auto ms = [&](std::uint64_t to, std::uint64_t since) { return double(to - since) / 1e6 / frames; };
        std::printf("Speed test: %-22s %5.1f FPS; each frame: graphics chip %.1f ms, command thread %.1f ms, second "
                    "thread %.1f ms; waits: "
                    "chip %.1f, copies %.1f, queue %.1f, display %.1f, read back %.1f ms; %.0f draws (%.0f small), "
                    "%.0f submissions\n",
                    name, frames / seconds, ms(now.gpu_ns, from.gpu_ns),
                    double(now.cpu_us - from.cpu_us) / 1e3 / frames, ms(now.second_ns, from.second_ns),
                    ms(now.ticks_ns, from.ticks_ns),
                    ms(now.fences_ns, from.fences_ns), ms(now.submit_ns, from.submit_ns),
                    ms(now.display_ns, from.display_ns), ms(now.readback_ns, from.readback_ns),
                    double(now.draws - from.draws) / frames, double(now.reduced - from.reduced) / frames,
                    double(now.submits - from.submits) / frames);
        std::fflush(stdout);
        return frames / seconds;
    }

    void Choose() {
        const double before = (fps[0] + fps[used - 1]) / 2;
        std::size_t best = 0;
        double best_fps = before;
        for (std::size_t i = 1; i + 1 < used; ++i) {
            // The set with everything on wins when it is as good as the best.
            const double value = fps[i] * (steps[i].bits == everything ? 1.03 : 1.0);
            if (value > best_fps * (best == 0 ? 1.02 : 1.0)) {
                best = i;
                best_fps = value;
            }
        }
        bits = steps[best].bits;
        std::printf("Speed test: done, %.1f FPS before, \"%s\" stays on with %.1f FPS\n", before, steps[best].name,
                    best ? fps[best] : before);
        std::fflush(stdout);
    }

    std::array<Step, N> steps;
    std::array<double, N> fps{};
    std::uint32_t everything;
    std::size_t used;
    std::uint32_t bits = 0;
    Phase phase = Phase::Waiting;
    std::size_t index = 0;
    bool measuring = false;
    Counters from{};
    double heavy_since = 0;
};

/// Two settings in turns, many times, so that both see the same scenes and the same heat. What counts is the time the
/// command thread is busy for a draw: the pictures per second hide it when there is a limit, and the number of draws
/// changes with every camera. The new setting stays on only when it wins clearly, and most of the pairs.
class Duel {
public:
    static constexpr double Settle = 0.75, Measure = 2.25; ///< seconds of each turn
    static constexpr unsigned Pairs = 8, MostTries = 40;
    static constexpr double Heavy = 400; ///< draws per picture: a match, no menu and no loading
    static constexpr double Clearly = 0.96;

    struct Counters {
        double seconds = 0;
        std::uint64_t draws = 0, shown = 0, free_ns = 0; ///< free_ns: the command thread waits for the game, the chip or the screen
    };

    Duel(const char* name_, std::uint32_t old_, std::uint32_t new_) : name{name_}, bits{old_, new_} {}

    [[nodiscard]] bool Done() const noexcept {
        return done;
    }
    [[nodiscard]] std::uint32_t Bits() const noexcept {
        return bits[turn];
    }
    /// Done, and there was enough of a match to know.
    [[nodiscard]] bool Decided() const noexcept {
        return done && pairs == Pairs;
    }

    /// Once per picture. Returns the setting for it.
    std::uint32_t Frame(const Counters& now) {
        if (done) {
            return Bits();
        }
        if (!begun) {
            begun = true;
            from = now;
            return Bits();
        }
        const double passed = now.seconds - from.seconds;
        if (!measuring) {
            if (passed >= Settle) {
                measuring = true;
                from = now;
            }
            return Bits();
        }
        if (passed < Measure) {
            return Bits();
        }
        const double draws = double(now.draws - from.draws), shown = double(now.shown - from.shown);
        const bool match = shown > 0 && draws / shown >= Heavy && passed < Measure * 2;
        cost[turn] = match ? std::max(passed * 1e6 - double(static_cast<std::int64_t>(now.free_ns - from.free_ns)) / 1e3, 0.0) / draws : 0;
        measuring = false;
        from = now;
        // Old, new, new, old, ...: what changes slowly hits both the same.
        const bool second = halves++ % 2;
        if (!second) {
            turn ^= 1;
            return Bits();
        }
        if (cost[0] > 0 && cost[1] > 0) {
            share[pairs] = cost[1] / cost[0];
            sum[0] += cost[0];
            sum[1] += cost[1];
            ++pairs;
        }
        if (pairs == Pairs || ++tries == MostTries) {
            Finish();
        }
        return Bits();
    }

private:
    void Finish() {
        done = true;
        turn = 0;
        if (pairs < Pairs) {
            std::printf("Speed test: %s: no match was long enough, it stays off\n", name);
        } else {
            std::sort(share.begin(), share.end());
            const double middle = (share[Pairs / 2 - 1] + share[Pairs / 2]) / 2;
            turn = middle < Clearly && share[Pairs - 3] < 1.0;
            std::printf("Speed test: %s: %.1f us for a draw instead of %.1f, middle %.0f %%, best %.0f %%, worst %.0f %%: %s\n", name,
                        sum[1] / pairs, sum[0] / pairs, middle * 100, share[0] * 100, share[Pairs - 1] * 100,
                        turn ? "stays on" : "stays off");
        }
        std::fflush(stdout);
    }

    const char* name;
    std::uint32_t bits[2];
    int turn = 0;
    bool begun = false, measuring = false, done = false;
    unsigned halves = 0, pairs = 0, tries = 0;
    double cost[2]{}, sum[2]{};
    std::array<double, Pairs> share{};
    Counters from{};
};

} // namespace Gow3SpeedTest
