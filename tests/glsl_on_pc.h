// Just enough of GLSL to run the compute shaders of gpu/shadps4/video_core/host_shaders/motion_*.comp as C++: the
// text of the shader is included into a namespace. Samplers are linear and clamp to the edge, as in the port.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>
namespace glsl {
struct ivec2 { int x, y; ivec2() : x(0), y(0) {} explicit ivec2(int a) : x(a), y(a) {} ivec2(int a, int b) : x(a), y(b) {}
    explicit ivec2(const struct vec2& v); explicit ivec2(const struct uvec3& v); };
struct uvec3 { unsigned x, y, z; };
struct vec2 { float x, y; vec2() : x(0), y(0) {} explicit vec2(float a) : x(a), y(a) {} vec2(float a, float b) : x(a), y(b) {}
    explicit vec2(const ivec2& v) : x(float(v.x)), y(float(v.y)) {} explicit vec2(const struct vec4& v); };
struct vec4 { float x, y, z, w; vec4() : x(0), y(0), z(0), w(0) {} vec4(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {} };
inline ivec2::ivec2(const vec2& v) : x(int(v.x)), y(int(v.y)) {}
inline ivec2::ivec2(const uvec3& v) : x(int(v.x)), y(int(v.y)) {}
inline vec2::vec2(const vec4& v) : x(v.x), y(v.y) {}
inline vec2 operator+(vec2 a, vec2 b) { return {a.x + b.x, a.y + b.y}; }
inline vec2 operator-(vec2 a, vec2 b) { return {a.x - b.x, a.y - b.y}; }
inline vec2 operator*(vec2 a, vec2 b) { return {a.x * b.x, a.y * b.y}; }
inline vec2 operator/(vec2 a, vec2 b) { return {a.x / b.x, a.y / b.y}; }
inline vec2 operator+(vec2 a, double b) { return {a.x + float(b), a.y + float(b)}; }
inline vec2 operator-(vec2 a, double b) { return {a.x - float(b), a.y - float(b)}; }
inline vec2 operator*(double a, vec2 b) { return {float(a) * b.x, float(a) * b.y}; }
inline vec2 operator/(double a, vec2 b) { return {float(a) / b.x, float(a) / b.y}; }
inline ivec2 operator+(ivec2 a, ivec2 b) { return {a.x + b.x, a.y + b.y}; }
inline ivec2 operator-(ivec2 a, int b) { return {a.x - b, a.y - b}; }
inline vec2 floor(vec2 v) { return {std::floor(v.x), std::floor(v.y)}; }
inline float length(vec2 v) { return std::sqrt(v.x * v.x + v.y * v.y); }
using std::abs;
inline float max(float a, float b) { return a > b ? a : b; }
inline float clamp(double v, double lo, double hi) { return float(v < lo ? lo : v > hi ? hi : v); }
inline ivec2 clamp(ivec2 v, ivec2 lo, ivec2 hi) { return {std::clamp(v.x, lo.x, hi.x), std::clamp(v.y, lo.y, hi.y)}; }
inline float smoothstep(double a, double b, float v) { const float t = clamp((v - a) / (b - a), 0, 1); return t * t * (3 - 2 * t); }
inline vec4 mix(vec4 a, vec4 b, float t) { return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t}; }
struct Image {
    int w = 0, h = 0; std::vector<vec4> at;
    Image() = default;
    Image(int w_, int h_) : w(w_), h(h_), at(size_t(w_) * h_) {}
    vec4& operator()(int x, int y) { return at[size_t(y) * w + x]; }
    const vec4& operator()(int x, int y) const { return at[size_t(y) * w + x]; }
};
using image2D = Image*;
using sampler2D = const Image*;
inline ivec2 textureSize(sampler2D t, int) { return {t->w, t->h}; }
inline vec4 texelFetch(sampler2D t, ivec2 p, int) { return p.x < 0 || p.y < 0 || p.x >= t->w || p.y >= t->h ? vec4() : (*t)(p.x, p.y); }
inline vec4 textureLod(sampler2D t, vec2 uv, double) {
    const float x = uv.x * t->w - 0.5f, y = uv.y * t->h - 0.5f;
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    // The hardware has 8 bits between two pixels.
    const float fx = std::round((x - ix) * 256) / 256, fy = std::round((y - iy) * 256) / 256;
    const auto get = [&](int a, int b) { return (*t)(std::clamp(a, 0, t->w - 1), std::clamp(b, 0, t->h - 1)); };
    return mix(mix(get(ix, iy), get(ix + 1, iy), fx), mix(get(ix, iy + 1), get(ix + 1, iy + 1), fx), fy);
}
inline void imageStore(image2D t, ivec2 p, vec4 v) { if (p.x >= 0 && p.y >= 0 && p.x < t->w && p.y < t->h) (*t)(p.x, p.y) = v; }
struct Push { ivec2 size, from, grid; int mode, reach; };
} // namespace glsl
