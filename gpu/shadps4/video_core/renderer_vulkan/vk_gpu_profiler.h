// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: GOW3_GPU_PROFILE=1 — GPU time per render pass, dispatch and upscaler run. A timestamp is
// written where each of them starts (and at the frame end); the time to the next timestamp is
// charged to its label, barriers and copies recorded in between included. Results are read four
// frames later and printed every 5 s: GPU ms per frame by label.

#pragma once

#include <array>
#include <chrono>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan {

class Instance;
class Scheduler;

class GpuProfiler {
public:
    /// The profiler when GOW3_GPU_PROFILE=1, else null.
    static GpuProfiler* Get() noexcept {
        return instance_ptr;
    }
    static void Init(const Instance& instance, Scheduler& scheduler);
    /// The same for a while, between two frames (gow3_speed_test.h).
    static void Start(const Instance& instance, Scheduler& scheduler);
    static void Stop() noexcept {
        // gow3: the speed test profiles for 4 s and Print() waited for 5: nothing was ever printed. What was measured is printed now.
        if (instance_ptr) {
            instance_ptr->Final();
        }
        instance_ptr = nullptr; // the timestamps of the last frames may still be written: it stays
    }
    /// Prints what was measured so far, whatever the time.
    void Final() noexcept;

    /// Starts a segment labelled `key`; `describe` names it the first time the key is seen.
    template <typename Describe>
    void Mark(u64 key, Describe&& describe) {
        if (!described.contains(key)) {
            described.emplace(key, describe());
        }
        WriteTimestamp(key);
    }

    /// The label of the open segment, for Resume after a nested segment (transfers).
    [[nodiscard]] u64 Current() const noexcept {
        return current;
    }
    /// Continues the segment of `key` (a label seen before) where a nested one ends.
    void Resume(u64 key) {
        WriteTimestamp(key);
    }

    /// Whether `other` is the scheduler it records into (the presenter has its own).
    [[nodiscard]] bool Records(const Scheduler* other) const noexcept {
        return other == &scheduler;
    }

    /// At the display pass: closes the frame's last segment, reads an old frame's results.
    void BeginFrame();

private:
    GpuProfiler(const Instance& instance, Scheduler& scheduler);
    void WriteTimestamp(u64 key);
    void Collect(u32 slice);
    void Print();

    static constexpr u32 NumSlices = 4;
    static constexpr u32 SliceQueries = 4096;
    static inline GpuProfiler* instance_ptr = nullptr;

    vk::Device device;
    Scheduler& scheduler;
    vk::UniqueQueryPool pool;
    double period_ns = 1.0;
    u32 slice = 0;
    std::array<std::vector<u64>, NumSlices> keys; ///< label of each timestamp but the last
    std::array<u32, NumSlices> used{};
    std::array<bool, NumSlices> pending{};
    std::array<u64, NumSlices> ticks{}; ///< scheduler tick of each pending slice's last timestamp
    bool paused = false; ///< the next slice is still in flight: no timestamps this frame
    std::unordered_map<u64, std::string> described;
    struct Total {
        double ms = 0;
        u64 segments = 0;
    };
    std::unordered_map<u64, Total> totals;
    u64 frames = 0;
    u64 current = 0;
    std::chrono::steady_clock::time_point window = std::chrono::steady_clock::now();
};

/// Which pixel shaders cover how much of the picture: an occlusion query around every draw of some frames, after
/// the speed test ("Pixels: ..."). On a tiled GPU only whole passes can be timed; this tells what fills them.
class PixelProfile {
public:
    struct Draw {
        u64 ps{}, vs{};
        u64 targets{};          ///< tells the kinds of passes apart
        u32 words{};            ///< length of the pixel shader's code
        u32 width{}, height{};
    };
    static constexpr u32 None = ~0u;

    static PixelProfile* Get() noexcept {
        return instance_ptr;
    }
    /// Once: for some frames, then it prints and ends by itself.
    static void Start(const Instance& instance, Scheduler& scheduler);

    /// The query for this draw, or None. `describe` names the targets the first time they are seen.
    template <typename Describe>
    u32 Query(const Draw& draw, Describe&& describe) {
        if (!recording || draws.size() >= MaxDraws) {
            return None;
        }
        if (!target_names.contains(draw.targets)) {
            target_names.emplace(draw.targets, describe());
        }
        draws.push_back(draw);
        return static_cast<u32>(draws.size() - 1);
    }
    [[nodiscard]] vk::QueryPool Pool() const noexcept {
        return *pool;
    }
    void BeginFrame();

private:
    PixelProfile(const Instance& instance, Scheduler& scheduler);
    void Collect();
    void Print() const;

    static constexpr u32 MaxDraws = 2048, Frames = 12;
    static inline PixelProfile* instance_ptr = nullptr;

    vk::Device device;
    Scheduler& scheduler;
    vk::UniqueQueryPool pool;
    bool recording = false, waiting = false;
    u64 tick = 0;
    u32 frames = 0;
    std::vector<Draw> draws; ///< of the frame with the queries, in their order
    struct Total {
        Draw draw;
        u64 pixels = 0, count = 0;
    };
    std::unordered_map<u64, Total> totals;
    std::unordered_map<u64, std::string> target_names;
};

} // namespace Vulkan
