// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstdlib>

#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {

void GpuProfiler::Init(const Instance& instance, Scheduler& scheduler) {
    const char* env = std::getenv("GOW3_GPU_PROFILE");
    if (!env || env[0] != '1' || instance_ptr) {
        return;
    }
    instance_ptr = new GpuProfiler(instance, scheduler);
}

void GpuProfiler::Start(const Instance& instance, Scheduler& scheduler) {
    static bool started = false;
    if (!instance_ptr && !started && instance.IsHostQueryResetSupported()) {
        started = true;
        instance_ptr = new GpuProfiler(instance, scheduler);
    }
}

GpuProfiler::GpuProfiler(const Instance& instance, Scheduler& scheduler_)
    : device{instance.GetDevice()}, scheduler{scheduler_} {
    const vk::QueryPoolCreateInfo info = {
        .queryType = vk::QueryType::eTimestamp,
        .queryCount = NumSlices * SliceQueries,
    };
    pool = Check<"create timestamp query pool">(device.createQueryPoolUnique(info));
    device.resetQueryPool(*pool, 0, NumSlices * SliceQueries);
    period_ns = instance.GetPhysicalDevice().getProperties().limits.timestampPeriod;
    for (auto& k : keys) {
        k.reserve(SliceQueries);
    }
    std::printf("GPU profile: on (timestamp period %.2f ns)\n", period_ns);
}

void GpuProfiler::WriteTimestamp(u64 key) {
    if (paused || used[slice] + 1 >= SliceQueries) {
        return; // the frame's slice is full: the rest of the frame goes to the last label
    }
    // Outside render passes: radv_CmdWriteTimestamp2 crashed inside some. Marks sit where a
    // pass, dispatch or submission ends anyway.
    scheduler.EndRendering();
    const u32 query = slice * SliceQueries + used[slice]++;
    keys[slice].push_back(key);
    current = key;
    scheduler.Record([pool = *pool, query](vk::CommandBuffer cmdbuf) {
        cmdbuf.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, pool, query);
    });
}

void GpuProfiler::BeginFrame() {
    // Close the frame: one more timestamp without a label.
    if (!paused && used[slice] > 0 && used[slice] < SliceQueries) {
        scheduler.EndRendering();
        const u32 query = slice * SliceQueries + used[slice]++;
        scheduler.Record([pool = *pool, query](vk::CommandBuffer cmdbuf) {
            cmdbuf.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, pool, query);
        });
        pending[slice] = true;
        ticks[slice] = scheduler.CurrentTick();
    }
    // The oldest slice, four frames back. While the GPU has not finished it (or its command
    // buffer is not even submitted), its queries can be neither read nor reset: skip this
    // frame's timestamps instead of waiting, which deadlocked during video playback.
    const u32 next = (slice + 1) % NumSlices;
    paused = pending[next] && !scheduler.IsFree(ticks[next]);
    if (paused) {
        Print();
        return;
    }
    slice = next;
    if (pending[slice]) {
        Collect(slice);
    }
    if (used[slice]) {
        device.resetQueryPool(*pool, slice * SliceQueries, used[slice]);
    }
    used[slice] = 0;
    keys[slice].clear();
    pending[slice] = false;
    Print();
}

void GpuProfiler::Collect(u32 which) {
    const u32 count = used[which];
    std::vector<u64> stamps(count);
    // BeginFrame only collects a slice the GPU has finished, so the results are there.
    const auto result = device.getQueryPoolResults(
        *pool, which * SliceQueries, count, count * sizeof(u64), stamps.data(), sizeof(u64),
        vk::QueryResultFlagBits::e64);
    if (result != vk::Result::eSuccess) {
        return;
    }
    for (u32 i = 0; i + 1 < count; ++i) {
        const double ms = double(stamps[i + 1] - stamps[i]) * period_ns / 1e6;
        auto& total = totals[keys[which][i]];
        total.ms += ms;
        ++total.segments;
    }
    ++frames;
}

void GpuProfiler::Final() noexcept {
    window = {};
    Print();
}

void GpuProfiler::Print() {
    const auto now = std::chrono::steady_clock::now();
    if (now - window < std::chrono::seconds(5) || frames == 0) {
        return;
    }
    window = now;
    std::vector<std::pair<u64, Total>> sorted(totals.begin(), totals.end());
    std::ranges::sort(sorted, [](const auto& a, const auto& b) { return a.second.ms > b.second.ms; });
    double sum = 0;
    for (const auto& [key, total] : sorted) {
        sum += total.ms;
    }
    std::printf("GPU profile: %.2f ms/frame over %llu frames, %zu labels\n", sum / frames,
                static_cast<unsigned long long>(frames), sorted.size());
    for (size_t i = 0; i < std::min<size_t>(sorted.size(), 30); ++i) {
        const auto& [key, total] = sorted[i];
        std::printf("  %6.3f ms/frame %5.1f/frame  %s\n", total.ms / frames,
                    double(total.segments) / frames, described[key].c_str());
    }
    totals.clear();
    frames = 0;
}

void PixelProfile::Start(const Instance& instance, Scheduler& scheduler) {
    static bool started = false;
    if (!started && instance.IsHostQueryResetSupported()) {
        started = true;
        instance_ptr = new PixelProfile(instance, scheduler);
    }
}

PixelProfile::PixelProfile(const Instance& instance, Scheduler& scheduler_)
    : device{instance.GetDevice()}, scheduler{scheduler_} {
    const vk::QueryPoolCreateInfo info = {
        .queryType = vk::QueryType::eOcclusion,
        .queryCount = MaxDraws,
    };
    pool = Check<"create occlusion query pool">(device.createQueryPoolUnique(info));
    device.resetQueryPool(*pool, 0, MaxDraws);
    draws.reserve(MaxDraws);
}

void PixelProfile::BeginFrame() {
    if (recording) { // the frame with the queries has ended
        recording = false;
        waiting = true;
        tick = scheduler.CurrentTick();
        return;
    }
    if (waiting) {
        if (!scheduler.IsFree(tick)) {
            return;
        }
        waiting = false;
        Collect();
        if (++frames == Frames) {
            Print();
            instance_ptr = nullptr;
            return;
        }
        device.resetQueryPool(*pool, 0, MaxDraws);
        draws.clear();
    }
    recording = true;
}

void PixelProfile::Collect() {
    if (draws.empty()) {
        return;
    }
    std::vector<u64> pixels(draws.size());
    const auto result = device.getQueryPoolResults(
        *pool, 0, static_cast<u32>(draws.size()), pixels.size() * sizeof(u64), pixels.data(), sizeof(u64),
        vk::QueryResultFlagBits::e64);
    if (result != vk::Result::eSuccess) {
        return;
    }
    for (size_t i = 0; i < draws.size(); ++i) {
        auto& total = totals[draws[i].ps * 0x9E3779B97F4A7C15ull ^ draws[i].targets];
        total.draw = draws[i];
        total.pixels += pixels[i];
        ++total.count;
    }
}

void PixelProfile::Print() const {
    std::vector<const Total*> sorted;
    double sum = 0;
    const auto weight = [](const Total& total) { return double(total.pixels) * total.draw.words; };
    for (const auto& [key, total] : totals) {
        sorted.push_back(&total);
        sum += weight(total);
    }
    std::ranges::sort(sorted, [&](const auto* a, const auto* b) { return weight(*a) > weight(*b); });
    std::printf("Pixels: %zu pixel shaders over %u frames; share of all pixels times length of the code, "
                "pictures filled, draws, length\n", sorted.size(), frames);
    for (size_t i = 0; i < std::min<size_t>(sorted.size(), 45); ++i) {
        const auto& [draw, pixels, count] = *sorted[i];
        std::printf("  %5.1f %% %6.2f pictures %6.1f draws %5u words  ps %08llx vs %08llx into %s\n",
                    sum > 0 ? 100 * weight(*sorted[i]) / sum : 0.0,
                    double(pixels) / frames / std::max(1.0, double(draw.width) * draw.height), double(count) / frames,
                    draw.words, static_cast<unsigned long long>(draw.ps), static_cast<unsigned long long>(draw.vs),
                    target_names.at(draw.targets).c_str());
    }
    std::fflush(stdout);
}

} // namespace Vulkan
