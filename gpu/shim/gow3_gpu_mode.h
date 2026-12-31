// SPDX-License-Identifier: GPL-2.0-or-later
// An Adreno chip draws a pass in tiles, in its own small memory, or straight into the memory of the phone. Tiles save memory traffic,
// but every triangle is worked on twice, and a match of WWE 2K23 has many triangles in a small picture. Turnip guesses which is
// better, from the number of pixels. Here the phone measures it: in a match the three ways are tried in turns, by the time the chip
// works for a draw, and what is clearly faster stays on. Turnip reads the way from the file in TU_DEBUG_FILE whenever that changes;
// a driver that does not know it stays as it is, and the measurement then finds no difference.
//
// The result is kept for the next start (GOW3_GPU_MODE_STATE, read by run-bionic.sh). No files and no counters in Test, so it can be
// tested (tests/test_gpu_mode.cpp).
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "gow3_speed_test.h"

namespace Gow3GpuMode {

/// What stands in the file, for the driver's own choice, straight and tiles.
constexpr std::array<const char*, 3> Words{"", "sysmem", "gmem"};

class Test {
public:
    /// Once per picture. `gpu_ns`: how long the chip has worked, a counter that only grows. Returns the way for it, a place in Words.
    std::uint32_t Frame(double seconds, std::uint64_t draws, std::uint64_t shown, std::uint64_t gpu_ns) {
        Gow3SpeedTest::Duel& duel = second ? tiles : straight;
        const Gow3SpeedTest::Duel::Counters now{
            .seconds = seconds, .draws = draws, .shown = shown,
            .free_ns = static_cast<std::uint64_t>(seconds * 1e9) - gpu_ns}; // what counts is the time that is not free
        std::uint32_t way = duel.Frame(now);
        if (duel.Done() && !second) {
            second = true;
            tiles = {"graphics chip in tiles", way, 2};
            way = tiles.Bits();
        }
        return way;
    }
    [[nodiscard]] bool Done() const noexcept {
        return second && tiles.Done();
    }
    /// Whether matches were long enough to know: else the next start tries again.
    [[nodiscard]] bool Decided() const noexcept {
        return Done() && straight.Decided() && tiles.Decided();
    }

private:
    Gow3SpeedTest::Duel straight{"graphics chip without tiles", 0, 1}, tiles{"graphics chip in tiles", 0, 2};
    bool second = false;
};

inline void Write(const char* variable, const std::string& text) {
    const char* path = std::getenv(variable);
    if (FILE* file = path && *path ? std::fopen(path, "we") : nullptr) {
        std::fputs(text.c_str(), file);
        std::fclose(file);
    }
}

/// Whether the measurement is over or not wanted (the GPU profile of a slow match waits for it).
inline bool finished = false;

/// Once per picture, on the command thread.
inline void Frame(double seconds, std::uint64_t draws, std::uint64_t shown, std::uint64_t gpu_ns) {
    static Test test;
    static const bool wanted = [] {
        const char* env = std::getenv("GOW3_GPU_MODE_TEST");
        return env && env[0] == '1' && std::getenv("TU_DEBUG_FILE");
    }();
    static std::uint32_t now = 0;
    if (!wanted || test.Done()) {
        finished = true;
        return;
    }
    if (const std::uint32_t way = test.Frame(seconds, draws, shown, gpu_ns); way != now) {
        now = way;
        Write("TU_DEBUG_FILE", std::string{Words[way]} + "\n");
    }
    if (test.Decided()) {
        const char* key = std::getenv("GOW3_GPU_MODE_KEY");
        Write("GOW3_GPU_MODE_STATE", std::string{key ? key : ""} + "\n" + (now ? Words[now] : "auto") + "\n");
        std::printf("Graphics chip mode: %s is the fastest here, it stays for the next starts too\n",
                    now == 1 ? "without tiles" : now == 2 ? "tiles" : "the driver's own choice");
        std::fflush(stdout);
    }
}

} // namespace Gow3GpuMode
