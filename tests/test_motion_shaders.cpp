// Frame generation: the shaders motion_*.comp run here on made-up pictures whose middle is known.
// Usage: test [folder]: writes the pictures there as PPM.
#undef NDEBUG
#include "glsl_on_pc.h"
#include <cassert>
#include <cstdio>
#include <string>
namespace glsl { static Push p; static uvec3 gl_GlobalInvocationID;

}
namespace luma { using namespace glsl;
#include "motion_luma.inc"
}
namespace search { using namespace glsl;
#include "motion_search.inc"
}
namespace smooth { using namespace glsl;
#include "motion_smooth.inc"
}
namespace check { using namespace glsl;
#include "motion_check.inc"
}
namespace between { using namespace glsl;
#include "motion_between.inc"
}
using namespace glsl;
template <class Main> static void Run(int w, int h, Main main) {
    for (unsigned y = 0; y < unsigned(h); ++y) for (unsigned x = 0; x < unsigned(w); ++x) { gl_GlobalInvocationID = {x, y, 0}; main(); }
}
static void Round8(Image& i) { for (auto& v : i.at) for (float* c : {&v.x, &v.y, &v.z}) *c = std::round(std::clamp(*c, 0.f, 1.f) * 255) / 255; }

struct Levels { Image l[4]; };
static Levels Pyramid(const Image& picture) {
    Levels r; const Image* from = &picture;
    for (int i = 0; i < 4; ++i) {
        r.l[i] = Image((from->w + 1) / 2, (from->h + 1) / 2);
        p = {{r.l[i].w, r.l[i].h}, {from->w, from->h}, {}, i ? 1 : 0, 0};
        luma::result = &r.l[i]; luma::picture = from; Run(r.l[i].w, r.l[i].h, luma::main); Round8(r.l[i]);
        from = &r.l[i];
    }
    return r;
}
// As MotionPass::Record does it.
static Image Middle(const Image& before, const Image& now, bool* cut = nullptr) {
    const Levels a = Pyramid(before), b = Pyramid(now);
    const ivec2 grid{a.l[1].w, a.l[1].h};
    Image field[3] = {Image(a.l[3].w, a.l[3].h), Image(a.l[2].w, a.l[2].h), Image(grid.x, grid.y)}, fine(grid.x, grid.y), calm(grid.x, grid.y), one(1, 1);
    const auto step = [&](Image& to, int level, const Image& coarser, int mode) {
        p = {{to.w, to.h}, {a.l[level].w, a.l[level].h}, grid, mode, 3};
        search::result = &to; search::before = &a.l[level]; search::now = &b.l[level]; search::coarser = &coarser; Run(to.w, to.h, search::main);
    };
    step(field[0], 3, a.l[3], 1); step(field[1], 2, field[0], 0); step(field[2], 1, field[1], 0); step(fine, 0, field[2], 2);
    p = {{calm.w, calm.h}, {fine.w, fine.h}, grid, 0, 0}; smooth::result = &calm; smooth::field = &fine; Run(calm.w, calm.h, smooth::main);
    p = {{1, 1}, {calm.w, calm.h}, grid, 0, 0}; check::result = &one; check::field = &calm; Run(1, 1, check::main);
    if (cut) *cut = one(0, 0).x > 0.5f;
    if (std::getenv("SHOW")) std::printf("  apart: %.2f\n", one(0, 0).y);
    Image out(now.w, now.h);
    p = {{out.w, out.h}, {now.w, now.h}, grid, 0, 0};
    between::result = &out; between::before = &before; between::now = &now; between::field = &calm; between::cut = &one; Run(out.w, out.h, between::main);
    Round8(out); return out;
}

static float Noise(int x, int y, int seed) { unsigned h = unsigned(x) * 374761393u + unsigned(y) * 668265263u + unsigned(seed) * 2147483647u; h = (h ^ (h >> 13)) * 1274126177u; return float((h ^ (h >> 16)) & 0xffff) / 65535.f; }
static float Smooth(float x, float y, int seed) {
    const int ix = int(std::floor(x)), iy = int(std::floor(y)); float fx = x - ix, fy = y - iy; fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    const float a = Noise(ix, iy, seed), b = Noise(ix + 1, iy, seed), c = Noise(ix, iy + 1, seed), d = Noise(ix + 1, iy + 1, seed);
    return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
}
// t: 0 before, 0.5 the middle, 1 now. An arena behind, a ring floor with lines, ropes, two wrestlers, bars on top.
struct Motion { float pan_x, pan_y, left_x, left_y, right_x; };
static Image Scene(float t, const Motion& m, int seed = 1, int w = 960, int h = 540) {
    Image out(w, h);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        const float wx = x - m.pan_x * t, wy = y - m.pan_y * t;
        vec4 c;
        if (wy < 300) { const float n = 0.6f * Smooth(wx / 14, wy / 18, seed) + 0.4f * Smooth(wx / 5, wy / 5, seed + 1); c = {0.1f + 0.5f * n, 0.1f + 0.35f * n, 0.12f + 0.4f * Smooth(wx / 20, wy / 20, seed + 2), 1}; }
        else { const float n = 0.35f + 0.08f * Smooth(wx / 6, wy / 6, seed + 3), line = std::fmod(std::fabs(wx + wy * 0.7f), 90.f) < 4 ? -0.15f : 0; c = {n + line, n + line, n + line + 0.02f, 1}; }
        for (int r = 0; r < 3; ++r) if (std::fabs(wy - (200 + 70 * r) - 6 * std::sin(wx / 200)) < 4) c = {0.75f, 0.1f, 0.12f, 1};
        const auto body = [&](float cx, float cy, int s, vec4 tint) {
            const float dx = (x - cx) / 62, dy = (y - cy) / 135; const float hx = (x - cx) / 26, hy = (y - cy + 160) / 30;
            if (dx * dx + dy * dy < 1 || hx * hx + hy * hy < 1) { const float n = 0.55f + 0.45f * Smooth((x - cx) / 9 + 50, (y - cy) / 11 + 50, s); c = {tint.x * n, tint.y * n, tint.z * n, 1}; }
        };
        body(400 + m.left_x * t, 300 + m.left_y * t, 11, {0.85f, 0.6f, 0.45f, 1});
        body(570 + m.right_x * t, 310, 12, {0.8f, 0.55f, 0.4f, 1});
        if (y > 480 && y < 500 && x > 60 && x < 260) c = x < 180 ? vec4{0.1f, 0.8f, 0.2f, 1} : vec4{0.6f, 0.05f, 0.05f, 1};
        if (y > 460 && y < 474 && x > 60 && x < 200 && (x / 5 + y / 4) % 3) c = {1, 1, 1, 1};
        out(x, y) = c;
    }
    Round8(out); return out;
}
static double Error(const Image& a, const Image& b, int x0 = 0, int y0 = 0, int x1 = 1 << 30, int y1 = 1 << 30) {
    double sum = 0; size_t n = 0;
    for (int y = y0; y < std::min(a.h, y1); ++y) for (int x = x0; x < std::min(a.w, x1); ++x) { const vec4 u = a(x, y), v = b(x, y); sum += (u.x - v.x) * (u.x - v.x) + (u.y - v.y) * (u.y - v.y) + (u.z - v.z) * (u.z - v.z); n += 3; }
    return -10 * std::log10(sum / double(n) + 1e-10); // dB: more is better
}
static void Write(const Image& i, const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "wb"); if (!f) return; std::fprintf(f, "P6 %d %d 255\n", i.w, i.h);
    for (const auto& v : i.at) for (float c : {v.x, v.y, v.z}) std::fputc(int(c * 255 + 0.5f), f);
    std::fclose(f);
}
int main(int argc, char** argv) {
    struct Case { const char* name; Motion m; double least; } cases[] = {
        {"standing still", {0, 0, 0, 0, 0}, 60}, {"slow", {2, 0, 5, 0, -4}, 33}, {"camera moves", {14, 3, 20, 2, 8}, 29},
        {"fast hit", {-6, 0, 34, -10, 6}, 27}, {"fast camera", {36, 6, 10, 0, 30}, 24}};
    bool good = true;
    for (const auto& c : cases) {
        const Image before = Scene(0, c.m), now = Scene(1, c.m), truth = Scene(0.5f, c.m);
        bool cut = true; const Image made = Middle(before, now, &cut);
        Image half = now; for (size_t i = 0; i < half.at.size(); ++i) half.at[i] = mix(before.at[i], now.at[i], 0.5f);
        const double e = Error(made, truth), bars = Error(made, truth, 60, 460, 260, 500);
        std::printf("%-15s made %.1f dB, newest picture %.1f, half of each %.1f; bars %.1f%s\n", c.name, e, Error(now, truth), Error(half, truth), bars, cut ? "; CUT" : "");
        good &= !cut && e >= c.least && e >= Error(now, truth) && bars > 25;
        if (argc > 1) { const std::string base = std::string(argv[1]) + "/" + c.name; Write(before, base + " 0.ppm"); Write(made, base + " 1 made.ppm"); Write(truth, base + " 1 truth.ppm"); Write(now, base + " 2.ppm"); }
    }
    bool cut = false; const Image a = Scene(0, cases[1].m, 1), b = Scene(0, cases[1].m, 77);
    Image other = b; for (int y = 0; y < b.h; ++y) for (int x = 0; x < b.w; ++x) other(x, y) = b(x, (y + 270) % b.h); // the camera on the other side
    const Image made = Middle(a, other, &cut);
    std::printf("another camera: %s\n", cut ? "seen, the newer picture is shown" : "NOT SEEN");
    good &= cut && Error(made, other) > 60;
    std::puts(good ? "motion shaders: OK" : "motion shaders: NOT GOOD ENOUGH");
    return good ? 0 : 1;
}
