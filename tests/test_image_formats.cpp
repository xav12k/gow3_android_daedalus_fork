// SPDX-License-Identifier: GPL-2.0-or-later
// The format lists of the texture cache (image_formats.h) against what Turnip does with them on chips before the
// Adreno 750 (tu_image_init, fd6_ubwc_compat_mode, tu6_mutable_format_list_ubwc_compatible in Mesa).
#include "video_core/texture_cache/image_formats.h"

#include <cstdio>
#include <vector>
#include <vulkan/vulkan_format_traits.hpp>

using vk::Format;
namespace Formats = VideoCore::ImageFormats;

static int failures = 0;
#define CHECK(...)                                                                                          \
    do {                                                                                                    \
        if (!(__VA_ARGS__)) {                                                                               \
            std::printf("%s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__);                                   \
            ++failures;                                                                                     \
        }                                                                                                   \
    } while (0)

// fd6_ubwc_compat_mode() without ubwc_unorm_snorm_int_compatible; 0: not compatible with any other format.
static int Compression(Format format) {
    switch (format) {
    case Format::eR8G8Unorm: case Format::eR8G8Srgb: return 1;
    case Format::eR8G8Uint: case Format::eR8G8Sint: return 2;
    case Format::eR8G8B8A8Unorm: case Format::eR8G8B8A8Srgb: return 3;
    case Format::eR8G8B8A8Uint: case Format::eR8G8B8A8Sint: return 4;
    case Format::eR16G16Unorm: return 5;
    case Format::eR16G16Uint: case Format::eR16G16Sint: return 6;
    case Format::eR16G16B16A16Unorm: return 7;
    case Format::eR16G16B16A16Uint: case Format::eR16G16B16A16Sint: return 8;
    case Format::eR32Uint: case Format::eR32Sint: return 9;
    case Format::eR32G32Uint: case Format::eR32G32Sint: return 10;
    case Format::eR32G32B32A32Uint: case Format::eR32G32B32A32Sint: return 11;
    case Format::eB8G8R8A8Unorm: case Format::eB8G8R8A8Srgb: return 12;
    default: return 0;
    }
}

static bool Swapped(Format format) {
    return format == Format::eB8G8R8A8Unorm || format == Format::eB8G8R8A8Srgb;
}

static bool TwoBytes(Format format) { // 8_8 has other tiles than the other formats of two bytes
    return vk::componentCount(format) == 2 && vk::blockSize(format) == 2;
}

/// 2: compressed (if the format can be), 1: tiles, 0: rows
static int Layout(const vk::ImageFormatListCreateInfo* list) {
    if (!list) {
        return 0;
    }
    const std::vector<Format> formats(list->pViewFormats, list->pViewFormats + list->viewFormatCount);
    bool same = formats.size() == 1 || Compression(formats[0]) != 0;
    bool swapped = false, two_bytes = false, others = false;
    for (const auto format : formats) {
        same &= formats.size() == 1 || Compression(format) == Compression(formats[0]);
        swapped |= Swapped(format);
        (TwoBytes(format) ? two_bytes : others) = true;
    }
    return same ? 2 : swapped || (two_bytes && others) ? 0 : 1;
}

int main() {
    // What liverpool_to_vk.cpp makes of the formats of the console, without the depth formats.
    const std::vector<Format> used{
        Format::eR8Unorm, Format::eR8Snorm, Format::eR8Uint, Format::eR8Sint, Format::eR8Srgb,
        Format::eR16Unorm, Format::eR16Snorm, Format::eR16Uint, Format::eR16Sint, Format::eR16Sfloat,
        Format::eR8G8Unorm, Format::eR8G8Snorm, Format::eR8G8Uint, Format::eR8G8Sint, Format::eR8G8Srgb,
        Format::eR32Uint, Format::eR32Sint, Format::eR32Sfloat,
        Format::eR16G16Unorm, Format::eR16G16Snorm, Format::eR16G16Uint, Format::eR16G16Sint, Format::eR16G16Sfloat,
        Format::eB10G11R11UfloatPack32, Format::eA2B10G10R10UnormPack32, Format::eA2B10G10R10SnormPack32,
        Format::eA2B10G10R10UintPack32, Format::eA2B10G10R10SintPack32,
        Format::eR8G8B8A8Unorm, Format::eR8G8B8A8Snorm, Format::eR8G8B8A8Uint, Format::eR8G8B8A8Sint, Format::eR8G8B8A8Srgb,
        Format::eR32G32Uint, Format::eR32G32Sint, Format::eR32G32Sfloat,
        Format::eR16G16B16A16Unorm, Format::eR16G16B16A16Snorm, Format::eR16G16B16A16Uint, Format::eR16G16B16A16Sint, Format::eR16G16B16A16Sfloat,
        Format::eR32G32B32A32Uint, Format::eR32G32B32A32Sint, Format::eR32G32B32A32Sfloat,
        Format::eR5G6B5UnormPack16, Format::eA1R5G5B5UnormPack16, Format::eR5G5B5A1UnormPack16, Format::eB4G4R4A4UnormPack16,
        Format::eE5B9G9R9UfloatPack32,
        Format::eBc1RgbaUnormBlock, Format::eBc1RgbaSrgbBlock, Format::eBc2UnormBlock, Format::eBc2SrgbBlock,
        Format::eBc3UnormBlock, Format::eBc3SrgbBlock, Format::eBc4UnormBlock, Format::eBc4SnormBlock,
        Format::eBc5UnormBlock, Format::eBc5SnormBlock, Format::eBc6HUfloatBlock, Format::eBc6HSfloatBlock,
        Format::eBc7UnormBlock, Format::eBc7SrgbBlock};
    for (const auto base : used) {
        const auto* narrow = Formats::Narrow(base);
        CHECK(narrow && narrow->sType == vk::StructureType::eImageFormatListCreateInfo && !narrow->pNext);
        if (!narrow) {
            continue;
        }
        CHECK(narrow == Formats::Narrow(base)); // create infos keep the pointer
        CHECK(narrow->pViewFormats[0] == base && Formats::Allows(narrow, base));
        CHECK(!Formats::Allows(narrow, Format::eR64Uint) && Formats::Allows(nullptr, Format::eR64Uint));
        const bool blocks = vk::isCompressed(base);
        CHECK(Layout(narrow) == (blocks && narrow->viewFormatCount == 2 ? 1 : 2));
        for (u32 i = 0; i < narrow->viewFormatCount; ++i) {
            CHECK(vk::blockSize(narrow->pViewFormats[i]) == vk::blockSize(base));
            CHECK(Formats::Allows(Formats::Narrow(narrow->pViewFormats[i]), base)); // twins know each other
        }
        // A wider list has everything the narrow one had, and is still in tiles.
        for (const auto wanted : used) {
            const auto* wider = Formats::Wider(base, wanted);
            CHECK(!wider || (Layout(wider) >= 1 && Formats::Allows(wider, wanted) && Formats::Allows(wider, base)));
            CHECK(!wider || vk::blockSize(base) == vk::blockSize(wanted));
            CHECK(!wider || wider == Formats::Wider(wanted, base));
            for (u32 i = 0; wider && i < narrow->viewFormatCount; ++i) {
                CHECK(Formats::Allows(wider, narrow->pViewFormats[i]));
            }
        }
    }
    CHECK(Formats::Allows(Formats::Narrow(Format::eR8G8B8A8Srgb), Format::eR8G8B8A8Unorm)); // storage writes
    CHECK(Formats::Wider(Format::eR32Sfloat, Format::eR32Uint));
    CHECK(Formats::Wider(Format::eR8G8B8A8Unorm, Format::eR32Uint));
    CHECK(!Formats::Wider(Format::eBc7UnormBlock, Format::eR32G32B32A32Uint));
    CHECK(!Formats::Wider(Format::eR8G8Unorm, Format::eR16Unorm));
    CHECK(!Formats::Narrow(Format::eA4R4G4B4UnormPack16)); // of an extension: no list
    CHECK(!Formats::Narrow(Format::eUndefined));
    std::printf("image formats: %s\n", failures ? "FAILED" : "OK");
    return failures != 0;
}
