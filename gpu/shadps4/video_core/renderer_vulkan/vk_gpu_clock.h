// SPDX-License-Identifier: GPL-2.0-or-later
// How long the GPU works on the game's submissions (Gow3Stats::gpu_busy_ns): a timestamp at the start and
// at the end of every command buffer. Two timestamps per submission cost nothing that can be measured,
// so this can run all the time, unlike the profiler of single passes (vk_gpu_profiler.h).

#pragma once

#include <algorithm>
#include <array>

#include "gow3_toggles.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/renderer_vulkan/vk_instance.h"

namespace Vulkan {

class GpuClock {
public:
    explicit GpuClock(const Instance& instance) : device{instance.GetDevice()} {
        const auto physical = instance.GetPhysicalDevice();
        const auto families = physical.getQueueFamilyProperties();
        const u32 family = instance.GetGraphicsQueueFamilyIndex();
        if (!instance.IsHostQueryResetSupported() || family >= families.size() ||
            families[family].timestampValidBits < 36) {
            return;
        }
        const u32 bits = families[family].timestampValidBits;
        mask = bits >= 64 ? ~u64{0} : (u64{1} << bits) - 1;
        period_ns = physical.getProperties().limits.timestampPeriod;
        const vk::QueryPoolCreateInfo info = {
            .queryType = vk::QueryType::eTimestamp,
            .queryCount = Slots * 2,
        };
        auto [result, created] = device.createQueryPoolUnique(info);
        if (result == vk::Result::eSuccess) {
            pool = std::move(created);
        }
    }

    /// A new command buffer: the caller records into it directly.
    void Begin(vk::CommandBuffer cmdbuf) {
        if (!pool || count == Slots) {
            return; // no free place: this submission is not measured
        }
        open = true;
        const u32 slot = (first + count) % Slots;
        device.resetQueryPool(*pool, slot * 2, 2);
        cmdbuf.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, *pool, slot * 2);
    }

    /// The command buffer ends; the GPU is done with it at `tick`.
    void End(vk::CommandBuffer cmdbuf, u64 tick) {
        if (!open) {
            return;
        }
        open = false;
        const u32 slot = (first + count) % Slots;
        cmdbuf.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, *pool, slot * 2 + 1);
        ticks[slot] = tick;
        ++count;
    }

    /// Adds up the submissions the GPU has finished.
    template <typename IsFree>
    void Collect(IsFree&& is_free) {
        while (count && is_free(ticks[first])) {
            std::array<u64, 2> stamps{};
            if (device.getQueryPoolResults(*pool, first * 2, 2, sizeof(stamps), stamps.data(), sizeof(u64),
                                           vk::QueryResultFlagBits::e64) == vk::Result::eSuccess) {
                // Time the previous submission still ran belongs to that one.
                const u64 begin = std::max(stamps[0] & mask, last_end), end = stamps[1] & mask;
                if (end > begin) {
                    Gow3Stats::gpu_busy_ns.fetch_add(u64(double(end - begin) * period_ns),
                                                     std::memory_order_relaxed);
                }
                last_end = end;
                Gow3Stats::gpu_submits.fetch_add(1, std::memory_order_relaxed);
            }
            first = (first + 1) % Slots;
            --count;
        }
    }

private:
    static constexpr u32 Slots = 64;
    vk::Device device;
    vk::UniqueQueryPool pool;
    double period_ns = 1.0;
    u64 mask = 0;
    u64 last_end = 0;
    std::array<u64, Slots> ticks{};
    u32 first = 0, count = 0;
    bool open = false;
};

} // namespace Vulkan
