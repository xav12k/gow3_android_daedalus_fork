// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: less detail where it is seen least, and only while the graphics chip cannot keep up.
//
// In a match of WWE 2K23 the chip needs 33 to 37 ms for a picture that has 33.3 ms, and a third of that goes into
// a few pixel shaders of 3000 and more words that light the arena, the crowd and the ring. With a fragment
// shading rate of 2x1 such a shader runs once for two pixels. Edges, depth and everything drawn by other shaders
// stay as they are.
//
// Control finds out how much of it is needed: level 0 nothing, 1 two pixels, 2 four pixels. It looks at the time the
// chip works per picture, against the time a picture has. No clock and no counters in here (tests/test_coarse.cpp).
#pragma once

#include <algorithm>
#include <cstdint>
#include <utility>

namespace Gow3Coarse {

/// Pixel shaders with less code are not worth it.
constexpr std::uint32_t LongShader = 2800;

class Control {
public:
    static constexpr double Window = 1.0;   ///< seconds of one measurement
    static constexpr double TooMuch = 0.93; ///< of the time of a picture: more detail goes
    static constexpr double StillTooMuch = 0.96; ///< the same once some is gone: the second step is easier to see
    static constexpr double Plenty = 0.70;  ///< there is room: detail comes back
    static constexpr double Settle = 0.5;   ///< after a change the pictures in flight still have the old level
    static constexpr int Levels = 2;

    /// Once per picture. `gpu_ns`: a counter that only grows. `rate`: pictures per second that are wanted, 0: none.
    /// Returns whether the level changed.
    bool Frame(double seconds, std::uint64_t gpu_ns, unsigned rate) {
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
        settling = false;
        Begin(seconds, gpu_ns);
        if (!enough) {
            return false;
        }
        last_ms = ms;
        last_budget = budget;
        since_drop += Window;
        if (ms > budget * (level ? StillTooMuch : TooMuch)) {
            quiet = 0;
            if (level == Levels) {
                return false;
            }
            // It came back too early: wait longer the next time, so the picture does not change all the time.
            if (since_drop < 10.0) {
                patience = std::min(patience * 2, 128.0);
            }
            ++level;
            settling = true;
            return true;
        }
        if (level && ms < budget * Plenty) {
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

    [[nodiscard]] int Level() const noexcept {
        return level;
    }
    [[nodiscard]] double Milliseconds() const noexcept {
        return last_ms;
    }
    [[nodiscard]] double Budget() const noexcept {
        return last_budget;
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
    unsigned last_rate = 0, frames = 0;
    std::uint64_t first_ns = 0;
    double start = 0, quiet = 0, patience = Patience, since_drop = 1e9, last_ms = 0, last_budget = 0;
};

} // namespace Gow3Coarse
