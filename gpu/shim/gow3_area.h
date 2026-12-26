// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: the part of a target that a draw can reach (Scheduler::BeginRenderingForDraw). After "render area follows the
// draws' scissors" of quinaaa's ports (github.com/quinaaa/warriors-orochi-3-ultimate-android). Works on any types with
// the members of vk::Rect2D and vk::Viewport (tests/test_area.cpp).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <type_traits>

namespace Gow3Area {

/// GOW3_RENDER_AREA=0 turns it off.
inline const bool enabled = [] {
    const char* env = std::getenv("GOW3_RENDER_AREA");
    return !env || env[0] != '0';
}();

template <typename Rect>
constexpr bool Contains(const Rect& outer, const Rect& inner) {
    const auto end = [](std::int64_t at, std::int64_t size) { return at + size; };
    return inner.offset.x >= outer.offset.x && inner.offset.y >= outer.offset.y &&
           end(inner.offset.x, inner.extent.width) <= end(outer.offset.x, outer.extent.width) &&
           end(inner.offset.y, inner.extent.height) <= end(outer.offset.y, outer.extent.height);
}

template <typename Rect>
Rect Make(std::int64_t x0, std::int64_t y0, std::int64_t x1, std::int64_t y1) {
    Rect r{};
    r.offset.x = std::int32_t(x0);
    r.offset.y = std::int32_t(y0);
    r.extent.width = std::uint32_t(x1 - x0);
    r.extent.height = std::uint32_t(y1 - y0);
    return r;
}

/// Every scissor cut by its viewport, all inside the target. None: nothing known, or nothing to draw.
template <typename Scissors, typename Viewports>
auto OfDraw(const Scissors& scissors, const Viewports& viewports, std::uint32_t width, std::uint32_t height)
    -> std::optional<std::remove_cvref_t<decltype(scissors[0])>> {
    using Rect = std::remove_cvref_t<decltype(scissors[0])>;
    if (scissors.size() == 0 || scissors.size() != viewports.size()) {
        return std::nullopt;
    }
    std::int64_t x0 = width, y0 = height, x1 = 0, y1 = 0;
    for (std::size_t i = 0; i < scissors.size(); ++i) {
        const auto& s = scissors[i];
        const auto& v = viewports[i];
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.width) || !std::isfinite(v.height)) {
            return std::nullopt;
        }
        const auto low = [](float at, float size) { return std::int64_t(std::floor(std::min(at, at + size))); };
        const auto high = [](float at, float size) { return std::int64_t(std::ceil(std::max(at, at + size))); };
        const std::int64_t left = std::max<std::int64_t>({0, s.offset.x, low(v.x, v.width)});
        const std::int64_t top = std::max<std::int64_t>({0, s.offset.y, low(v.y, v.height)});
        const std::int64_t right = std::min<std::int64_t>({std::int64_t(width), std::int64_t(s.offset.x) + s.extent.width, high(v.x, v.width)});
        const std::int64_t bottom = std::min<std::int64_t>({std::int64_t(height), std::int64_t(s.offset.y) + s.extent.height, high(v.y, v.height)});
        if (right <= left || bottom <= top) {
            continue;
        }
        x0 = std::min(x0, left);
        y0 = std::min(y0, top);
        x1 = std::max(x1, right);
        y1 = std::max(y1, bottom);
    }
    if (x1 <= x0 || y1 <= y0) {
        return std::nullopt;
    }
    return Make<Rect>(x0, y0, x1, y1);
}

/// The next pass into the same target, when `need` does not fit into the open one: another part of the map (the next
/// light) alone, but both together when they touch each other, so draws that wander do not start a pass each.
template <typename Rect>
Rect Next(const Rect& open, const Rect& need) {
    const std::int64_t ox1 = std::int64_t(open.offset.x) + open.extent.width, oy1 = std::int64_t(open.offset.y) + open.extent.height;
    const std::int64_t nx1 = std::int64_t(need.offset.x) + need.extent.width, ny1 = std::int64_t(need.offset.y) + need.extent.height;
    if (need.offset.x >= ox1 || open.offset.x >= nx1 || need.offset.y >= oy1 || open.offset.y >= ny1) {
        return need;
    }
    return Make<Rect>(std::min(open.offset.x, need.offset.x), std::min(open.offset.y, need.offset.y), std::max(ox1, nx1), std::max(oy1, ny1));
}

} // namespace Gow3Area
