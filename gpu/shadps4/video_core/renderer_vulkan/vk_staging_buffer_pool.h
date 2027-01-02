// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <array>
#include <chrono>
#include <memory>
#include <vector>

#include "common/types.h"
#include "video_core/buffer_cache/buffer.h"

namespace Vulkan {

class Instance;
class Scheduler;

struct StagingBufferRef {
    VideoCore::Buffer* buffer{};
    u64 offset{};
    u64 size{};
    u8* mapped{};
    VideoCore::MemoryType type{};

    void Flush() const noexcept {
        buffer->Flush(offset, size);
    }

    void Invalidate() const noexcept {
        buffer->Invalidate(offset, size);
    }
};

class StagingBufferPool {
public:
    explicit StagingBufferPool(const Instance& instance, Scheduler& scheduler);
    ~StagingBufferPool();

    StagingBufferPool(const StagingBufferPool&) = delete;
    StagingBufferPool& operator=(const StagingBufferPool&) = delete;

    /// Requests size bytes of memory of the given type.
    [[nodiscard]] StagingBufferRef Request(u64 size, VideoCore::MemoryType type, u64 alignment = 0,
                                           bool deferred = false);

    /// Releases a deferred allocation. It becomes reusable once the current tick completes.
    void FreeDeferred(const StagingBufferRef& ref);

    /// Releases idle memory.
    void TickFrame();

    /// gow3: temporary buffers for uploads and texture conversions have grown past what a phone has room for.
    [[nodiscard]] bool Crowded() const {
        return crowded;
    }

    /// gow3: releases every temporary buffer the graphics chip is done with. Call after it has finished its work.
    void Reclaim();

private:
    using Clock = std::chrono::steady_clock;

    struct Block {
        std::unique_ptr<VideoCore::StreamBuffer> buffer;
        u64 last_used_frame;
        Clock::time_point last_used; ///< gow3
    };

    struct Ring {
        std::vector<Block> blocks;
        size_t current = 0;
    };

    struct LargeBuffer {
        std::unique_ptr<VideoCore::Buffer> buffer;
        u64 tick;
        u64 last_used_frame;
        Clock::time_point last_used; ///< gow3
        bool held;
    };

    static constexpr size_t NUM_TYPES = 3;

    StagingBufferRef RequestFromRing(Ring& ring, u64 size, u64 alignment,
                                     VideoCore::MemoryType type);
    StagingBufferRef RequestLarge(u64 size, VideoCore::MemoryType type, bool deferred);

    void TrimRing(Ring& ring);
    void TrimLarge(std::vector<LargeBuffer>& cache);

    void PublishStats() const;
    /// gow3: where the graphics memory is, every 10 s (GOW3_FRAME_STATS).
    void PrintMemory();
    /// gow3: not used for the given number of frames; two seconds on phones with little memory.
    bool Idle(u64 last_used_frame, Clock::time_point last_used, u64 idle_frames) const;

    const Instance& instance;
    Scheduler& scheduler;

    std::array<Ring, NUM_TYPES> rings;
    u64 keep_blocks = 0; ///< gow3: ring blocks never trimmed
    std::array<std::vector<LargeBuffer>, NUM_TYPES> large_caches;
    u64 frame = 0;
    std::atomic<bool> crowded{false}; ///< gow3: set on the recording thread, read on the GPU thread
    Clock::time_point now = Clock::now(); ///< gow3: at the last TickFrame
    Clock::time_point last_print{};
    u64 last_print_frames = 0, last_print_stream = 0; ///< Gow3Stats::gpu_frames, Gow3Memory::stream_bytes then
};

} // namespace Vulkan
