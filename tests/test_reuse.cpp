// Memory of old copies of game buffers serves new ones (gow3_reuse.h), and a range can be taken out of the list of what has memory.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <map>
#include <random>
#include "common/interval_set.h"
#include "gow3_reuse.h"
using namespace Gow3Reuse;
struct Backing : public Interval {
    int memory;
    u64 offset;
    constexpr bool CanMergeWith(const Backing& o) const noexcept { return memory == o.memory && offset + (end - start) == o.offset; }
    constexpr Backing SubRange(u64 a, u64 b) const noexcept { return {{a, b}, memory, offset + (a - start)}; }
};
int main() {
    Uses uses{40};
    assert(uses.Valid());
    const u64 at = u64{0x1009600000};
    uses.Use(at + 100, CHUNK, 10); // two chunks
    const u64 chunk = at >> CHUNK_BITS;
    assert(!uses.Idle(chunk, 10 + IDLE_SECONDS) && uses.Idle(chunk, 11 + IDLE_SECONDS) && uses.Idle(chunk + 1, 11 + IDLE_SECONDS));
    assert(!uses.Dead(chunk));
    uses.Gone(at + 1, 2 * CHUNK, 12); // the first chunk only in part
    assert(!uses.Dead(chunk) && uses.Dead(chunk + 1));
    uses.Use(at + CHUNK, 1, 13); // new memory at the same address
    assert(!uses.Dead(chunk + 1));

    Pool<int> pool{16384};
    assert(pool.Take(5).blocks == 0);
    pool.Add(1, 0, 4); pool.Add(1, 4 * 16384, 4); pool.Add(2, 0, 3); // the first two are one piece
    assert(pool.Bytes() == 11 * 16384);
    auto p = pool.Take(3); assert(p.memory == 2 && p.blocks == 3);          // the one that fits best
    p = pool.Take(2); assert(p.memory == 1 && p.offset == 0 && p.blocks == 2);
    p = pool.Take(100); assert(p.memory == 1 && p.offset == 2 * 16384 && p.blocks == 6);
    assert(pool.Bytes() == 0 && pool.Take(1).blocks == 0);

    // The whole way, at random: every block has memory of its own, and none is lost.
    std::mt19937 random{7}; IntervalList<Backing> resident; Pool<int> idle{1}; int memories = 0; u64 made = 0;
    for (int round = 0; round < 3000; ++round) {
        const u64 a = random() % 4000, b = a + 1 + random() % 200;
        if (round % 3) {
            IntervalList<Interval> gaps; resident.ForEachGap(a, b, [&](u64 s, u64 e) { gaps.Add({s, e}); });
            for (const auto& gap : gaps) for (u64 x = gap.start; x < gap.end;) {
                auto piece = idle.Take(gap.end - x);
                if (!piece.blocks) { piece = {++memories, 0, gap.end - x}; made += piece.blocks; }
                resident.Add(Backing{{x, x + piece.blocks}, piece.memory, piece.offset}); x += piece.blocks;
            }
            assert(resident.Contains(a, b));
        } else {
            resident.ForEachInRange(a, b, [&](const Backing& r) { const u64 s = std::max(a, r.start), e = std::min(b, r.end); idle.Add(r.memory, r.offset + s - r.start, e - s); });
            resident.Remove(a, b);
            assert(!resident.Overlaps(a, b));
        }
        std::map<std::pair<int, u64>, int> seen; u64 blocks = 0, last = 0;
        for (const auto& r : resident) { assert(r.start >= last && r.end > r.start); last = r.end; for (u64 i = 0; i < r.end - r.start; ++i) { const int before = seen[{r.memory, r.offset + i}]++; assert(before == 0); ++blocks; } }
        assert(blocks + idle.Bytes() == made);
    }
    assert(made < 5000); // 4200 addresses: without the second use it would be many times that
    std::puts("reuse: OK");
}
