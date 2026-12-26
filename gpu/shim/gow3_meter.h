// SPDX-License-Identifier: GPL-2.0-or-later
// WWE 2K23 for Android: the performance meter in the corner of the picture, drawn like the score graphics of a wrestling show in the
// blue and gold of the launcher. A slanted plate with the pictures per second, the times of the last pictures as a line, and what the
// phone does: processor, graphics chip, memory, battery temperature. gow3_overlay.cpp fills Values and calls Draw.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <functional>
#include "imgui.h"

namespace Gow3Meter {

/// The times between the last pictures on the screen (ms).
class History {
public:
    static constexpr std::size_t Size = 600;

    void Add(float ms) {
        times[next] = ms;
        next = (next + 1) % Size;
        count = std::min(count + 1, Size);
    }
    [[nodiscard]] std::size_t Count() const { return count; }
    /// 0 is the newest.
    [[nodiscard]] float Back(std::size_t i) const { return times[(next + Size - 1 - i) % Size]; }
    /// Over the last second, so that the number can be read.
    [[nodiscard]] float Milliseconds() const {
        float sum = 0.0f;
        std::size_t n = 0;
        while (n < count && sum < 1000.0f) {
            sum += Back(n++);
        }
        return n ? sum / float(n) : 0.0f;
    }
    /// "1% low": the pictures per second of the slowest hundredth of what is kept, 0 before there is enough.
    [[nodiscard]] float Low() const {
        if (count < 100) {
            return 0.0f;
        }
        auto sorted = times;
        const std::size_t worst = count / 100;
        std::partial_sort(sorted.begin(), sorted.begin() + worst, sorted.begin() + count, std::greater<>{});
        float sum = 0.0f;
        for (std::size_t i = 0; i < worst; ++i) {
            sum += sorted[i];
        }
        return 1000.0f * float(worst) / sum;
    }

private:
    std::array<float, Size> times{};
    std::size_t next = 0, count = 0;
};

struct Values {
    float fps = 0.0f, ms = 0.0f, low = 0.0f;
    float target = 0.0f;                           ///< pictures per second that are wanted, 0 unknown
    float game = 0.0f;                             ///< pictures of the game itself while others are made in between, else 0
    float cpu = -1.0f, gpu = -1.0f, ram = -1.0f;   ///< percent, negative unknown
    float battery = 0.0f;                          ///< degrees Celsius, 0 unknown
};

enum class State { Good, Low, Bad };
constexpr State Of(float fps, float target) {
    const float part = fps / (target > 0.0f ? target : 30.0f);
    return part >= 0.9f ? State::Good : part >= 0.7f ? State::Low : State::Bad;
}

inline constexpr float Height = 66.0f, PlateWidth = 126.0f, GraphWidth = 172.0f, CellWidth = 76.0f, Slant = 16.0f;
inline ImVec2 Size(bool small, float u) {
    return ImVec2((PlateWidth + GraphWidth + (small ? 0.0f : 4 * CellWidth) + Slant) * u, Height * u);
}

/// at: top left corner; u: size of one unit in pixels; opacity: of the dark plate, 0 to 1; small: without the phone's numbers.
inline void Draw(ImDrawList* draw, ImFont* title, ImFont* plain, ImVec2 at, float u, float opacity, bool small,
                 const Values& v, const History& history) {
    constexpr ImU32 Gold = IM_COL32(246, 196, 68, 255), Orange = IM_COL32(255, 132, 48, 255), Red = IM_COL32(232, 48, 60, 255),
                    White = IM_COL32(255, 255, 255, 255), Gray = IM_COL32(164, 180, 212, 255), Ink = IM_COL32(8, 14, 32, 255);
    const State state = Of(v.fps, v.target);
    const ImU32 accent = state == State::Good ? Gold : state == State::Low ? Orange : Red;
    const auto point = [&](float x, float y) { return ImVec2(at.x + x * u, at.y + y * u); };
    // A part of the bar from x to x + width between two heights, with its slanted ends.
    const auto slab = [&](float x, float width, float top, float bottom, ImU32 color) {
        const auto lean = [](float y) { return Slant * (1.0f - y / Height); };
        draw->AddQuadFilled(point(x + lean(top), top), point(x + width + lean(top), top), point(x + width + lean(bottom), bottom),
                            point(x + lean(bottom), bottom), color);
    };
    const auto text = [&](ImFont* font, float size, float x, float y, float align, ImU32 color, const char* words) {
        const float width = font->CalcTextSizeA(size * u, 1e9f, 0.0f, words).x;
        draw->AddText(font, size * u, ImVec2(at.x + x * u - width * align, at.y + y * u), color, words);
    };
    char words[32];

    const float whole = Size(small, 1.0f).x - Slant;
    slab(0.0f, whole, 0.0f, Height, IM_COL32(8, 16, 40, int(255 * std::clamp(opacity, 0.0f, 1.0f))));
    slab(PlateWidth, whole - PlateWidth, Height - 3.0f, Height, accent);
    slab(0.0f, PlateWidth, 0.0f, Height, accent);
    slab(PlateWidth + 4.0f, 3.0f, 0.0f, Height - 3.0f, accent);

    const ImU32 on_accent = state == State::Bad ? White : Ink;
    std::snprintf(words, sizeof(words), "%.0f", std::min(v.fps, 999.0f));
    const float tall = v.fps >= 99.5f ? 42.0f : 56.0f;
    text(title, tall, 53.0f, 33.0f - tall / 2, 0.5f, on_accent, words);
    text(title, 20.0f, 103.0f, v.game > 0.0f ? 13.0f : 23.0f, 0.5f, on_accent, "FPS");
    if (v.game > 0.0f) {
        std::snprintf(words, sizeof(words), "GAME %.0f", v.game);
        text(plain, 12.0f, 101.0f, 38.0f, 0.5f, on_accent, words);
    }

    // The last pictures as a line: flat is smooth, a peak is a hitch. The thin line is the time that is wanted.
    const float left = PlateWidth + 24.0f, right = PlateWidth + GraphWidth - 8.0f, top = 27.0f, bottom = 57.0f;
    const float wanted = 1000.0f / (v.target > 0.0f ? v.target : 30.0f);
    const auto height = [&](float ms) { return bottom - (bottom - top) * std::clamp(ms / (2.5f * wanted), 0.0f, 1.0f); };
    std::snprintf(words, sizeof(words), "%.1f ms", v.ms);
    text(plain, 14.0f, left, 7.0f, 0.0f, White, words);
    if (v.low > 0.0f) {
        std::snprintf(words, sizeof(words), "1%% LOW %.0f", v.low);
        text(plain, 14.0f, right, 7.0f, 1.0f, Gray, words);
    }
    draw->AddLine(point(left, height(wanted)), point(right, height(wanted)), IM_COL32(164, 180, 212, 90), 1.0f);
    std::array<ImVec2, 90> line;
    const std::size_t shown = std::min(history.Count(), line.size());
    for (std::size_t i = 0; i < shown; ++i) {
        line[i] = point(right - (right - left) * float(i) / float(line.size() - 1), height(history.Back(i)));
    }
    if (shown > 1) {
        draw->AddPolyline(line.data(), int(shown), accent, ImDrawFlags_None, std::max(1.5f * u, 1.0f));
    }
    if (small) {
        return;
    }

    // What the phone does. A bar turns orange and red as it fills: use of the parts, and the battery from 30 to 48 degrees.
    const auto cell = [&](int i, const char* name, const char* value, float part, bool warns) {
        const float x = PlateWidth + GraphWidth + 10.0f + float(i) * CellWidth, width = CellWidth - 16.0f;
        text(plain, 14.0f, x, 5.0f, 0.0f, Gray, name);
        text(title, 26.0f, x, 20.0f, 0.0f, White, value);
        draw->AddRectFilled(point(x, 52.0f), point(x + width, 56.0f), IM_COL32(255, 255, 255, 46));
        if (part > 0.0f) {
            draw->AddRectFilled(point(x, 52.0f), point(x + width * std::min(part, 1.0f), 56.0f),
                                !warns || part < 0.67f ? Gold : part < 0.83f ? Orange : Red);
        }
    };
    const auto percent = [&](float value) {
        std::snprintf(words, sizeof(words), value < 0.0f ? "--" : "%.0f%%", value);
        return words;
    };
    cell(0, "CPU", percent(v.cpu), v.cpu / 100.0f, false);
    cell(1, "GPU", percent(v.gpu), v.gpu / 100.0f, false);
    cell(2, "RAM", percent(v.ram), v.ram / 100.0f, false);
    std::snprintf(words, sizeof(words), v.battery > 0.0f ? "%.0f\xC2\xB0" "C" : "--", v.battery);
    cell(3, "TEMP", words, v.battery > 0.0f ? (v.battery - 30.0f) / 18.0f : 0.0f, true);
}

} // namespace Gow3Meter
