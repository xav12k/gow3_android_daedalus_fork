// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: less detail where it is seen least, and only while the graphics chip cannot keep up.
//
// In a match of WWE 2K23 the chip needs 33 to 37 ms for a picture that has 33.3 ms, and a third of that goes into
// a few pixel shaders of 3000 and more words that light the arena, the crowd and the ring. With a fragment
// shading rate of 2x1 such a shader runs once for two pixels. Edges, depth and everything drawn by other shaders
// stay as they are.
//
// Control finds out how much of it is needed: level 0 nothing, 1 two pixels, 2 four pixels, 3 eight pixels and the
// picture enlarged for the screen the plain way (vk_presenter.cpp), 4 also the wrestlers and the passes over the whole
// picture with a quarter of the pixels: only when the phone has slowed the chip down so much that a match would run in slow
// motion (2026-12-26: 33 ms became 65 to 85). It looks at the time the chip works per picture, against the time a picture has. No clock and no counters in here (tests/test_coarse.cpp).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

namespace Gow3Coarse {

/// Pixel shaders with less code are not worth it.
constexpr std::uint32_t LongShader = 2800;
/// The same for level 4. Menus, names and the health display have less than 150 words.
constexpr std::uint32_t MiddleShader = 300;

/// For the log, one for each level.
constexpr std::array<const char*, 5> Names{"full detail", "half", "a quarter", "an eighth, plain scaling",
                                           "an eighth, the wrestlers at a quarter"};

class Control {
public:
    static constexpr double Window = 1.0;   ///< seconds of one measurement
    static constexpr double TooMuch = 0.93; ///< of the time of a picture: more detail goes
    static constexpr double StillTooMuch = 0.96; ///< the same once some is gone: the second step is easier to see
    static constexpr double FarTooMuch = 1.25;   ///< for the last step, which one sees
    static constexpr double Slowed = 1.5;        ///< the phone has slowed the chip down: two steps at once
    static constexpr double Plenty = 0.70;  ///< there is room: detail comes back
    static constexpr double PlentyLast = 0.90; ///< the same for the last step: it looks worst and saves least, so it goes first
    static constexpr double Settle = 0.5;   ///< after a change the pictures in flight still have the old level
    static constexpr int Levels = 4;
    static constexpr int LevelsForExtra = 2;     ///< so much detail may go for the pictures in between

    /// Once per picture. `gpu_ns`: a counter that only grows. `rate`: pictures per second that are wanted, 0: none.
    /// `reserve`: ms that the pictures in between (Extra) wait for, 0: they are there already or not wanted. A little less
    /// detail in the arena is seen less than 30 instead of 60. Returns whether the level changed.
    bool Frame(double seconds, std::uint64_t gpu_ns, unsigned rate, double reserve = 0) {
        if (!started || rate != last_rate || seconds < start) {
            started = true;
            last_rate = rate;
            Begin(seconds, gpu_ns);
            quiet = 0;
            // Another rate is another scene: what was needed there says nothing about this one.
            patience = Patience;
            return std::exchange(level, 0) != 0;
        }
        ++frames;
        const double passed = seconds - start;
        if (passed < Window + (settling ? Settle : 0.0)) {
            if (settling && passed >= Settle && !counted) { // measured from here on
                counted = true;
                frames = 0;
                first_ns = gpu_ns;
            }
            return false;
        }
        const double ms = frames ? double(gpu_ns - first_ns) / 1e6 / frames : 0.0;
        // A picture that comes more seldom than wanted (a loading screen) says nothing by its number.
        const bool enough = frames >= 5 && rate != 0;
        const double budget = rate ? 1000.0 / rate : 0.0;
        const double measured = passed - (settling ? Settle : 0.0), pictures = frames;
        settling = false;
        Begin(seconds, gpu_ns);
        if (!enough) {
            return false;
        }
        ++windows;
        last_ms = ms;
        last_budget = budget;
        last_fps = measured > 0 ? pictures / measured : 0.0;
        since_drop += Window;
        const bool for_extra = reserve > 0 && level < LevelsForExtra && ms + reserve > budget * TooMuch && ms <= budget * TooMuch;
        if (for_extra || ms > budget * (level ? StillTooMuch : TooMuch)) {
            quiet = 0;
            if (level == Levels || (level == Levels - 1 && ms <= budget * FarTooMuch)) {
                return false;
            }
            // It came back too early: wait longer the next time, so the picture does not change all the time.
            if (since_drop < 10.0) {
                patience = std::min(patience * 2, 128.0);
            }
            level += ms > budget * Slowed && level < Levels - 1 ? 2 : 1;
            settling = true;
            return true;
        }
        // With them on the way a step back must not take their room again: it costs up to a fifth.
        if (level && ms < budget * (level == Levels ? PlentyLast : Plenty) &&
            (reserve <= 0 || level > LevelsForExtra || ms * 1.2 + reserve < budget * TooMuch)) {
            quiet += Window;
            if (quiet >= patience) {
                quiet = 0;
                since_drop = 0;
                --level;
                settling = true;
                return true;
            }
        } else {
            quiet = 0;
        }
        return false;
    }

    /// How many measurements there were: a new one has a new Milliseconds().
    [[nodiscard]] unsigned Windows() const noexcept {
        return windows;
    }
    [[nodiscard]] int Level() const noexcept {
        return level;
    }
    [[nodiscard]] double Milliseconds() const noexcept {
        return last_ms;
    }
    [[nodiscard]] double Budget() const noexcept {
        return last_budget;
    }
    /// Pictures of the game per second.
    [[nodiscard]] double Fps() const noexcept {
        return last_fps;
    }

private:
    static constexpr double Patience = 4.0;

    void Begin(double seconds, std::uint64_t gpu_ns) {
        start = seconds;
        first_ns = gpu_ns;
        frames = 0;
        counted = false;
    }

    int level = 0;
    bool started = false, settling = false, counted = false;
    unsigned last_rate = 0, frames = 0, windows = 0;
    std::uint64_t first_ns = 0;
    double start = 0, quiet = 0, patience = Patience, since_drop = 1e9, last_ms = 0, last_budget = 0, last_fps = 0;
};

static_assert(Names.size() == Control::Levels + 1);

/// Whether there is room for the pictures in between (frame generation, motion_pass.h). They cost the chip some
/// milliseconds, and a chip that is late already makes the game slower with them (the match of 2026-12-26: 41 ms of
/// 33.3 with them, 35 without). So they start only when the chip has had that time to spare for a while, end when it
/// is late, and what they really cost is learned.
class Extra {
public:
    static constexpr int Late = 2, Ready = 5; ///< measurements in a row
    static constexpr double Slow = 0.83, Even = 0.97; ///< of the wanted pictures of the game: below the one it is late.
                                              ///< 25 of 30, as VCFG 2.38 (vcfg-labs, MIT) has it: 50 shown are smoother than 28
    static constexpr int Slowly = 4;          ///< measurements: a single hitch does not end them
    static constexpr double Room = 0.93;      ///< of the time of a picture, with the pictures in between (Control::TooMuch)
    static constexpr double SlowedDown = 1.6;
    static constexpr double FarTooLate = 1.4; ///< of the time of a picture: less detail does not help in time
    static constexpr double Cost = 5.0, LeastCost = 3.0, MostCost = 7.0, Rest = 20.0, LongestRest = 40.0, Good = 60.0;
    static constexpr int Learn = 3;           ///< measurements after they start: the same scene, so the difference is them

    /// Once per measurement of Control. `pace`: the game's own pictures, as part of the wanted ones. A hot phone slows
    /// the processor first: the chip still has room then, but the pictures in between are heat (the match of 2026-12-26:
    /// 30 pictures, then 20 to 28 for minutes with them on). `gives`: the arena can still lose detail, so late is not the end yet.
    /// What they cost was taken from the moment they ended, when the scene had got heavier: then they stayed away for up to
    /// nine minutes at 25 of 33 ms (log of 2026-12-28). Now it is measured when they start. Returns whether it changed.
    bool Window(double seconds, double ms, double budget, double pace = 1.0, bool gives = false) {
        if (!allowed) {
            ready = ms > 0 && ms + cost <= budget * Room && pace >= Even ? ready + 1 : 0;
            if (ready < Ready || seconds < until) {
                return false;
            }
            allowed = true;
            since = seconds;
            before = ms;
            late = slow = learned = 0;
            return true;
        }
        if (learned < Learn && ++learned == Learn && ms < before * SlowedDown) {
            cost = std::clamp((cost + ms - before) / 2, LeastCost, MostCost);
        }
        late = ms > budget * (gives ? FarTooLate : 1.0) ? late + 1 : 0;
        slow = pace < Slow ? std::min(slow + 2, Slowly * 2) : std::max(slow - 1, 0);
        if (late < Late && slow < Slowly * 2) {
            return false;
        }
        rest = seconds - since > Good ? Rest : std::min(rest * 2, LongestRest);
        until = seconds + rest;
        ready = 0;
        allowed = false;
        return true;
    }
    [[nodiscard]] bool Allowed() const noexcept {
        return allowed;
    }
    /// What they need, while they are not there.
    [[nodiscard]] double Reserve() const noexcept {
        return allowed ? 0.0 : cost;
    }
    /// Another match: that the last one was too heavy says nothing about it.
    void NewMatch() noexcept {
        until = 0;
        rest = Rest / 2;
        ready = 0;
    }
    /// What a picture may take at most for them to start.
    [[nodiscard]] double Needed(double budget) const noexcept {
        return budget * Room - cost;
    }

private:
    bool allowed = false;
    int late = 0, ready = 0, slow = 0, learned = 0;
    double until = 0, since = 0, before = 0, cost = Cost, rest = Rest / 2;
};

} // namespace Gow3Coarse
