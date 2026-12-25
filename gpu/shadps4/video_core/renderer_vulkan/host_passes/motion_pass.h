// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: frame generation. Makes the picture in the middle of the last two pictures of the game, from the pictures
// alone: brightness pyramids, a search for what moved where, and both pictures shifted half the way
// (host_shaders/motion_*.comp). At 960x540 on purpose: before the picture is enlarged for the screen.
#pragma once

#include <array>
#include <initializer_list>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

VK_DEFINE_HANDLE(VmaAllocation)
VK_DEFINE_HANDLE(VmaAllocator)

namespace Vulkan::HostPasses {

class MotionPass {
public:
    void Create(vk::Device device, VmaAllocator allocator);
    void Destroy();

    /// Takes in the finished picture of the game (RGBA8, in eTransferSrcOptimal, `size` pixels) and, when the one
    /// before it is known too, makes the picture between them. True: View() shows it (in eShaderReadOnlyOptimal).
    bool Record(vk::CommandBuffer cmdbuf, vk::Image picture, vk::Extent2D size);

    /// The next picture is the first one again: what came before does not belong to it.
    void Forget() {
        known = false;
    }

    /// Like the view of the game's own picture: sRGB, no alpha, red and blue swapped when `swapped`.
    [[nodiscard]] vk::ImageView View(bool swapped) const {
        return swapped ? middle_swapped : middle_srgb;
    }

private:
    struct Image {
        vk::Image image{};
        vk::ImageView view{};
        VmaAllocation allocation{};
        vk::Extent2D size{};
    };
    struct Push {
        std::array<s32, 2> size, from, grid;
        s32 mode, reach;
    };
    enum Shader : u32 { Luma, Search, Smooth, FindCut, Between, NumShaders };
    static constexpr u32 Levels = 4;

    Image MakeImage(vk::Extent2D size, vk::Format format, vk::ImageUsageFlags usage, const void* next = nullptr);
    void FreeImages();
    void TurnMiddle(vk::CommandBuffer cmdbuf, bool show);
    void Resize(vk::CommandBuffer cmdbuf, vk::Extent2D size);
    void Dispatch(vk::CommandBuffer cmdbuf, Shader shader, const Image& result,
                  std::initializer_list<const Image*> read, vk::Extent2D from, s32 mode, s32 reach = 0);

    vk::Device device{};
    VmaAllocator allocator{};
    vk::UniqueDescriptorSetLayout set_layout;
    vk::UniquePipelineLayout pipeline_layout;
    std::array<vk::UniquePipeline, NumShaders> pipelines;
    vk::UniqueSampler sampler;

    vk::Extent2D size{};
    std::array<Image, 2> pictures;                  ///< the last two, one after the other
    std::array<std::array<Image, Levels>, 2> luma;  ///< of these pictures, half the size each
    std::array<Image, 5> fields;                    ///< three grids, the finest refined, the finest smoothed
    Image cut, middle;
    vk::ImageView middle_srgb{}, middle_swapped{};
    u32 current = 0;
    bool known = false;
    bool shown = false; ///< the middle picture is in eShaderReadOnlyOptimal
};

} // namespace Vulkan::HostPasses
