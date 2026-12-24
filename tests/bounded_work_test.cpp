// The guarantee behind "bounded work": every single operation, on every thread,
// stays within a fixed number of steps that depends only on the pool's size.
// Built with RALLOC_COUNT_STEPS=1, so it is a binary of its own.
#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <random>
#include <thread>
#include <vector>

#include "ralloc/resource_allocator.hpp"
#include "ralloc/sharded_allocator.hpp"

using namespace ralloc;
static_assert(RALLOC_COUNT_STEPS);

namespace {

// A node sifted through a heap of n is written once per level it crosses, plus
// once where it lands: at most floor(log2(n)) + 1.
std::uint64_t sift_bound(std::size_t n) { return static_cast<std::uint64_t>(std::bit_width(n)); }

template <class Operation>
Steps measure(Operation&& operation) {
    const Steps before = steps;
    operation();
    return {steps.heap_writes - before.heap_writes, steps.lock_attempts - before.lock_attempts,
            steps.lock_waits - before.lock_waits, steps.cas_retries - before.cas_retries};
}

void raise(Steps& worst, const Steps& s) {
    worst.heap_writes = std::max(worst.heap_writes, s.heap_writes);
    worst.lock_attempts = std::max(worst.lock_attempts, s.lock_attempts);
    worst.lock_waits = std::max(worst.lock_waits, s.lock_waits);
    worst.cas_retries = std::max(worst.cas_retries, s.cas_retries);
}

}  // namespace

TEST(BoundedWork, SingleHeapNeverExceedsItsDepth) {
    for (std::size_t n : {1u, 2u, 3u, 16u, 1000u, 1024u, 65'536u}) {
        HeapLoadIndex index(n);
        std::mt19937 rng(1);
        Steps worst;
        for (int i = 0; i < 200'000; ++i) {
            const auto id = static_cast<ServerId>(rng() % n);
            const Load load = rng() % 1000;
            raise(worst, measure([&] { index.set_load(id, load); }));
        }
        EXPECT_LE(worst.heap_writes, sift_bound(n)) << n;
    }
}

// Threads fight over few shards, so that the busy paths really run.
TEST(BoundedWork, EveryShardedOperationStaysWithinItsBound) {
    constexpr std::size_t threads = 4;
    for (const std::size_t shards : {2u, 8u, 64u}) {
        constexpr std::size_t servers = 1024;
        const std::size_t per_shard = servers / shards;
        ShardedResourceAllocator a(servers, 100, shards);
        std::vector<Steps> worst_acquire(threads), worst_release(threads);
        std::vector<std::thread> pool;
        for (std::size_t t = 0; t < threads; ++t) {
            pool.emplace_back([&, t] {
                std::vector<ServerId> held(2000);
                for (auto& s : held) s = a.try_acquire(1).value();
                std::mt19937 rng(static_cast<unsigned>(t));
                for (int i = 0; i < 200'000; ++i) {
                    ServerId& slot = held[rng() % held.size()];
                    raise(worst_release[t], measure([&] { ASSERT_TRUE(a.release(slot, 1)); }));
                    raise(worst_acquire[t], measure([&] { slot = a.try_acquire(1).value(); }));
                }
            });
        }
        for (auto& t : pool) t.join();
        Steps acquire, release;
        for (std::size_t t = 0; t < threads; ++t) {
            raise(acquire, worst_acquire[t]);
            raise(release, worst_release[t]);
        }
        EXPECT_EQ(release.lock_attempts, 1u);
        EXPECT_EQ(release.lock_waits, 0u);
        EXPECT_LE(release.heap_writes, sift_bound(per_shard));
        EXPECT_LE(acquire.lock_attempts, shards + 2);
        // Its own update, plus at most one repair per server in the shard.
        EXPECT_LE(acquire.heap_writes, (per_shard + 1) * sift_bound(per_shard));
        if (shards > threads) {
            // Some shard is always free, and the pool has room everywhere.
            EXPECT_EQ(acquire.lock_waits, 0u);
        }
        std::printf("%3zu shards: worst acquire %llu lock attempts, %llu heap writes, %llu waits; "
                    "worst release %llu heap writes, %llu retries\n",
                    shards, static_cast<unsigned long long>(acquire.lock_attempts),
                    static_cast<unsigned long long>(acquire.heap_writes),
                    static_cast<unsigned long long>(acquire.lock_waits),
                    static_cast<unsigned long long>(release.heap_writes),
                    static_cast<unsigned long long>(release.cas_retries));
    }
}

// Same requests in the same order: same servers and the same number of steps.
TEST(Replay, IdenticalInputGivesIdenticalPlacementAndWork) {
    const auto run = [] {
        ShardedResourceAllocator sharded(1024, 100);
        ResourceAllocator exact(1024, 100);
        std::mt19937_64 rng(5);
        std::vector<std::uint64_t> log;
        std::vector<ServerId> a(5000), b(5000);
        for (std::uint64_t id = 0; id < 50'000; ++id) {
            const std::size_t slot = id % a.size();
            const Steps cost = measure([&] {
                if (id >= a.size()) {
                    EXPECT_TRUE(sharded.release(a[slot], 1));
                    EXPECT_TRUE(exact.release(b[slot], 1));
                }
                a[slot] = sharded.try_acquire(1, rng()).value();
                b[slot] = exact.try_acquire(1).value();
            });
            log.insert(log.end(), {a[slot], b[slot], cost.heap_writes, cost.lock_attempts});
        }
        return log;
    };
    EXPECT_EQ(run(), run());
}
