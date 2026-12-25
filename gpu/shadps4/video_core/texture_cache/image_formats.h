// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: the formats an image is viewed with, told to the driver when the image is created.
//
// A game may read the same memory in several formats, so every image is created "mutable". Without a list of
// the formats a driver has to expect all of the same size, and Turnip gives up more than it has to: on every
// chip before the Adreno 750 it then stores colour images row by row (tu_image.cc, tu_image_init():
// format_list_has_swaps() is true without a list, so force_linear_tile), neither in tiles nor compressed. A
// texture then misses the texture cache for most of its rows, and a pass moves several times the memory it
// needs. PC games on the same driver go through DXVK, which always gives the list.
//
// Narrow(): the list an image starts with, its own format and the twin that shares its compression.
// Wider(): the list once the game asks for another format: in tiles, not compressed. Formats that do not fit
// in there either: no list, as before. Runtime::WidenFormats copies the contents over, once per image.
#pragma once

#include <algorithm>
#include <array>
#include <cstdlib>
#include <span>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace VideoCore::ImageFormats {

/// GOW3_FORMAT_LISTS=0: no lists, as before.
inline bool Enabled() {
    static const bool enabled = [] {
        const char* env = std::getenv("GOW3_FORMAT_LISTS");
        return !env || env[0] != '0';
    }();
    return enabled;
}

/// The other format with the same bytes and the same compression (fd6_ubwc_compat_mode() in Mesa), if there is
/// one. R8 and R16 have none there: together with their twins they would stay uncompressed.
constexpr vk::Format Twin(vk::Format format) {
    using enum vk::Format;
    constexpr std::array<std::pair<vk::Format, vk::Format>, 15> pairs{{
        {eR8G8B8A8Unorm, eR8G8B8A8Srgb},
        {eR8G8B8A8Uint, eR8G8B8A8Sint},
        {eB8G8R8A8Unorm, eB8G8R8A8Srgb},
        {eR8G8Unorm, eR8G8Srgb},
        {eR8G8Uint, eR8G8Sint},
        {eR16G16Uint, eR16G16Sint},
        {eR16G16B16A16Uint, eR16G16B16A16Sint},
        {eR32Uint, eR32Sint},
        {eR32G32Uint, eR32G32Sint},
        {eR32G32B32A32Uint, eR32G32B32A32Sint},
        {eBc1RgbaUnormBlock, eBc1RgbaSrgbBlock},
        {eBc1RgbUnormBlock, eBc1RgbSrgbBlock},
        {eBc2UnormBlock, eBc2SrgbBlock},
        {eBc3UnormBlock, eBc3SrgbBlock},
        {eBc7UnormBlock, eBc7SrgbBlock},
    }};
    for (const auto& [a, b] : pairs) {
        if (format == a) {
            return b;
        }
        if (format == b) {
            return a;
        }
    }
    return eUndefined;
}

/// Formats of one size whose bytes lie in the same order in memory (no "swap" in fd6_format_table.c). 8_8 and 16
/// are apart: their tiles have different shapes.
constexpr std::span<const vk::Format> SameSize(vk::Format format) {
    using enum vk::Format;
    static constexpr std::array size8{eR8Unorm, eR8Srgb, eR8Snorm, eR8Uint, eR8Sint};
    static constexpr std::array size8_8{eR8G8Unorm, eR8G8Srgb, eR8G8Snorm, eR8G8Uint, eR8G8Sint};
    static constexpr std::array size16{eR16Unorm, eR16Snorm, eR16Uint, eR16Sint, eR16Sfloat};
    static constexpr std::array size32{
        eR8G8B8A8Unorm, eR8G8B8A8Srgb, eR8G8B8A8Snorm, eR8G8B8A8Uint, eR8G8B8A8Sint, eA2B10G10R10UnormPack32,
        eA2B10G10R10UintPack32, eB10G11R11UfloatPack32, eR16G16Unorm, eR16G16Snorm, eR16G16Uint, eR16G16Sint,
        eR16G16Sfloat, eR32Uint, eR32Sint, eR32Sfloat};
    static constexpr std::array size64{
        eR16G16B16A16Unorm, eR16G16B16A16Snorm, eR16G16B16A16Uint, eR16G16B16A16Sint, eR16G16B16A16Sfloat,
        eR32G32Uint, eR32G32Sint, eR32G32Sfloat};
    static constexpr std::array size128{eR32G32B32A32Uint, eR32G32B32A32Sint, eR32G32B32A32Sfloat};
    for (const std::span<const vk::Format> formats :
         {std::span<const vk::Format>{size8}, std::span<const vk::Format>{size8_8},
          std::span<const vk::Format>{size16}, std::span<const vk::Format>{size32},
          std::span<const vk::Format>{size64}, std::span<const vk::Format>{size128}}) {
        if (std::ranges::find(formats, format) != formats.end()) {
            return formats;
        }
    }
    return {};
}

/// Both return a list that lives as long as the program: create infos keep a pointer to it.
inline const vk::ImageFormatListCreateInfo* Narrow(vk::Format base) {
    struct List {
        std::array<vk::Format, 2> formats{};
        vk::ImageFormatListCreateInfo info{};
    };
    static constexpr u32 First = u32(vk::Format::eR4G4UnormPack8), Last = u32(vk::Format::eBc7SrgbBlock);
    static std::array<List, Last + 1> lists;
    [[maybe_unused]] static const bool filled = [] {
        for (u32 i = First; i <= Last; ++i) {
            const auto format = static_cast<vk::Format>(i);
            const auto twin = Twin(format);
            lists[i].formats = {format, twin};
            lists[i].info.viewFormatCount = twin == vk::Format::eUndefined ? 1u : 2u;
            lists[i].info.pViewFormats = lists[i].formats.data();
        }
        return true;
    }();
    return Enabled() && u32(base) >= First && u32(base) <= Last ? &lists[u32(base)].info : nullptr;
}

inline const vk::ImageFormatListCreateInfo* Wider(vk::Format base, vk::Format wanted) {
    const auto formats = SameSize(base);
    if (!Enabled() || std::ranges::find(formats, wanted) == formats.end()) {
        return nullptr;
    }
    static std::array<vk::ImageFormatListCreateInfo, 6> lists; // one per size
    static u32 count = 0;                                      // the texture cache holds its lock here
    for (u32 i = 0; i < count; ++i) {
        if (lists[i].pViewFormats == formats.data()) {
            return &lists[i];
        }
    }
    auto& list = lists[count++];
    list.viewFormatCount = static_cast<u32>(formats.size());
    list.pViewFormats = formats.data();
    return &list;
}

/// `chain`: vk::ImageCreateInfo::pNext of an image of the texture cache, one of the lists above or nothing.
inline bool Allows(const void* chain, vk::Format view) {
    if (!chain) {
        return true;
    }
    const auto& list = *static_cast<const vk::ImageFormatListCreateInfo*>(chain);
    return std::find(list.pViewFormats, list.pViewFormats + list.viewFormatCount, view) !=
           list.pViewFormats + list.viewFormatCount;
}

} // namespace VideoCore::ImageFormats
