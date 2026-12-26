// The part of a shadow map that a draw can reach (gpu/shim/gow3_area.h).
#undef NDEBUG
#include "gow3_area.h"
#include <cassert>
#include <cstdio>
#include <limits>
#include <vector>

struct Rect {
    struct { std::int32_t x, y; } offset;
    struct { std::uint32_t width, height; } extent;
    bool operator==(const Rect& o) const {
        return offset.x == o.offset.x && offset.y == o.offset.y && extent.width == o.extent.width && extent.height == o.extent.height;
    }
};
struct Viewport { float x, y, width, height, near = 0, far = 1; };

int main() {
    using Gow3Area::Contains, Gow3Area::Next, Gow3Area::OfDraw;
    const std::vector<Rect> everything{{{0, 0}, {16384, 16384}}};
    const auto part = OfDraw(everything, std::vector<Viewport>{{2048, 0, 2048, 2048}}, 4096, 4096);
    assert(part && (*part == Rect{{2048, 0}, {2048, 2048}}));
    // Upside down, with a scissor, over the edge.
    assert(*OfDraw(std::vector<Rect>{{{0, 0}, {1000, 500}}}, std::vector<Viewport>{{0, 1024, 1024, -1024}}, 4096, 4096) == (Rect{{0, 0}, {1000, 500}}));
    assert(*OfDraw(everything, std::vector<Viewport>{{-10.5f, 4000, 100, 200}}, 4096, 4096) == (Rect{{0, 4000}, {90, 96}}));
    // Several viewports: around all of them. Nothing known: everything.
    const std::vector<Rect> two(2, everything[0]);
    assert(*OfDraw(two, std::vector<Viewport>{{0, 0, 10, 10}, {100, 50, 10, 10}}, 4096, 4096) == (Rect{{0, 0}, {110, 60}}));
    assert(!OfDraw(two, std::vector<Viewport>{{0, 0, 10, 10}}, 4096, 4096) && !OfDraw(std::vector<Rect>{}, std::vector<Viewport>{}, 4096, 4096));
    assert(!OfDraw(everything, std::vector<Viewport>{{0, 0, std::numeric_limits<float>::quiet_NaN(), 10}}, 4096, 4096));
    assert(!OfDraw(everything, std::vector<Viewport>{{5000, 0, 10, 10}}, 4096, 4096));
    const Rect open{{0, 0}, {2048, 2048}};
    assert(Contains(open, Rect{{10, 10}, {2038, 2038}}) && !Contains(open, *part));
    assert(Next(open, *part) == *part);                                                       // the next light
    assert(Next(open, Rect{{1000, 0}, {2000, 100}}) == (Rect{{0, 0}, {3000, 2048}}));
    std::puts("render area: OK");
}
