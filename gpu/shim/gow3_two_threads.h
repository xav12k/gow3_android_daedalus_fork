// SPDX-License-Identifier: GPL-2.0-or-later
// Two threads for the drawing (vk_draw_pipe.h) as Bloodborne-Android ships it: one reads the game's
// commands, the other prepares the draws. New for WWE 2K23, so with GOW3_DRAW_PIPE=try the speed test
// switches it on in a match (Gow3Tune::TwoThreads) and keeps it when it is faster. What it is doing stands
// in the file GOW3_DRAW_PIPE_STATE: when the game ends while it is tried, run-bionic.sh leaves it off the
// next time.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace Gow3TwoThreads {

/// GOW3_DRAW_PIPE=try: the thread exists, and Gow3Tune::TwoThreads says whether it gets work.
inline bool OnTrial() {
    static const bool trial = [] {
        const char* env = std::getenv("GOW3_DRAW_PIPE");
        return env && std::string_view{env} == "try";
    }();
    return trial;
}

/// "trying", "kept" or "off", for the next start.
inline void Note(const char* state) {
    const char* path = std::getenv("GOW3_DRAW_PIPE_STATE");
    if (!path || !*path) {
        return;
    }
    if (std::FILE* file = std::fopen(path, "w")) {
        std::fprintf(file, "%s\n", state);
        std::fclose(file);
    }
}

} // namespace Gow3TwoThreads

/// The same for the setting that the duel tries (gow3_speed_test.h): GOW3_LABEL_TRIAL is its file, none: it is not tried.
namespace Gow3LabelTrial {

inline const char* const path = std::getenv("GOW3_LABEL_TRIAL");

inline bool Wanted() {
    return path && *path;
}
inline void Note(const char* state) {
    if (std::FILE* file = Wanted() ? std::fopen(path, "w") : nullptr) {
        std::fprintf(file, "%s\n", state);
        std::fclose(file);
    }
}

} // namespace Gow3LabelTrial
