// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: a graphics chip that got stuck at a low speed.
//
// In nearly every log of a slow match (26 to 28 December, an Adreno 725 and an Adreno 740) it begins the same way: the chip
// answers nothing for 0.3 to 0.5 s, and from then on the same scene takes it two to three times as long, 68 ms instead of 25,
// for minutes. The phone is not hot then (36 to 38 degrees, "heat level normal"), and after a while in a menu, where the chip has
// little to do, it is fast again. So first the driver is asked for full speed (the phone's own limits for heat stay), and
// when that does not help the chip gets a moment of rest, as in the menu. The log says what helped.
// No clock and no driver in here (tests/test_chip_rescue.cpp).
#pragma once

#include <algorithm>

namespace Gow3Chip {

enum class Do { Nothing, FullSpeed, Rest, Normal };

class Rescue {
public:
    static constexpr double Slowed = 1.7;    ///< times what it was in this match
    static constexpr double Helped = 1.35;   ///< the same: it is over
    static constexpr double TooLong = 1.2;   ///< of the time of a picture: else it does not matter
    static constexpr int Known = 8;          ///< measurements before it can be said what is normal
    static constexpr int Sure = 2;           ///< slow ones in a row
    static constexpr int Look = 4;           ///< measurements until a try is judged
    static constexpr double Hold = 90.0;     ///< seconds at full speed when that helped
    static constexpr double Again = 60.0;    ///< seconds until the next try when nothing helped
    static constexpr int MostTries = 8;

    /// Once per measurement (about a second) of a match. `ms`: work of the chip per picture, `budget`: the time a picture has.
    Do Window(double seconds, double ms, double budget) {
        const bool slow = known >= Known && ms > budget * TooLong && ms > normal * Slowed;
        const bool fine = known >= Known && ms < normal * Helped;
        said = "";
        switch (state) {
        case State::Watching:
        case State::GaveUp:
            if (!slow) {
                if (state == State::GaveUp && fine) {
                    state = State::Watching;
                    said = "fast again by itself";
                }
                if (known < Known || ms < normal * Slowed) {
                    normal = known ? normal + (ms - normal) * (known < Known ? 0.3 : 0.05) : ms;
                    known = std::min(known + 1, Known);
                }
                count = 0;
                return Do::Nothing;
            }
            if (++count < Sure || tries >= MostTries || (state == State::GaveUp && seconds < next)) {
                return Do::Nothing;
            }
            ++tries;
            count = 0;
            state = State::Speeding;
            said = "slowed down, full speed asked for";
            return Do::FullSpeed;
        case State::Speeding:
            if (++count < Look) {
                return Do::Nothing;
            }
            count = 0;
            if (fine) {
                state = State::Holding;
                next = seconds + Hold;
                said = "fast again with full speed";
                return Do::Nothing;
            }
            state = State::Resting;
            said = "still slow, a moment of rest";
            return Do::Rest;
        case State::Resting:
            if (++count < Look) {
                return Do::Nothing;
            }
            count = 0;
            state = fine ? State::Watching : State::GaveUp;
            next = seconds + Again;
            said = fine ? "fast again after the rest" : "nothing helped, the phone keeps it slow";
            return Do::Nothing;
        case State::Holding:
            if (seconds < next) {
                return Do::Nothing;
            }
            state = State::Watching;
            count = 0;
            said = "back to the speed the phone chooses";
            return Do::Normal;
        }
        return Do::Nothing;
    }
    /// No match any more. What was normal in it is kept: the next one is alike.
    Do Leave() {
        const bool full = state == State::Speeding || state == State::Holding;
        state = State::Watching;
        count = 0;
        said = "";
        return full ? Do::Normal : Do::Nothing;
    }
    [[nodiscard]] double Usual() const noexcept {
        return normal;
    }
    /// For the log, after a change; else empty.
    [[nodiscard]] const char* Said() const noexcept {
        return said;
    }

private:
    enum class State { Watching, Speeding, Resting, Holding, GaveUp } state = State::Watching;
    int known = 0, count = 0, tries = 0;
    double normal = 0, next = 0;
    const char* said = "";
};

} // namespace Gow3Chip
