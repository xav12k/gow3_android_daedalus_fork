// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <chrono>
#include <array>
#include <map>
#include <unordered_map>
#include <algorithm>
#include <bit>
#include <cstdlib>
#include <magic_enum/magic_enum.hpp>
#include "gow3_copy.h"
#include "gow3_toggles.h"
#include "common/alignment.h"
#include "core/memory.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/buffer_cache/memory_tracker.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"

#include <vk_mem_alloc.h>

namespace VideoCore {

static constexpr size_t GDS_BUFFER_SIZE = 64_KB;
static constexpr size_t STREAM_BUFFER_SIZE = 128_MB;
static constexpr size_t LOW_MEMORY_STREAM_BUFFER_SIZE = 64_MB; ///< gow3: "small data" in the Graphics memory line

static constexpr auto ARENA_USAGE =
    vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eTransferDst |
    vk::BufferUsageFlagBits::eUniformBuffer | vk::BufferUsageFlagBits::eStorageBuffer |
    vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eVertexBuffer |
    vk::BufferUsageFlagBits::eIndirectBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress;

std::optional<u32> FindMemoryType(const vk::PhysicalDeviceMemoryProperties& properties,
                                  vk::MemoryPropertyFlags wanted, u32 memory_type_bits) {
    for (u32 i = 0; i < properties.memoryTypeCount; ++i) {
        if (((memory_type_bits >> i) & 1) == 0) {
            continue;
        }
        const auto flags = properties.memoryTypes[i].propertyFlags;
        if ((flags & wanted) == wanted) {
            return i;
        }
    }
    return std::nullopt;
}

BufferCache::BufferCache(const Vulkan::Instance& instance_, Vulkan::Scheduler& scheduler_,
                         Vulkan::Runtime& runtime_, AmdGpu::Liverpool* liverpool_,
                         TextureCache& texture_cache_, PageManager& tracker)
    : instance{instance_}, scheduler{scheduler_}, runtime{runtime_},
      staging_pool{runtime_.GetStagingPool()}, liverpool{liverpool_},
      memory{Core::Memory::Instance()}, texture_cache{texture_cache_},
      memory_tracker{std::make_unique<MemoryTracker>(tracker)},
      stream_buffer{instance, scheduler, MemoryType::Stream,
                    Gow3Memory::low ? LOW_MEMORY_STREAM_BUFFER_SIZE : STREAM_BUFFER_SIZE},
      gds_buffer{instance, 0, GDS_BUFFER_SIZE, MemoryType::Stream, "GDS Buffer"},
      memory_semaphore{instance} {
    non_sparse_arenas = !instance.HasSparseBuffers();
    if (non_sparse_arenas) {
        // Ordinary dedicated buffers, all of it real memory. 4 MiB per page: with 32 MiB (erick r17) 2K23 held
        // 1280 MiB of arenas at match start on a 7 GB Mali phone, which then closed the game (2027-01-02).
        arena_page_bits = 22;
        while (arena_page_bits > MIN_BACKED_ARENA_PAGE_BITS &&
               (u64{2} << arena_page_bits) > instance.GetMaxBufferSize()) {
            --arena_page_bits;
        }
        ASSERT_MSG((u64{2} << arena_page_bits) <= instance.GetMaxBufferSize(),
                   "Mali non-sparse arenas exceed maxBufferSize");
        LOG_WARNING(Render_Vulkan, "Mali/PanVK: non-sparse arenas {} MiB, max buffer {} MiB",
                    (u64{1} << arena_page_bits) >> 20, instance.GetMaxBufferSize() >> 20);
    } else {
        while (arena_page_bits > MIN_ARENA_PAGE_BITS &&
               (u64{2} << arena_page_bits) > instance.GetMaxBufferSize()) {
            --arena_page_bits;
        }
    }
    arena_page_size = u64{1} << arena_page_bits;
    num_arena_pages = u64{1} << (ADDRESS_SPACE_BITS - arena_page_bits);
    if (arena_page_bits != MAX_ARENA_PAGE_BITS) {
        LOG_INFO(Render_Vulkan, "Buffer arenas of {} MiB (driver buffer limit {} MiB)",
                 arena_page_size >> 20, instance.GetMaxBufferSize() >> 20);
    }
    const vk::BufferCreateInfo probe_ci = {
        .flags = non_sparse_arenas ? vk::BufferCreateFlags{}
            : vk::BufferCreateFlagBits::eSparseBinding |
                  vk::BufferCreateFlagBits::eSparseResidency,
        .size = arena_page_size,
        .usage = ARENA_USAGE,
        .sharingMode = vk::SharingMode::eExclusive,
    };
    const vk::DeviceBufferMemoryRequirements req_info = {
        .pCreateInfo = &probe_ci,
    };
    const auto device = instance.GetDevice();
    const auto reqs = device.getBufferMemoryRequirements(req_info).memoryRequirements;
    ASSERT_MSG(reqs.memoryTypeBits != 0, "Driver has no supported buffer memory type");
    // 64 KiB BDA granularity shrinks the full guest address table from 512 to 128 MiB.
    block_size = Common::AlignUp(
        std::max<u64>(reqs.alignment, non_sparse_arenas ? 64_KB : MIN_BLOCK_SIZE),
        reqs.alignment);
    ASSERT_MSG(std::popcount(block_size) == 1, "Sparse block size {} is not a power of 2",
               block_size);
    block_shift = std::bit_width(block_size) - 1;
    blocks_per_arena_page = arena_page_size / block_size;
    blocks_per_arena_page_shift = arena_page_bits - block_shift;
    arena_memory_type_index =
        FindMemoryType(instance.GetMemoryProperties(), vk::MemoryPropertyFlagBits::eDeviceLocal,
                       reqs.memoryTypeBits)
            .value_or(static_cast<u32>(std::countr_zero(reqs.memoryTypeBits)));

    if (const char* env = std::getenv("GOW3_REUSE_BUFFERS");
        !non_sparse_arenas && Gow3Memory::low && !(env && env[0] == '0') &&
        !EmulatorSettings.IsDirectMemoryAccessEnabled()) {
        // gow3: reusing memory needs sparse binds, which Mali/PanVK does not have.
        uses = std::make_unique<Gow3Reuse::Uses>(ADDRESS_SPACE_BITS);
        idle_memory = std::make_unique<Gow3Reuse::Pool<vk::DeviceMemory>>(block_size);
        if (!uses->Valid()) {
            uses.reset();
        }
    }

    // gow3: shaders look addresses up in this table when they follow pointers themselves, which only
    // GOW3_DIRECT_MEMORY_ACCESS=1 lets them. It has an entry for every 16 KiB of 1 TiB: 512 MiB of graphics
    // memory (which a phone cannot swap out), and the list of faults another 8.
    if (!EmulatorSettings.IsDirectMemoryAccessEnabled()) {
        return;
    }
    const u64 bda_pagetable_size =
        (blocks_per_arena_page * num_arena_pages) * sizeof(vk::DeviceAddress);
    fault_manager = std::make_unique<FaultManager>(instance, scheduler, *this, block_shift,
                                                   blocks_per_arena_page * num_arena_pages);
    // Device-local memory has undefined initial contents. A random bit in
    // the GPU fault bitmap is interpreted as a guest address.
    if (non_sparse_arenas) {
        auto* fault_buffer = fault_manager->GetFaultBuffer();
        runtime.FillBuffer(fault_buffer, 0, fault_buffer->SizeBytes(), 0u);
    }
    bda_pagetable_buffer = std::make_unique<Buffer>(
        instance, 0, bda_pagetable_size, MemoryType::DeviceLocal, "BDA Page Table Buffer");
    runtime.FillBuffer(bda_pagetable_buffer.get(), 0u, bda_pagetable_size, 0u);
}

BufferCache::~BufferCache() = default;

void BufferCache::InvalidateMemory(VAddr device_addr, u64 size, bool assume_locks) {
    memory_tracker->InvalidateRegion(device_addr, size, [this, device_addr, size, assume_locks] {
        ReadMemory(device_addr, size, true, assume_locks);
    });
}

// gow3: the game fills its per-frame buffers (constants, skinning output) sequentially and
// every 4 KiB page cost a protection fault (~110k/s in the test scene, a fifth of each
// render worker's time in the kernel). A fault unprotects the aligned window around it instead;
// pages marked CPU-modified without being written only cost an upload when bound.
// Item: context = BufferCache, source = guest address, destination = host pointer, size,
// extra = the Buffer whose mapping holds the destination (flushed after the copy).
void BufferCache::RunGuestCopy(const Gow3Copy::Item& item) {
    auto* cache = static_cast<BufferCache*>(item.context);
    auto* dst = reinterpret_cast<u8*>(item.destination);
    cache->memory->CopySparseMemory(item.source, dst, item.size);
    auto* buffer = reinterpret_cast<Buffer*>(item.extra);
    buffer->Flush(dst - buffer->mapped_data.data(), item.size);
}

// Small guest copies run on the recording thread (it spins for work: no wakeup, and it is
// idle most of the time); PoolSmallCopies (toggle 524288) batches them for the copy threads.
void BufferCache::SmallGuestCopy(const Gow3Copy::Item& item) {
    if (scheduler.IsRecordingDeferred() && !Gow3Toggle::Disabled(Gow3Toggle::PoolSmallCopies)) {
        scheduler.RecordHostCopy([item] { item.run(item); });
        return;
    }
    Gow3Copy::QueueCopy(item);
}

void BufferCache::ExtendWriteFault(VAddr device_addr) {
    static const u64 window = [] {
        const char* env = std::getenv("GOW3_FAULT_WINDOW");
        const u64 kib = env ? std::strtoull(env, nullptr, 10) : 256;
        return std::bit_ceil(std::clamp<u64>(kib, 4, 1024)) * 1024;
    }();
    if (window <= TRACKER_BYTES_PER_PAGE || Gow3Toggle::Disabled(Gow3Toggle::FaultWindow)) {
        return;
    }
    memory_tracker->ExtendWriteFault(Common::AlignDown(device_addr, window), window);
}

void BufferCache::ReadMemory(VAddr device_addr, u64 size, bool is_write, bool assume_locks) {
    const auto flush_request = [this, device_addr, size, is_write] {
        const u32 first_block = device_addr >> block_shift;
        const u32 last_block = (device_addr + size - 1) >> block_shift;
        const auto* arena = GetArena(first_block, last_block);

        // GPU-modified ranges come as many small scattered islands,
        // so the download is widened to a window around the request
        constexpr u64 WindowSize = 512_KB;
        const VAddr arena_end = arena->cpu_addr + arena->size_bytes;
        const VAddr window_start =
            std::max<VAddr>(Common::AlignDown(device_addr, WindowSize), arena->cpu_addr);
        const VAddr window_end = std::min<VAddr>(
            std::max<VAddr>(window_start + WindowSize, device_addr + size), arena_end);
        DownloadMemory(arena, window_start, window_end - window_start);
        if (is_write) {
            memory_tracker->MarkRegionAsCpuModified(device_addr, size);
        }
    };
    if (assume_locks) {
        flush_request();
    } else {
        liverpool->SendCommand<true>(std::move(flush_request));
    }
}

void BufferCache::DownloadMemory(const Buffer* arena, VAddr device_addr, u64 size) {
    boost::container::small_vector<vk::BufferCopy, 1> copies;
    u64 total_size_bytes = 0;
    const VAddr arena_base = arena->cpu_addr;
    memory_tracker->ForEachDownloadRange<false>(device_addr, size, [&](u64 address, u64 size) {
        const auto add_download = [&](VAddr start, VAddr end) {
            const u64 new_offset = start - arena_base;
            const u64 new_size = end - start;
            copies.push_back(vk::BufferCopy{
                .srcOffset = new_offset,
                .dstOffset = total_size_bytes,
                .size = new_size,
            });
            // Align up to avoid cache conflicts
            constexpr u64 align = 64ULL;
            constexpr u64 mask = ~(align - 1ULL);
            total_size_bytes += (new_size + align - 1) & mask;
        };
        gpu_modified_ranges.ForEachInRange(address, size, add_download);
        gpu_modified_ranges.Subtract(address, size);
    });
    if (total_size_bytes == 0) {
        return;
    }
    const auto download = staging_pool.Request(total_size_bytes, VideoCore::MemoryType::HostCached);
    for (auto& copy : copies) {
        copy.dstOffset += download.offset;
    }
    runtime.CopyBuffer(arena, download.buffer, copies);
    scheduler.Finish();

    download.buffer->Invalidate(download.offset, download.size);
    for (const auto& copy : copies) {
        auto* dst_addr = std::bit_cast<u8*>(arena_base + copy.srcOffset);
        memory->TryWriteBacking(dst_addr, download.mapped + (copy.dstOffset - download.offset),
                                copy.size);
    }
    memory_tracker->UnmarkRegionAsGpuModified(device_addr, size);
}

namespace {
// gow3: GOW3_BUFFER_STATS=1 — how buffer bindings reach the GPU, by guest region (256 MiB),
// printed every 5 s: small read-only copies into the stream buffer, arena bindings, and the
// bytes those re-upload after CPU writes. Input for engine-level short paths.
struct BufferStats {
    struct Region {
        u64 stream_count{}, stream_bytes{}, arena_count{}, arena_bytes{}, upload_bytes{};
    };
    std::map<u64, Region> regions;
    /// Hot window: frame of the last binding per 64 KiB block, and the distribution of the
    /// frames between uses (1, 2, 3, 4, 5-8, 9-16, 17+): the ring's reuse distance.
    std::unordered_map<u64, u64> last_use;
    std::array<u64, 7> reuse{};
    std::chrono::steady_clock::time_point window = std::chrono::steady_clock::now();
    u64 calls = 0;
};
/// 256 MiB regions; 1 MiB inside the hot 0x104xxxxxxx window (the engine's frame data).
BufferStats& Stats();
void NoteHotUse(VAddr address, u32 size) {
    if ((address >> 28) != 0x104) {
        return;
    }
    auto& st = Stats();
    const u64 frame = Gow3Stats::gpu_frames.load(std::memory_order_relaxed);
    for (u64 block = address >> 16; block <= (address + size - 1) >> 16; ++block) {
        auto [it, inserted] = st.last_use.try_emplace(block, frame);
        if (!inserted && it->second != frame) {
            const u64 d = frame - it->second;
            ++st.reuse[d <= 4 ? d - 1 : d <= 8 ? 4 : d <= 16 ? 5 : 6];
            it->second = frame;
        }
    }
}
u64 RegionKey(VAddr address) {
    return (address >> 28) == 0x104 ? (address >> 20) | (1ull << 40) : address >> 28;
}
bool BufferStatsEnabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("GOW3_BUFFER_STATS");
        return value && value[0] == '1';
    }();
    return enabled;
}
BufferStats& Stats() {
    static BufferStats stats;
    return stats;
}
void PrintBufferStats() {
    auto& st = Stats();
    if ((++st.calls & 4095) != 0) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(now - st.window).count();
    if (seconds < 5.0) {
        return;
    }
    std::printf("Buffer stats (%.1f s, per second): region, stream copies/bytes, arena bindings, "
                "re-uploaded bytes\n", seconds);
    std::printf("  hot window reuse distance in frames (1,2,3,4,5-8,9-16,17+): %llu %llu %llu %llu "
                "%llu %llu %llu\n",
                (unsigned long long)st.reuse[0], (unsigned long long)st.reuse[1],
                (unsigned long long)st.reuse[2], (unsigned long long)st.reuse[3],
                (unsigned long long)st.reuse[4], (unsigned long long)st.reuse[5],
                (unsigned long long)st.reuse[6]);
    st.reuse = {};
    for (const auto& [region, r] : st.regions) {
        const u64 base = (region >> 40) ? (region & ((1ull << 40) - 1)) << 20 : region << 28;
        if ((region >> 40) && r.stream_bytes + r.upload_bytes < 1e6 * seconds) {
            continue; // quiet MiB of the hot window
        }
        std::printf("  %#012llx: %8.0f copies %8.2f MB, %8.0f arena %8.2f MB bound, %8.2f MB uploads\n",
                    static_cast<unsigned long long>(base), r.stream_count / seconds,
                    r.stream_bytes / seconds / 1e6, r.arena_count / seconds,
                    r.arena_bytes / seconds / 1e6,
                    r.upload_bytes / seconds / 1e6);
    }
    st.regions.clear();
    st.window = now;
}
} // namespace

std::pair<const Buffer*, u64> BufferCache::ObtainBuffer(VAddr device_addr, u32 size,
                                                        bool is_written, bool is_texel_buffer) {
    texture_cache.ResolveReadbacks(device_addr, size, true, ReadbackSource::BufferObtain);
    const bool stats = BufferStatsEnabled();
    if (stats) {
        PrintBufferStats();
        NoteHotUse(device_addr, size);
    }
    // For read-only buffers use device local stream buffer to reduce renderpass breaks.
    if (!is_written && size <= STREAM_THRESHOLD && !IsRegionGpuModified(device_addr, size)) {
        if (stats) {
            auto& region = Stats().regions[RegionKey(device_addr)];
            ++region.stream_count;
            region.stream_bytes += size;
        }
        // gow3: the guest data is copied on a copy thread, started now; submission and
        // guest-visible fences wait for it (Scheduler::WaitHostCopies).
        if (!stream_buffer.mapped_data.empty() &&
            !Gow3Toggle::Disabled(Gow3Toggle::DeferredStreamCopies)) {
            if (const auto offset = stream_buffer.Reserve(size, instance.UniformMinAlignment())) {
                SmallGuestCopy({
                    .run = &RunGuestCopy,
                    .context = this,
                    .source = device_addr,
                    .destination = reinterpret_cast<u64>(stream_buffer.mapped_data.data() + *offset),
                    .size = size,
                    .extra = reinterpret_cast<u64>(static_cast<Buffer*>(&stream_buffer)),
                });
                return {&stream_buffer, *offset};
            }
        }
        const auto [data, offset] = stream_buffer.Map(size, instance.UniformMinAlignment());
        memory->CopySparseMemory(device_addr, data, size);
        stream_buffer.Commit();
        return {&stream_buffer, offset};
    }
    const u64 first_block = device_addr >> block_shift;
    const u64 last_block = (device_addr + size - 1) >> block_shift;
    const auto* arena = GetArena(first_block, last_block);
    NoteUse(device_addr, size);
    EnsureResident(arena, first_block, last_block);
    const u64 uploaded_before = Gow3Stats::buffer_upload_bytes.load(std::memory_order_relaxed);
    SynchronizeMemory(arena, device_addr, size, is_written, is_texel_buffer);
    if (stats) {
        auto& region = Stats().regions[RegionKey(device_addr)];
        ++region.arena_count;
        region.arena_bytes += size;
        region.upload_bytes +=
            Gow3Stats::buffer_upload_bytes.load(std::memory_order_relaxed) - uploaded_before;
    }
    if (is_written) {
        gpu_modified_ranges.Add(device_addr, size);
    }
    return {arena, arena->Offset(device_addr)};
}

std::pair<const Buffer*, u64> BufferCache::ObtainBufferRanges(
    VAddr device_addr, u32 size, std::span<const CopyRange> requested, bool is_written) {
    const auto normalized = NormalizeCopyRanges(size, requested);
    if (!normalized || normalized->empty()) {
        return ObtainBuffer(device_addr, size, is_written);
    }
    // Resolve pending image downloads before acquiring any page-tracker locks.
    for (auto [offset, length] : *normalized) {
        texture_cache.ResolveReadbacks(device_addr + offset, length, true, ReadbackSource::BufferObtain);
    }
    const auto* arena = GetArena(device_addr >> block_shift, (device_addr + size - 1) >> block_shift);
    for (auto [offset, length] : *normalized) {
        NoteUse(device_addr + offset, length);
        EnsureResident(arena, (device_addr + offset) >> block_shift,
                       (device_addr + offset + length - 1) >> block_shift);
    }
    boost::container::small_vector<vk::BufferCopy, 4> copies;
    size_t bytes = 0;
    const Buffer* staging = nullptr;
    memory_tracker->ForEachUploadRanges(device_addr, *normalized, is_written,
        [&](u64 address, u64 length) {
            copies.emplace_back(bytes, address, length);
            bytes += length;
        }, [&] { staging = UploadCopies(arena, copies, bytes); });
    if (staging) runtime.CopyBuffer(staging, arena, copies);
    if (is_written) {
        for (auto [offset, length] : *normalized) gpu_modified_ranges.Add(device_addr + offset, length);
    }
    return {arena, arena->Offset(device_addr)};
}

std::pair<const Buffer*, u64> BufferCache::ObtainBufferForImage(VAddr device_addr, u32 size) {
    texture_cache.ResolveReadbacks(device_addr, size, true, ReadbackSource::BufferForImage);
    if (IsRegionGpuModified(device_addr, size)) {
        return ObtainBuffer(device_addr, size, false);
    }
    const auto staging = staging_pool.Request(size, VideoCore::MemoryType::HostUncached,
                                              instance.StorageMinAlignment());
    if (!Gow3Toggle::Disabled(Gow3Toggle::DeferredUploads)) {
        // gow3: texture data is copied on the copy threads (streaming: 100+ MB per frame);
        // the upload reads the staging only after submission, which waits for the copies.
        constexpr u64 Chunk = 1_MB;
        for (u64 offset = 0; offset < staging.size; offset += Chunk) {
            const Gow3Copy::Item item{
                .run = &RunGuestCopy,
                .context = this,
                .source = device_addr + offset,
                .destination = reinterpret_cast<u64>(staging.mapped + offset),
                .size = std::min(Chunk, staging.size - offset),
                .extra = reinterpret_cast<u64>(staging.buffer),
            };
            if (staging.size < Chunk) {
                SmallGuestCopy(item);
            } else {
                Gow3Copy::Async([item] { item.run(item); });
            }
        }
        return {staging.buffer, staging.offset};
    }
    memory->CopySparseMemory(device_addr, staging.mapped, staging.size);
    staging.Flush();
    return {staging.buffer, staging.offset};
}

bool BufferCache::IsRegionCpuModified(VAddr addr, size_t size) {
    return memory_tracker->IsRegionCpuModified(addr, size);
}

bool BufferCache::IsRegionGpuModified(VAddr addr, size_t size) {
    return memory_tracker->IsRegionGpuModified(addr, size);
}

void BufferCache::ProcessFaultBuffer() {
    fault_manager->ProcessFaultBuffer();
}

void BufferCache::SynchronizeDmaBuffers() {
    for (const auto& range : resident_ranges) {
        // One range of resident blocks can run across several arenas.
        for (u64 block = range.start; block < range.end;) {
            const Buffer* arena = address_space[block >> blocks_per_arena_page_shift];
            const u64 stop = std::min<u64>(range.end, (arena->cpu_addr + arena->size_bytes) >> block_shift);
            SynchronizeMemory(arena, block << block_shift, (stop - block) << block_shift, false, false);
            block = stop;
        }
    }
}

static constexpr u64 MaxBackedArenaBytes = 1536_MB;

const Buffer* BufferCache::AllocateArena(VAddr base, u64 bytes) {
    if (!non_sparse_arenas) {
        return &arenas.emplace_back(instance, base, bytes, MemoryType::Sparse);
    }

    // Full, dedicated VkBuffer allocations stay alive until shutdown, including
    // superseded arenas still referenced by GPU commands. Bound that pressure
    // before risking a device-wide Mali GPU/LMK stall.
    ASSERT_MSG(bytes <= MaxBackedArenaBytes - backed_arena_bytes,
               "Non-sparse arena memory budget exceeded: current={} MiB new={} MiB cap={} MiB",
               backed_arena_bytes >> 20, bytes >> 20, MaxBackedArenaBytes >> 20);

    const auto* arena = &arenas.emplace_back(instance, base, bytes, MemoryType::DeviceLocal);
    backed_arena_bytes += bytes;
    Gow3Memory::arena_bytes.fetch_add(bytes, std::memory_order_relaxed);
    // A sparse arena returns zeros for unbound blocks. An ordinary VkBuffer does
    // not: leaving untouched shader inputs uninitialized risks invalid guest data
    // and non-deterministic GPU behavior. Zero before any uploads or migration.
    runtime.FillBuffer(arena, 0, bytes, 0u);
    LOG_WARNING(Render_Vulkan, "PanVK backed arena: reserved={} MiB, cumulative={} MiB "
                               "(cap={} MiB), base={:#x}",
                bytes >> 20, backed_arena_bytes >> 20, MaxBackedArenaBytes >> 20, base);
    return arena;
}

const Buffer* BufferCache::GetArena(u64 first_block, u64 last_block) {
    const u64 first_page = first_block >> blocks_per_arena_page_shift;
    const u64 last_page = last_block >> blocks_per_arena_page_shift;
    // Mali: small pages, so a request can need many of them (2K23 asks for 224 MiB at match start).
    if (non_sparse_arenas) {
        return GrowArena(first_page, last_page);
    }
    ASSERT_MSG(last_page - first_page <= 1,
               "Buffer request cannot span more than two VA arena pages");

    const auto* first_arena = address_space[first_page];
    const auto* last_arena = address_space[last_page];
    if (first_arena == last_arena) {
        if (!first_arena) {
            const u64 base_block = Common::AlignDownPow2<u64>(first_block, blocks_per_arena_page);
            const u64 num_pages = last_page - first_page + 1;
            const auto* new_arena =
                AllocateArena(base_block << block_shift, num_pages << arena_page_bits);
            address_space[first_page] = new_arena;
            address_space[last_page] = new_arena;
        }
        return address_space[first_page];
    }

    LOG_WARNING(Render, "Migrating arena");

    const u64 first_addr = first_arena ? first_arena->cpu_addr : (first_page << arena_page_bits);
    const u64 first_size = first_arena ? first_arena->size_bytes : arena_page_size;
    const u64 last_size = last_arena ? last_arena->size_bytes : arena_page_size;

    const u64 base_block = first_addr >> block_shift;
    const u64 total_size = first_size + last_size;
    const u64 end_block = (first_addr + total_size) >> block_shift;
    const auto* new_arena = AllocateArena(first_addr, total_size);
    auto* bind = BindsForArena(new_arena);
    resident_ranges.ForEachInRange(base_block, end_block, [&](const Backing& backing) {
        const u64 start = std::max(base_block, backing.start);
        const u64 end = std::min(end_block, backing.end);
        bind->binds.push_back(vk::SparseMemoryBind{
            .resourceOffset = (start - base_block) << block_shift,
            .size = (end - start) << block_shift,
            .memory = backing.memory,
            .memoryOffset = backing.offset + ((start - backing.start) << block_shift),
        });
    });

    u64 base_page = first_addr >> arena_page_bits;
    for (u32 page = 0; page < (first_size >> arena_page_bits); ++page) {
        address_space[base_page + page] = new_arena;
    }
    base_page = last_page;
    for (u32 page = 0; page < (last_size >> arena_page_bits); ++page) {
        address_space[base_page + page] = new_arena;
    }
    return new_arena;
}

const Buffer* BufferCache::GrowArena(u64 first_page, u64 last_page) {
    const Buffer* first = address_space[first_page];
    if (first && first == address_space[last_page]) {
        return first;
    }

    // The new arena takes in every arena that it touches, as a whole.
    u64 begin = first_page, end = last_page + 1, biggest = 0;
    boost::container::small_vector<const Buffer*, 8> old;
    const auto take_in = [&] {
        for (u64 before_begin = ~0ULL, before_end = 0; before_begin != begin || before_end != end;) {
            before_begin = begin;
            before_end = end;
            for (u64 page = before_begin; page < before_end; ++page) {
                const Buffer* arena = address_space[page];
                if (!arena || std::find(old.begin(), old.end(), arena) != old.end()) {
                    continue;
                }
                old.push_back(arena);
                begin = std::min<u64>(begin, arena->cpu_addr >> arena_page_bits);
                end = std::max<u64>(end, (arena->cpu_addr + arena->size_bytes) >> arena_page_bits);
                biggest = std::max<u64>(biggest, arena->size_bytes >> arena_page_bits);
            }
        }
    };
    take_in();

    // Replaced arenas stay allocated, so an arena that grows page by page costs far more memory
    // than it holds: it grows to at least twice its size, if the budget allows that.
    if (biggest && end - begin < 2 * biggest) {
        const u64 wanted = std::min(begin + 2 * biggest, num_arena_pages);
        u64 grown = end;
        while (grown < wanted && !address_space[grown]) {
            ++grown;
        }
        if (((grown - begin) << arena_page_bits) <= MaxBackedArenaBytes - backed_arena_bytes) {
            end = grown;
        }
    }

    if (!old.empty()) {
        LOG_WARNING(Render, "Migrating arena");
    }
    const VAddr base = begin << arena_page_bits;
    const u64 bytes = (end - begin) << arena_page_bits;
    const auto* new_arena = AllocateArena(base, bytes);
    const u64 base_block = base >> block_shift;
    const u64 end_block = (base + bytes) >> block_shift;

    // Preserve data written by the GPU before rebasing an arena, then update BDA.
    for (const Buffer* arena : old) {
        const u64 old_begin = arena->cpu_addr >> block_shift;
        const u64 old_end = (arena->cpu_addr + arena->size_bytes) >> block_shift;
        resident_ranges.ForEachInRange(old_begin, old_end, [&](const Backing& backing) {
            const u64 start = std::max(old_begin, backing.start);
            const u64 stop = std::min(old_end, backing.end);
            if (stop <= start) {
                return;
            }
            const std::array copies{vk::BufferCopy{
                .srcOffset = (start << block_shift) - arena->cpu_addr,
                .dstOffset = (start << block_shift) - new_arena->cpu_addr,
                .size = (stop - start) << block_shift,
            }};
            runtime.CopyBuffer(arena, new_arena, copies);
        });
    }
    // gow3: the address table only exists when shaders follow pointers (see the constructor).
    resident_ranges.ForEachInRange(base_block, end_block, [&](const Backing& backing) {
        const u64 start = std::max(base_block, backing.start);
        const u64 stop = std::min(end_block, backing.end);
        if (stop <= start || !bda_pagetable_buffer) {
            return;
        }
        const u64 count = stop - start;
        const auto staging =
            staging_pool.Request(count * sizeof(vk::DeviceAddress), MemoryType::HostUncached);
        auto* addresses = reinterpret_cast<vk::DeviceAddress*>(staging.mapped);
        for (u64 block = start; block < stop; ++block) {
            *(addresses++) =
                new_arena->BufferDeviceAddress() + ((block << block_shift) - new_arena->cpu_addr);
        }
        staging.Flush();
        const std::array copies{vk::BufferCopy{
            .srcOffset = staging.offset,
            .dstOffset = start * sizeof(vk::DeviceAddress),
            .size = count * sizeof(vk::DeviceAddress),
        }};
        runtime.CopyBuffer(staging.buffer, bda_pagetable_buffer.get(), copies);
    });

    for (u64 page = begin; page < end; ++page) {
        address_space[page] = new_arena;
    }
    return new_arena;
}

void BufferCache::EnsureResident(const Buffer* arena, u64 first_block, u64 last_block) {
    u32 resident_blocks{};
    IntervalList bind_ranges;
    resident_ranges.ForEachGap(first_block, last_block + 1, [&](u64 start, u64 end) {
        resident_blocks += end - start;
        bind_ranges.Add({start, end});
    });

    if (bind_ranges.Empty()) {
        return;
    }
    Gow3Stats::Timer timer{Gow3Stats::t_resident};

    if (uses && idle_memory->Bytes() != 0) {
        // gow3: memory of older copies first. What nobody has asked for since then is out of `resident_ranges`,
        // so its old address gets memory again before it is used.
        IntervalList missing;
        for (const auto& range : bind_ranges) {
            u64 at = range.start;
            while (at < range.end) {
                const auto piece = idle_memory->Take(range.end - at);
                if (piece.blocks == 0) {
                    missing.Add({at, range.end});
                    break;
                }
                Backing backing;
                backing.start = at;
                backing.end = at + piece.blocks;
                backing.memory = piece.memory;
                backing.offset = piece.offset;
                resident_ranges.Add(backing);
                BindsForArena(arena)->binds.emplace_back(vk::SparseMemoryBind{
                    .resourceOffset = (at << block_shift) - arena->cpu_addr,
                    .size = piece.blocks << block_shift,
                    .memory = piece.memory,
                    .memoryOffset = piece.offset,
                });
                at += piece.blocks;
                resident_blocks -= static_cast<u32>(piece.blocks);
                reuse_bytes += piece.blocks << block_shift;
            }
        }
        bind_ranges = std::move(missing);
        if (bind_ranges.Empty()) {
            return;
        }
    }

    vk::DeviceMemory device_memory{};
    if (!non_sparse_arenas) {
        const vk::MemoryAllocateInfo alloc_info = {
            .allocationSize = resident_blocks << block_shift,
            .memoryTypeIndex = arena_memory_type_index,
        };
        device_memory = Vulkan::Check(instance.GetDevice().allocateMemory(alloc_info));
        Gow3Memory::arena_bytes.fetch_add(alloc_info.allocationSize, std::memory_order_relaxed);
    }

    boost::container::small_vector<vk::BufferCopy, 8> copies;
    // gow3: only shaders that follow pointers need the table (see the constructor).
    const bool has_table = bda_pagetable_buffer != nullptr;
    const auto staging =
        has_table ? staging_pool.Request(resident_blocks * sizeof(vk::DeviceAddress),
                                         MemoryType::HostUncached)
                  : Vulkan::StagingBufferRef{};

    u64 memory_offset{};
    ArenaBinds* binds = non_sparse_arenas ? nullptr : BindsForArena(arena);
    auto* bda_addrs = reinterpret_cast<vk::DeviceAddress*>(staging.mapped);
    u64 offset = staging.offset;
    for (const auto& range : bind_ranges) {
        Backing backing;
        backing.start = range.start;
        backing.end = range.end;
        backing.memory = device_memory;
        backing.offset = non_sparse_arenas ? range.start : memory_offset;
        resident_ranges.Add(backing);

        LOG_INFO(Render, "Making range start={}, end={} resident", backing.start, backing.end);

        const u64 resource_offset = (range.start << block_shift) - arena->cpu_addr;
        const u64 bind_size = (range.end - range.start) << block_shift;
        if (!non_sparse_arenas) {
            binds->binds.emplace_back(vk::SparseMemoryBind{
                .resourceOffset = resource_offset,
                .size = bind_size,
                .memory = device_memory,
                .memoryOffset = memory_offset,
            });
            memory_offset += bind_size;
        }
        if (!has_table) {
            continue;
        }

        for (u64 block = 0; block < bind_size; block += block_size) {
            *(bda_addrs++) = arena->BufferDeviceAddress() + resource_offset + block;
        }
        const u64 copy_size = (backing.end - backing.start) * sizeof(vk::DeviceAddress);
        copies.emplace_back(offset, backing.start * sizeof(vk::DeviceAddress), copy_size);
        offset += copy_size;
    }

    if (has_table) {
        staging.Flush();
        runtime.CopyBuffer(staging.buffer, bda_pagetable_buffer.get(), copies);
    }
}

bool BufferCache::SynchronizeMemory(const Buffer* arena, VAddr device_addr, u32 size,
                                    bool is_written, bool is_texel_buffer) {
    boost::container::small_vector<vk::BufferCopy, 4> copies;
    size_t total_size_bytes{};
    const Buffer* src_buffer{};
    memory_tracker->ForEachUploadRange(
        device_addr, size, is_written,
        [&](u64 addr, u64 size) {
            copies.emplace_back(total_size_bytes, addr, size);
            total_size_bytes += size;
        },
        [&] { src_buffer = UploadCopies(arena, copies, total_size_bytes); });

    if (src_buffer) {
        runtime.CopyBuffer(src_buffer, arena, copies);
    }
    if (is_texel_buffer && !is_written) {
        return SynchronizeMemoryFromImage(arena, device_addr, size);
    }
    return false;
}

const Buffer* BufferCache::UploadCopies(const Buffer* arena, std::span<vk::BufferCopy> copies,
                                        size_t total_size_bytes) {
    if (copies.empty()) {
        return nullptr;
    }
    // Resolve before launching host copies: a copy-thread fault could deadlock submission.
    for (const auto& copy : copies) {
        texture_cache.ResolveReadbacks(copy.dstOffset, copy.size, true, ReadbackSource::BufferUpload);
    }
    Gow3Stats::buffer_upload_bytes.fetch_add(total_size_bytes, std::memory_order_relaxed);
    const auto staging = staging_pool.Request(total_size_bytes, MemoryType::HostUncached);
    // gow3: the guest memory is copied into staging on the copy threads, started now in
    // groups of about 1 MiB; submission and guest-visible fences wait for them
    // (Scheduler::WaitHostCopies).
    if (!Gow3Toggle::Disabled(Gow3Toggle::DeferredUploads) && total_size_bytes < 1_MB) {
        // Small uploads join the calling thread's batch.
        for (auto& copy : copies) {
            SmallGuestCopy({
                .run = &RunGuestCopy,
                .context = this,
                .source = copy.dstOffset,
                .destination = reinterpret_cast<u64>(staging.mapped + copy.srcOffset),
                .size = copy.size,
                .extra = reinterpret_cast<u64>(staging.buffer),
            });
            copy.srcOffset += staging.offset;
            copy.dstOffset -= arena->cpu_addr;
        }
        return staging.buffer;
    }
    if (!Gow3Toggle::Disabled(Gow3Toggle::DeferredUploads)) {
        struct HostCopy {
            VAddr source;
            u8* destination;
            u64 size;
        };
        using Group = boost::container::small_vector<HostCopy, 8>;
        auto group = std::make_shared<Group>();
        u64 group_bytes = 0;
        const auto launch = [&] {
            Gow3Copy::Async([group, memory = memory, staging] {
                for (const auto& copy : *group) {
                    memory->CopySparseMemory(copy.source, copy.destination, copy.size);
                }
                staging.Flush();
            });
        };
        for (auto& copy : copies) {
            group->push_back({copy.dstOffset, staging.mapped + copy.srcOffset, copy.size});
            group_bytes += copy.size;
            copy.srcOffset += staging.offset;
            copy.dstOffset -= arena->cpu_addr;
            if (group_bytes >= 1_MB) {
                launch();
                group = std::make_shared<Group>();
                group_bytes = 0;
            }
        }
        if (!group->empty()) {
            launch();
        }
        return staging.buffer;
    }
    const auto copy = [&](std::size_t i) {
        memory->CopySparseMemory(copies[i].dstOffset, staging.mapped + copies[i].srcOffset,
                                 copies[i].size);
    };
    if (total_size_bytes >= 2_MB && copies.size() > 1) {
        Gow3Copy::ParallelFor(copies.size(), copy);
    } else {
        for (std::size_t i = 0; i < copies.size(); ++i) {
            copy(i);
        }
    }
    for (auto& copy : copies) {
        copy.srcOffset += staging.offset;
        copy.dstOffset -= arena->cpu_addr;
    }
    staging.Flush();
    return staging.buffer;
}

bool BufferCache::SynchronizeMemoryFromImage(const Buffer* arena, VAddr device_addr, u32 size) {
    if (auto type = texture_cache.IsMeta(device_addr)) {
        if (*type == TextureCache::MetaType::HTile) {
            static constexpr u32 ZmaskUncompressed = 0xf;
            runtime.FillBuffer(arena, arena->Offset(device_addr), size, ZmaskUncompressed);
            return true;
        } else {
            LOG_WARNING(Render_Vulkan, "Unhandled metadata type {}", magic_enum::enum_name(*type));
        }
    }
    // gow3: most texel buffers alias no image; remember misses until images change.
    const u64 generation = texture_cache.RegistryGeneration();
    auto& miss = image_miss_cache[((device_addr >> 6) ^ size * 0x9E3779B1u) % image_miss_cache.size()];
    if (miss.address == device_addr && miss.size == size && miss.generation == generation &&
        !Gow3Toggle::Disabled(Gow3Toggle::TextureBindingMemo)) {
        return false;
    }
    const ImageId image_id = texture_cache.FindImageFromRange(device_addr, size);
    if (!image_id) {
        miss = {device_addr, size, generation};
        return false;
    }
    // gow3: the lookups above only read what the texture binding helper leaves alone; the
    // copy below changes image state, so the helper finishes first.
    runtime.BeforeImageAccess();
    Image& image = texture_cache.GetImage(image_id);
    ASSERT_MSG(device_addr == image.info.guest_address,
               "Texel buffer aliases image subresources {:x} : {:x}", device_addr,
               image.info.guest_address);
    const u64 arena_offset = arena->Offset(device_addr);
    boost::container::small_vector<vk::BufferImageCopy, 8> buffer_copies;
    for (u32 mip = 0; mip < image.info.resources.levels; mip++) {
        const auto& mip_info = image.info.mips_layout[mip];
        const u32 width = std::max(image.info.size.width >> mip, 1u);
        const u32 height = std::max(image.info.size.height >> mip, 1u);
        const u32 depth = std::max(image.info.size.depth >> mip, 1u);
        if (arena_offset + mip_info.offset + mip_info.size > arena->size_bytes) {
            break;
        }
        buffer_copies.push_back(vk::BufferImageCopy{
            .bufferOffset = mip_info.offset,
            .bufferRowLength = mip_info.pitch,
            .bufferImageHeight = mip_info.height,
            .imageSubresource{
                .aspectMask = image.aspect_mask & ~vk::ImageAspectFlagBits::eStencil,
                .mipLevel = mip,
                .baseArrayLayer = 0,
                .layerCount = image.info.resources.layers,
            },
            .imageOffset = {0, 0, 0},
            .imageExtent = {width, height, depth},
        });
    }
    if (buffer_copies.empty()) {
        return false;
    }
    auto& tile_manager = texture_cache.GetTileManager();
    tile_manager.TileImage(image, buffer_copies, arena, arena_offset);
    return true;
}

void BufferCache::NoteUnmapped(VAddr device_addr, u64 size) {
    if (uses) {
        uses->Gone(device_addr, size, reuse_now.load(std::memory_order_relaxed) + 1);
    }
}

void BufferCache::TickReuse() {
    if (!uses) {
        return;
    }
    const u32 now = 1 + static_cast<u32>(std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::steady_clock::now() - reuse_start).count());
    reuse_now.store(now, std::memory_order_relaxed);
    if (now < reuse_looked + 5) {
        return;
    }
    reuse_looked = now;
    // Parts of the address space that have memory, whole chunks only.
    boost::container::small_vector<std::pair<u64, u64>, 32> found;
    const u64 chunk_blocks = std::max<u64>(Gow3Reuse::CHUNK >> block_shift, 1);
    for (const Backing& backing : resident_ranges) {
        for (u64 at = backing.start; at < backing.end;) {
            const u64 end = std::min<u64>(backing.end, Common::AlignDownPow2<u64>(at, chunk_blocks) + chunk_blocks);
            const u64 chunk = (at << block_shift) >> Gow3Reuse::CHUNK_BITS;
            if (uses->Idle(chunk, now)) {
                const VAddr address = at << block_shift;
                const u64 size = (end - at) << block_shift;
                const bool written = IsRegionGpuModified(address, size) || gpu_modified_ranges.Intersects(address, size);
                // What the graphics chip wrote exists only here: it stays, unless the game has given the memory back.
                if (!written || uses->Dead(chunk)) {
                    if (!found.empty() && found.back().second == at) {
                        found.back().second = end;
                    } else {
                        found.emplace_back(at, end);
                    }
                }
            }
            at = end;
        }
    }
    for (const auto& [start, end] : found) {
        const VAddr address = start << block_shift;
        const u64 size = (end - start) << block_shift;
        resident_ranges.ForEachInRange(start, end, [&](const Backing& backing) {
            const u64 from = std::max(start, backing.start), to = std::min(end, backing.end);
            idle_memory->Add(backing.memory, backing.offset + ((from - backing.start) << block_shift), to - from);
        });
        resident_ranges.Remove(start, end);
        gpu_modified_ranges.Subtract(address, size);
        memory_tracker->UnmarkRegionAsGpuModified(address, size);
        memory_tracker->MarkRegionAsCpuModified(address, size); // copied again when it is needed again
    }
    if ((!found.empty() || now >= reuse_told + 60) && now >= reuse_told + 10 && (idle_memory->Bytes() || reuse_bytes)) {
        reuse_told = now;
        std::printf("Copies of game buffers: %llu MiB wait for their next use, %llu MiB used again so far\n",
                    static_cast<unsigned long long>(idle_memory->Bytes() >> 20),
                    static_cast<unsigned long long>(reuse_bytes >> 20));
    }
}

void BufferCache::SubmitPendingArenaBinds(Vulkan::SubmitInfo& info) {
    if (pending_binds.empty()) {
        return;
    }
    ASSERT_MSG(!non_sparse_arenas, "Unexpected sparse bind on non-sparse driver");

    std::vector<vk::SparseBufferMemoryBindInfo> buffer_binds;
    buffer_binds.reserve(pending_binds.size());

    for (const auto& binds : pending_binds) {
        buffer_binds.emplace_back(vk::SparseBufferMemoryBindInfo{
            .buffer = binds.arena->Handle(),
            .bindCount = static_cast<u32>(binds.binds.size()),
            .pBinds = binds.binds.data(),
        });
    }

    const u64 signal_tick = memory_semaphore.NextTick();
    const auto signal_sema = memory_semaphore.Handle();

    const vk::TimelineSemaphoreSubmitInfo timeline_si = {
        .signalSemaphoreValueCount = 1u,
        .pSignalSemaphoreValues = &signal_tick,
    };

    const vk::BindSparseInfo sparse_info = {
        .pNext = &timeline_si,
        .bufferBindCount = static_cast<u32>(buffer_binds.size()),
        .pBufferBinds = buffer_binds.data(),
        .signalSemaphoreCount = 1u,
        .pSignalSemaphores = &signal_sema,
    };

    info.AddWait(signal_sema, signal_tick);
    auto submit_result = instance.GetSparseQueue().bindSparse(sparse_info);
    ASSERT_MSG(submit_result != vk::Result::eErrorDeviceLost, "Device lost during submit");

    pending_binds.clear();
}

} // namespace VideoCore
