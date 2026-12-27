// Copies of the game's buffers in graphics memory (buffer_cache.cpp) are made where a draw needs them and used to stay
// for good: 120 MiB in the first match of WWE 2K23, 373 MiB in the third, and none of it can be swapped out. With little
// memory the parts that no draw has asked for in a while now serve the next copies. Nothing is given back or unbound:
// the same memory gets another address, with the kind of bind the first one was made with.
// GOW3_REUSE_BUFFERS=0 turns it off; phones with much memory never do it (GOW3_LOW_MEMORY).
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace Gow3Reuse {
constexpr std::uint32_t IDLE_SECONDS = 45; ///< far longer than any picture is on its way
constexpr unsigned CHUNK_BITS = 18;        ///< use is noted for every 256 KiB of addresses
constexpr std::uint64_t CHUNK = std::uint64_t{1} << CHUNK_BITS;

/// When each part of the address space was last asked for, and last given back by the game; seconds, 0: never.
class Uses {
public:
    explicit Uses(unsigned address_bits)
        : count{std::uint64_t{1} << (address_bits - CHUNK_BITS)},
          used{static_cast<std::uint32_t*>(std::calloc(count, 4))}, gone{static_cast<std::uint32_t*>(std::calloc(count, 4))} {}
    ~Uses() {
        std::free(used);
        std::free(gone);
    }
    Uses(const Uses&) = delete;
    Uses& operator=(const Uses&) = delete;
    bool Valid() const {
        return used && gone;
    }
    void Use(std::uint64_t address, std::uint64_t size, std::uint32_t now) {
        for (std::uint64_t i = address >> CHUNK_BITS, last = (address + size - 1) >> CHUNK_BITS; i <= last && i < count; ++i) {
            used[i] = now;
        }
    }
    /// The game gave this memory back (any thread): only the parts that lie in it as a whole.
    void Gone(std::uint64_t address, std::uint64_t size, std::uint32_t now) {
        for (std::uint64_t i = (address + CHUNK - 1) >> CHUNK_BITS, end = (address + size) >> CHUNK_BITS; i < end && i < count; ++i) {
            std::atomic_ref{gone[i]}.store(now, std::memory_order_relaxed);
        }
    }
    bool Idle(std::uint64_t chunk, std::uint32_t now) const {
        return used[chunk] + IDLE_SECONDS < now;
    }
    /// Nothing was drawn from here since the game gave it back: what the graphics chip wrote there is of no use to anybody.
    bool Dead(std::uint64_t chunk) const {
        const std::uint32_t when = std::atomic_ref{gone[chunk]}.load(std::memory_order_relaxed);
        return when != 0 && when > used[chunk];
    }

private:
    std::uint64_t count;
    std::uint32_t *used, *gone;
};

/// Memory that waits for its next use, in blocks.
template <typename Memory>
class Pool {
public:
    struct Piece {
        Memory memory;
        std::uint64_t offset, blocks; ///< offset in bytes
    };
    explicit Pool(std::uint64_t block_size_) : block_size{block_size_} {}
    void Add(Memory memory, std::uint64_t offset, std::uint64_t blocks) {
        total += blocks;
        for (Piece& piece : pieces) {
            if (piece.memory == memory && piece.offset + piece.blocks * block_size == offset) {
                piece.blocks += blocks;
                return;
            }
        }
        pieces.push_back({memory, offset, blocks});
    }
    /// At most `wanted` blocks: from the smallest piece that is large enough, else the whole largest one. blocks 0: none left.
    Piece Take(std::uint64_t wanted) {
        auto best = pieces.end();
        for (auto it = pieces.begin(); it != pieces.end(); ++it) {
            if (best == pieces.end() || (best->blocks < wanted ? it->blocks > best->blocks
                                                               : it->blocks >= wanted && it->blocks < best->blocks)) {
                best = it;
            }
        }
        if (best == pieces.end() || wanted == 0) {
            return {Memory{}, 0, 0};
        }
        Piece out = *best;
        out.blocks = std::min(out.blocks, wanted);
        best->offset += out.blocks * block_size;
        best->blocks -= out.blocks;
        if (best->blocks == 0) {
            *best = pieces.back();
            pieces.pop_back();
        }
        total -= out.blocks;
        return out;
    }
    std::uint64_t Bytes() const {
        return total * block_size;
    }

private:
    std::uint64_t block_size, total = 0;
    std::vector<Piece> pieces;
};
} // namespace Gow3Reuse
