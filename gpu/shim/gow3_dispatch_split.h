// SPDX-FileCopyrightText: Copyright 2026 Shadow Xavier
// SPDX-License-Identifier: GPL-2.0-or-later
//
// gow3 (Mali): a dispatch larger than maxComputeWorkGroupCount on any axis is undefined
// behaviour. Turnip tolerates it; PanVK can hang the GPU, which ends in "device lost".
// Record() splits such a dispatch into pieces that fit, using vkCmdDispatchBase, so
// gl_WorkGroupID keeps its full value. The pipeline must be created with eDispatchBase.

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>

#include "video_core/renderer_vulkan/vk_common.h" // keeps VULKAN_HPP_NO_CONSTRUCTORS, like the rest

namespace Gow3Dispatch {

inline bool Fits(uint32_t x, uint32_t y, uint32_t z, const std::array<uint32_t, 3>& max) {
    return x <= max[0] && y <= max[1] && z <= max[2];
}

/// Prints one line the first few times a dispatch over the device limit is split.
inline void WarnOversize(const char* where, uint32_t x, uint32_t y, uint32_t z,
                         const std::array<uint32_t, 3>& max) {
    static std::atomic<int> printed{0};
    if (printed.fetch_add(1, std::memory_order_relaxed) < 16) {
        std::fprintf(stderr,
                     "Mali GPU detector: %s dispatch %ux%ux%u is over the limit %ux%ux%u, "
                     "split into pieces\n",
                     where, x, y, z, max[0], max[1], max[2]);
        std::fflush(stderr);
    }
}

/// Records dispatch(x, y, z), split on every axis that is over the device limit.
inline void Record(vk::CommandBuffer cmdbuf, uint32_t x, uint32_t y, uint32_t z,
                   const std::array<uint32_t, 3>& max) {
    if (x == 0 || y == 0 || z == 0) {
        return;
    }
    if (Fits(x, y, z, max)) {
        cmdbuf.dispatch(x, y, z);
        return;
    }
    const uint32_t sx = std::max<uint32_t>(max[0], 1);
    const uint32_t sy = std::max<uint32_t>(max[1], 1);
    const uint32_t sz = std::max<uint32_t>(max[2], 1);
    for (uint32_t bz = 0; bz < z; bz += sz) {
        const uint32_t cz = std::min(sz, z - bz);
        for (uint32_t by = 0; by < y; by += sy) {
            const uint32_t cy = std::min(sy, y - by);
            for (uint32_t bx = 0; bx < x; bx += sx) {
                const uint32_t cx = std::min(sx, x - bx);
                cmdbuf.dispatchBase(bx, by, bz, cx, cy, cz);
            }
        }
    }
}

} // namespace Gow3Dispatch
