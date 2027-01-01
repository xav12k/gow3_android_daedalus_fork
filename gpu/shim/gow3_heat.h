// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: is the phone getting warm? From what the app writes (GameActivity.heat(), every status line): the battery's
// temperature in tenths of a degree (GOW3_BATTERY_FILE) and Android's heat forecast in thousandths, where 1000 is the
// point at which the phone lowers its clocks (GOW3_HEAT_FILE, Android 11 and newer).
// Used so that the port stops asking the graphics chip for its full speed while the phone warms up: asking for it
// kept the chip at its highest clock for 90 s at a time (gow3_chip_rescue.h), the largest single cause of heat.
#pragma once

#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace Gow3Heat {

inline int ReadNumber(const char* path) {
    if (!path || !*path) {
        return 0;
    }
    int value = 0;
    if (std::FILE* file = std::fopen(path, "r")) {
        if (std::fscanf(file, "%d", &value) != 1) {
            value = 0;
        }
        std::fclose(file);
    }
    return value;
}

/// Tenths of a degree of the battery, and the forecast in thousandths (0: not known).
struct Reading {
    int battery = 0, forecast = 0;
};

inline Reading Read() {
    static const char* const battery = std::getenv("GOW3_BATTERY_FILE");
    static const char* const forecast = std::getenv("GOW3_HEAT_FILE");
    return {ReadNumber(battery), ReadNumber(forecast)};
}

/// Warm: the forecast at 0.75 or more, or the battery at 40 degrees or more. Looked at every 2 s at most.
inline bool Warm() {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point looked{};
    static bool warm = false;
    const auto now = Clock::now();
    if (looked == Clock::time_point{} || now - looked > std::chrono::seconds(2)) {
        looked = now;
        const Reading r = Read();
        warm = r.forecast >= 750 || r.battery >= 400;
    }
    return warm;
}

} // namespace Gow3Heat
