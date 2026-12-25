// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: see motion_pass.h. tests/test_motion_shaders.cpp runs the same passes in the same order on a PC.

#include "video_core/renderer_vulkan/host_passes/motion_pass.h"

#include <span>
#include <string>
#include <boost/container/static_vector.hpp>
#include <vk_mem_alloc.h>

#include "common/assert.h"
#include "video_core/host_shaders/motion_between_comp.h"
#include "video_core/host_shaders/motion_check_comp.h"
#include "video_core/host_shaders/motion_luma_comp.h"
#include "video_core/host_shaders/motion_search_comp.h"
#include "video_core/host_shaders/motion_smooth_comp.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/texture_cache/image_formats.h"

namespace Vulkan::HostPasses {

namespace {
constexpr u32 NumBindings = 5; // what is written, and at most four pictures that are read
constexpr vk::ImageSubresourceRange Whole{
    .aspectMask = vk::ImageAspectFlagBits::eColor, .levelCount = 1, .layerCount = 1};

/// Everything the passes wrote is there for the next ones. All of our images stay in eGeneral.
void Wait(vk::CommandBuffer cmdbuf, vk::PipelineStageFlags2 from, vk::AccessFlags2 written) {
    const vk::MemoryBarrier2 barrier{
        .srcStageMask = from,
        .srcAccessMask = written,
        .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderStorageWrite,
    };
    cmdbuf.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &barrier});
}
void WaitForPasses(vk::CommandBuffer cmdbuf) {
    Wait(cmdbuf, vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite);
}
} // namespace

void MotionPass::Create(vk::Device device_, VmaAllocator allocator_) {
    device = device_;
    allocator = allocator_;
    std::array<vk::DescriptorSetLayoutBinding, NumBindings> bindings;
    for (u32 i = 0; i < NumBindings; ++i) {
        bindings[i] = {
            .binding = i,
            .descriptorType = i ? vk::DescriptorType::eCombinedImageSampler : vk::DescriptorType::eStorageImage,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
        };
    }
    set_layout = Check<"create motion set layout">(device.createDescriptorSetLayoutUnique({
        .flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
        .bindingCount = NumBindings,
        .pBindings = bindings.data(),
    }));
    const vk::PushConstantRange push{.stageFlags = vk::ShaderStageFlagBits::eCompute, .size = sizeof(Push)};
    pipeline_layout = Check<"create motion pipeline layout">(device.createPipelineLayoutUnique({
        .setLayoutCount = 1,
        .pSetLayouts = &*set_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push,
    }));
    const std::array<std::span<const u32>, NumShaders> codes{
        MOTION_LUMA_COMP, MOTION_SEARCH_COMP, MOTION_SMOOTH_COMP, MOTION_CHECK_COMP, MOTION_BETWEEN_COMP};
    for (u32 i = 0; i < NumShaders; ++i) {
        const auto module = CompileSPV(codes[i], device);
        pipelines[i] = Check<"create motion pipeline">(device.createComputePipelineUnique(
            {}, {.stage = {.stage = vk::ShaderStageFlagBits::eCompute, .module = module, .pName = "main"},
                 .layout = *pipeline_layout}));
        device.destroyShaderModule(module);
    }
    sampler = Check<"create motion sampler">(device.createSamplerUnique({
        .magFilter = vk::Filter::eLinear,
        .minFilter = vk::Filter::eLinear,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToEdge,
        .addressModeV = vk::SamplerAddressMode::eClampToEdge,
        .addressModeW = vk::SamplerAddressMode::eClampToEdge,
    }));
}

void MotionPass::Destroy() {
    if (device) {
        FreeImages();
    }
}

MotionPass::Image MotionPass::MakeImage(vk::Extent2D extent, vk::Format format, vk::ImageUsageFlags usage,
                                        const void* next) {
    Image made{.size = extent};
    const vk::ImageCreateInfo info{
        .pNext = next,
        .flags = next ? vk::ImageCreateFlagBits::eMutableFormat : vk::ImageCreateFlags{},
        .imageType = vk::ImageType::e2D,
        .format = format,
        .extent = {extent.width, extent.height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = vk::SampleCountFlagBits::e1,
        .usage = usage | vk::ImageUsageFlagBits::eSampled,
    };
    const VmaAllocationCreateInfo where{.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    const VkImageCreateInfo plain = info;
    VkImage image{};
    const VkResult result = vmaCreateImage(allocator, &plain, &where, &image, &made.allocation, nullptr);
    ASSERT_MSG(result == VK_SUCCESS, "No image for frame generation: {}", vk::to_string(vk::Result{result}));
    made.image = vk::Image{image};
    made.view = Check<"create motion view">(device.createImageView({
        .image = made.image,
        .viewType = vk::ImageViewType::e2D,
        .format = format,
        .subresourceRange = Whole,
    }));
    return made;
}

void MotionPass::FreeImages() {
    const auto free = [this](Image& image) {
        if (image.image) {
            device.destroyImageView(image.view);
            vmaDestroyImage(allocator, image.image, image.allocation);
        }
        image = {};
    };
    for (auto& image : pictures) free(image);
    for (auto& levels : luma) for (auto& image : levels) free(image);
    for (auto& image : fields) free(image);
    free(cut);
    for (auto* view : {&middle_srgb, &middle_swapped}) {
        if (*view) device.destroyImageView(*view);
        *view = nullptr;
    }
    free(middle);
}

void MotionPass::Resize(vk::CommandBuffer cmdbuf, vk::Extent2D wanted) {
    if (size.width) {
        // Another size of the game's picture is rare (a new setting): nothing may use the old images any more.
        static_cast<void>(device.waitIdle());
        FreeImages();
    }
    size = wanted;
    known = shown = false;
    using enum vk::ImageUsageFlagBits;
    const auto half = [](vk::Extent2D e) { return vk::Extent2D{(e.width + 1) / 2, (e.height + 1) / 2}; };
    for (auto& image : pictures) {
        image = MakeImage(size, vk::Format::eR8G8B8A8Unorm, eTransferDst);
    }
    for (auto& levels : luma) {
        vk::Extent2D extent = size;
        for (auto& image : levels) {
            extent = half(extent);
            image = MakeImage(extent, vk::Format::eR8Unorm, eStorage);
        }
    }
    const std::array field_sizes{luma[0][3].size, luma[0][2].size, luma[0][1].size, luma[0][1].size, luma[0][1].size};
    for (u32 i = 0; i < fields.size(); ++i) {
        fields[i] = MakeImage(field_sizes[i], vk::Format::eR16G16B16A16Sfloat, eStorage);
    }
    cut = MakeImage({1, 1}, vk::Format::eR16G16B16A16Sfloat, eStorage);
    middle = MakeImage(size, vk::Format::eR8G8B8A8Unorm, eStorage,
                       VideoCore::ImageFormats::Narrow(vk::Format::eR8G8B8A8Unorm));
    for (const bool swapped : {false, true}) {
        const vk::ImageViewUsageCreateInfo usage{.usage = eSampled}; // sRGB cannot be written by a shader
        using enum vk::ComponentSwizzle;
        (swapped ? middle_swapped : middle_srgb) = Check<"create middle view">(device.createImageView({
            .pNext = &usage,
            .image = middle.image,
            .viewType = vk::ImageViewType::e2D,
            .format = vk::Format::eR8G8B8A8Srgb,
            .components = {swapped ? eB : eR, eG, swapped ? eR : eB, eOne},
            .subresourceRange = Whole,
        }));
    }
    boost::container::static_vector<vk::ImageMemoryBarrier2, 32> barriers;
    const auto open = [&](const Image& image) {
        barriers.push_back({
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
            .oldLayout = vk::ImageLayout::eUndefined,
            .newLayout = vk::ImageLayout::eGeneral,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image.image,
            .subresourceRange = Whole,
        });
    };
    for (const auto& image : pictures) open(image);
    for (const auto& levels : luma) for (const auto& image : levels) open(image);
    for (const auto& image : fields) open(image);
    open(cut);
    open(middle);
    cmdbuf.pipelineBarrier2(
        {.imageMemoryBarrierCount = u32(barriers.size()), .pImageMemoryBarriers = barriers.data()});
}

void MotionPass::Dispatch(vk::CommandBuffer cmdbuf, Shader shader, const Image& result,
                          std::initializer_list<const Image*> read, vk::Extent2D from, s32 mode, s32 reach) {
    std::array<vk::DescriptorImageInfo, NumBindings> images;
    std::array<vk::WriteDescriptorSet, NumBindings> writes;
    images[0] = {.imageView = result.view, .imageLayout = vk::ImageLayout::eGeneral};
    u32 count = 1;
    for (const Image* image : read) {
        images[count++] = {.sampler = *sampler, .imageView = image->view, .imageLayout = vk::ImageLayout::eGeneral};
    }
    for (u32 i = 0; i < count; ++i) {
        writes[i] = {
            .dstBinding = i,
            .descriptorCount = 1,
            .descriptorType = i ? vk::DescriptorType::eCombinedImageSampler : vk::DescriptorType::eStorageImage,
            .pImageInfo = &images[i],
        };
    }
    const auto pair = [](vk::Extent2D e) { return std::array{s32(e.width), s32(e.height)}; };
    const Push push{pair(result.size), pair(from), pair(fields[4].size), mode, reach};
    cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, *pipelines[shader]);
    cmdbuf.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, *pipeline_layout, 0,
                                vk::ArrayProxy<const vk::WriteDescriptorSet>(count, writes.data()));
    cmdbuf.pushConstants(*pipeline_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push), &push);
    const u32 group = shader == FindCut ? 1 : 8;
    cmdbuf.dispatch((result.size.width + group - 1) / group, (result.size.height + group - 1) / group, 1);
}

void MotionPass::TurnMiddle(vk::CommandBuffer cmdbuf, bool show) {
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    const vk::ImageMemoryBarrier2 barrier{
        .srcStageMask = show ? Stage::eComputeShader : Stage::eFragmentShader,
        .srcAccessMask = show ? Access::eShaderStorageWrite : Access::eNone,
        .dstStageMask = show ? Stage::eFragmentShader : Stage::eComputeShader,
        .dstAccessMask = show ? Access::eShaderSampledRead : Access::eShaderStorageWrite,
        .oldLayout = show ? vk::ImageLayout::eGeneral : vk::ImageLayout::eShaderReadOnlyOptimal,
        .newLayout = show ? vk::ImageLayout::eShaderReadOnlyOptimal : vk::ImageLayout::eGeneral,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = middle.image,
        .subresourceRange = Whole,
    };
    cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier});
    shown = show;
}

bool MotionPass::Record(vk::CommandBuffer cmdbuf, vk::Image picture, vk::Extent2D wanted) {
    if (wanted != size) {
        Resize(cmdbuf, wanted);
    }
    if (auto* profiler = GpuProfiler::Get()) {
        profiler->Mark(0x6d6f74696f6eull, [] { return std::string{"frame generation"}; });
    }
    current ^= 1;
    const Image& now = pictures[current];
    const Image& before = pictures[current ^ 1];
    // The pictures before this one still read these images: this one is recorded behind them on the same queue.
    const vk::MemoryBarrier2 done{
        .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eFragmentShader |
                        vk::PipelineStageFlagBits2::eTransfer,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite | vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eTransfer | vk::PipelineStageFlagBits2::eComputeShader,
        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite | vk::AccessFlagBits2::eShaderStorageWrite |
                         vk::AccessFlagBits2::eShaderSampledRead,
    };
    cmdbuf.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &done});
    const vk::ImageSubresourceLayers layer{.aspectMask = vk::ImageAspectFlagBits::eColor, .layerCount = 1};
    cmdbuf.copyImage(picture, vk::ImageLayout::eTransferSrcOptimal, now.image, vk::ImageLayout::eGeneral,
                     vk::ImageCopy{.srcSubresource = layer, .dstSubresource = layer,
                                   .extent = {size.width, size.height, 1}});
    Wait(cmdbuf, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite);

    auto& levels = luma[current];
    const auto& levels_before = luma[current ^ 1];
    for (u32 i = 0; i < Levels; ++i) {
        const Image& from = i ? levels[i - 1] : now;
        Dispatch(cmdbuf, Luma, levels[i], {&from}, from.size, i ? 1 : 0);
        WaitForPasses(cmdbuf);
    }
    if (!known) {
        known = true;
        return false;
    }
    const auto search = [&](u32 field, u32 level, const Image& coarser, s32 mode) {
        Dispatch(cmdbuf, Search, fields[field], {&levels_before[level], &levels[level], &coarser},
                 levels[level].size, mode, 3);
        WaitForPasses(cmdbuf);
    };
    search(0, 3, levels[3], 1);
    search(1, 2, fields[0], 0);
    search(2, 1, fields[1], 0);
    search(3, 0, fields[2], 2);
    Dispatch(cmdbuf, Smooth, fields[4], {&fields[3]}, fields[3].size, 0);
    WaitForPasses(cmdbuf);
    Dispatch(cmdbuf, FindCut, cut, {&fields[4]}, fields[4].size, 0);
    WaitForPasses(cmdbuf);
    if (shown) {
        TurnMiddle(cmdbuf, false);
    }
    Dispatch(cmdbuf, Between, middle, {&before, &now, &fields[4], &cut}, size, 0);
    TurnMiddle(cmdbuf, true);
    return true;
}

} // namespace Vulkan::HostPasses
