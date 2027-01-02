// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "gow3_toggles.h"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "common/alignment.h"
#include "common/assert.h"
#include "common/types.h"
#include "core/devtools/widget/gpu_memory.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_staging_buffer_pool.h"

#include <vk_mem_alloc.h>

namespace Vulkan {

using VideoCore::MemoryType;

namespace {

// gow3: staging memory is populated (allocated and cleared) by the kernel on first CPU access,
// ~2 ms per 16 MiB block. Streaming bursts a few seconds apart re-created the blocks trimmed
// in between and copies into them ran at 0.3 GB/s (stutter). Blocks now live 30 s idle, the
// upload ring keeps GOW3_STAGING_KEEP_MB (512) and is populated at startup.
constexpr u64 RING_IDLE_FRAMES = 3000;
constexpr u64 LARGE_IDLE_FRAMES = 3000;
constexpr u64 PREWARM_BLOCKS = 8;
constexpr u64 LARGE_MIN_GRANULARITY = 64_KB;
constexpr u64 BLOCK_SIZE = 16_MB;
// gow3: phones with little memory. Loading a match filled the rings up to the 512 MiB that each of
// them kept, and idle time counted in frames never ended at 1 FPS.
constexpr u64 LOW_MEMORY_KEEP_MB = 64;
constexpr u64 LOW_MEMORY_PREWARM_BLOCKS = 2;
constexpr auto LOW_MEMORY_IDLE = std::chrono::seconds(2);

u64 RoundAllocationSize(u64 size) {
    const u64 step = std::max(std::bit_floor(size) / 4, LARGE_MIN_GRANULARITY);
    return Common::AlignUp(size, step);
}

} // Anonymous namespace

StagingBufferPool::StagingBufferPool(const Instance& instance_, Scheduler& scheduler_)
    : instance{instance_}, scheduler{scheduler_} {
    const char* env = std::getenv("GOW3_STAGING_KEEP_MB");
    keep_blocks = (env ? std::strtoull(env, nullptr, 10) : Gow3Memory::low ? LOW_MEMORY_KEEP_MB : 512) *
                  1_MB / BLOCK_SIZE;
    const u64 prewarm_blocks = Gow3Memory::low ? LOW_MEMORY_PREWARM_BLOCKS : PREWARM_BLOCKS;
    Ring& ring = rings[u32(MemoryType::HostUncached)];
    for (u64 i = 0; i < prewarm_blocks; ++i) {
        auto& block = ring.blocks.emplace_back(Block{
            .buffer = std::make_unique<VideoCore::StreamBuffer>(
                instance, scheduler, MemoryType::HostUncached, BLOCK_SIZE),
            .last_used_frame = frame,
            .last_used = now,
        });
        if (!block.buffer->mapped_data.empty()) {
            std::memset(block.buffer->mapped_data.data(), 0, block.buffer->mapped_data.size());
        }
    }
}

StagingBufferPool::~StagingBufferPool() = default;

StagingBufferRef StagingBufferPool::Request(u64 size, MemoryType type, u64 alignment,
                                            bool deferred) {
    Ring& ring = rings[u32(type)];
    if (deferred || size > BLOCK_SIZE) {
        return RequestLarge(size, type, deferred);
    }
    return RequestFromRing(ring, size, alignment, type);
}

StagingBufferRef StagingBufferPool::RequestFromRing(Ring& ring, u64 size, u64 alignment,
                                                    MemoryType type) {
    Block* best{};
    u64 best_offset{};
    for (size_t i = 0; i < ring.blocks.size(); ++i) {
        const size_t index = (ring.current + i) % ring.blocks.size();
        Block* block = &ring.blocks[index];
        if (const auto offset = block->buffer->Reserve(size, alignment, false)) {
            ring.current = index;
            best = block;
            best_offset = *offset;
            break;
        }
    }

    if (!best) {
        best = &ring.blocks.emplace_back(Block{
            .buffer =
                std::make_unique<VideoCore::StreamBuffer>(instance, scheduler, type, BLOCK_SIZE),
            .last_used_frame = frame,
            .last_used = now,
        });
        ring.current = ring.blocks.size() - 1;
        best_offset = *best->buffer->Reserve(size, alignment, false);
    }

    auto& buffer = *best->buffer;
    best->last_used_frame = frame;
    best->last_used = now;

    StagingBufferRef ref{
        .buffer = &buffer,
        .offset = best_offset,
        .size = size,
        .type = type,
    };
    if (!buffer.mapped_data.empty()) {
        ref.mapped = buffer.mapped_data.data() + best_offset;
    }
    return ref;
}

StagingBufferRef StagingBufferPool::RequestLarge(u64 size, MemoryType type, bool deferred) {
    auto& cache = large_caches[u32(type)];
    const u64 max_size = std::max(size + size / 4, RoundAllocationSize(size));

    LargeBuffer* best{};
    for (LargeBuffer& entry : cache) {
        const u64 entry_size = entry.buffer->SizeBytes();
        if (entry.held || entry_size < size || entry_size > max_size ||
            !scheduler.IsFree(entry.tick)) {
            continue;
        }
        if (!best || entry_size < best->buffer->SizeBytes()) {
            best = &entry;
        }
    }

    if (!best) {
        best = &cache.emplace_back(LargeBuffer{
            .buffer = std::make_unique<VideoCore::Buffer>(instance, 0, RoundAllocationSize(size),
                                                          type, "StagingBufferPool:Dedicated"),
            .tick = 0,
            .last_used_frame = frame,
            .last_used = now,
            .held = false,
        });
    }

    best->tick = scheduler.CurrentTick();
    best->last_used_frame = frame;
    best->last_used = now;
    best->held = deferred;

    VideoCore::Buffer& buffer = *best->buffer;
    StagingBufferRef ref{
        .buffer = &buffer,
        .offset = 0,
        .size = size,
        .type = type,
    };
    if (!buffer.mapped_data.empty()) {
        ref.mapped = buffer.mapped_data.data();
    }
    return ref;
}

void StagingBufferPool::FreeDeferred(const StagingBufferRef& ref) {
    auto& cache = large_caches[u32(ref.type)];
    const auto it = std::ranges::find_if(
        cache, [&](const LargeBuffer& entry) { return entry.buffer.get() == ref.buffer; });
    ASSERT_MSG(it != cache.end() && it->held, "FreeDeferred on an allocation that is not held");
    it->held = false;
    it->tick = scheduler.CurrentTick();
    it->last_used_frame = frame;
    it->last_used = now;
}

void StagingBufferPool::TickFrame() {
    ++frame;
    now = std::chrono::steady_clock::now();
    for (Ring& ring : rings) {
        TrimRing(ring);
    }
    for (auto& cache : large_caches) {
        TrimLarge(cache);
    }
    PublishStats();
    PrintMemory();
}

void StagingBufferPool::PrintMemory() {
    if (!Gow3Stats::enabled || now - last_print < std::chrono::seconds(1)) {
        return;
    }
    // Every ten seconds, and at once when the total moved by 64 MiB: a phone can run out within two seconds.
    static u64 printed_usage = 0;
    const u64 usage = instance.CanReportMemoryUsage() ? instance.GetDeviceMemoryUsage() : 0;
    const u64 moved = usage > printed_usage ? usage - printed_usage : printed_usage - usage;
    if (moved < 64_MB && now - last_print < std::chrono::seconds(10)) {
        return;
    }
    printed_usage = usage;
    last_print = now;
    std::array<u64, NUM_TYPES> ring{}, large{};
    for (size_t i = 0; i < NUM_TYPES; ++i) {
        for (const Block& block : rings[i].blocks) {
            ring[i] += block.buffer->SizeBytes();
        }
        for (const LargeBuffer& entry : large_caches[i]) {
            large[i] += entry.buffer->SizeBytes();
        }
    }
    const auto mib = [](u64 bytes) { return static_cast<unsigned long long>(bytes >> 20); };
    const u64 stream = Gow3Memory::stream_bytes.load(std::memory_order_relaxed);
    const u64 frames = Gow3Stats::gpu_frames.load(std::memory_order_relaxed);
    const double stream_mib = double(stream - last_print_stream) /
                              double(std::max<u64>(frames - last_print_frames, 1)) / double(1_MB);
    last_print_stream = stream;
    last_print_frames = frames;
    std::printf("Graphics memory: %llu MiB in all; %llu textures and targets %llu MiB, copies of game buffers "
                "%llu MiB, uploads %llu + %llu MiB, conversions %llu + %llu MiB, downloads %llu + %llu MiB; small data "
                "%.1f MiB a picture\n",
                mib(instance.CanReportMemoryUsage() ? instance.GetDeviceMemoryUsage() : 0),
                static_cast<unsigned long long>(Gow3Memory::images.load(std::memory_order_relaxed)),
                mib(Gow3Memory::image_bytes.load(std::memory_order_relaxed)),
                mib(Gow3Memory::arena_bytes.load(std::memory_order_relaxed)), mib(ring[u32(MemoryType::HostUncached)]),
                mib(large[u32(MemoryType::HostUncached)]), mib(ring[u32(MemoryType::DeviceLocal)]),
                mib(large[u32(MemoryType::DeviceLocal)]), mib(ring[u32(MemoryType::HostCached)]),
                mib(large[u32(MemoryType::HostCached)]), stream_mib);
    // Where the rest of "in all" is: what the allocator took from the driver and does not use, and what the driver
    // holds outside the allocator (shaders, command and tiler memory).
    VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
    vmaGetHeapBudgets(instance.GetAllocator(), budgets);
    u64 taken = 0, used = 0;
    for (const VmaBudget& heap : budgets) {
        taken += heap.statistics.blockBytes;
        used += heap.statistics.allocationBytes;
    }
    const u64 images = Gow3Memory::image_bytes.load(std::memory_order_relaxed);
    const u64 buffers = Gow3Memory::buffer_bytes.load(std::memory_order_relaxed);
    std::printf("Graphics memory detail: images %llu MiB, all buffers %llu MiB, other resources %llu MiB, held by the "
                "allocator without use %llu MiB, driver's own %llu MiB, stream staging %llu + %llu MiB\n",
                mib(images), mib(buffers), mib(used > images + buffers ? used - images - buffers : 0),
                mib(taken > used ? taken - used : 0), mib(usage > taken ? usage - taken : 0),
                mib(ring[u32(MemoryType::Stream)]), mib(large[u32(MemoryType::Stream)]));
    std::fflush(stdout);
}

bool StagingBufferPool::Idle(u64 last_used_frame, Clock::time_point last_used, u64 idle_frames) const {
    return Gow3Memory::low ? now - last_used >= LOW_MEMORY_IDLE : frame - last_used_frame >= idle_frames;
}

void StagingBufferPool::TrimRing(Ring& ring) {
    auto& blocks = ring.blocks;
    for (size_t i = blocks.size(); i-- > 0;) {
        const Block& block = blocks[i];
        if (blocks.size() <= keep_blocks || !Idle(block.last_used_frame, block.last_used, RING_IDLE_FRAMES) ||
            !scheduler.IsFree(block.buffer->LastTick())) {
            continue;
        }
        blocks.erase(blocks.begin() + i);
        if (i < ring.current) {
            --ring.current;
        } else if (i == ring.current) {
            ring.current = 0;
        }
    }
    if (ring.current >= blocks.size()) {
        ring.current = 0;
    }
}

void StagingBufferPool::TrimLarge(std::vector<LargeBuffer>& cache) {
    std::erase_if(cache, [this](const LargeBuffer& entry) {
        return !entry.held && Idle(entry.last_used_frame, entry.last_used, LARGE_IDLE_FRAMES) &&
               scheduler.IsFree(entry.tick);
    });
}

void StagingBufferPool::PublishStats() const {
    using namespace Core::Devtools::Widget;
    if (!GpuMemoryViewer::IsEnabled()) {
        return;
    }
    static constexpr std::array<const char*, NUM_TYPES> names = {"DeviceLocal", "HostUncached",
                                                                 "HostCached"};
    GpuMemoryGroup group{.name = "Staging"};
    for (size_t i = 0; i < NUM_TYPES; ++i) {
        u64 bytes = 0;
        for (const Block& block : rings[i].blocks) {
            bytes += block.buffer->SizeBytes();
        }
        for (const LargeBuffer& entry : large_caches[i]) {
            bytes += entry.buffer->SizeBytes();
        }
        if (bytes != 0) {
            group.rows.push_back({.name = names[i], .bytes = bytes});
        }
    }
    GpuMemoryViewer::Publish(std::move(group));
}

} // namespace Vulkan
