#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <limits>
#include <random>
#include <set>
#include <thread>
#include <utility>
#include <vector>

#include "ralloc/affinity.hpp"
#include "ralloc/resource_allocator.hpp"
#include "ralloc/sharded_allocator.hpp"

using namespace ralloc;

TEST(LoadIndex, HeapMatchesLinearScanOnRandomUpdates) {
    for (std::size_t n : {1u, 2u, 3u, 7u, 64u, 1000u}) {
        std::mt19937 rng(static_cast<unsigned>(n));
        HeapLoadIndex heap(n);
        LinearLoadIndex linear(n);
        for (int i = 0; i < 20'000; ++i) {
            const auto id = static_cast<ServerId>(rng() % n);
            const Load load = rng() % 50;  // small range, so ties are common
            heap.set_load(id, load);
            linear.set_load(id, load);
            ASSERT_EQ(heap.least_loaded(), linear.least_loaded());
            ASSERT_EQ(heap.load(id), load);
            if (i % 100 == 0) {
                ASSERT_TRUE(heap.valid());
            }
        }
        EXPECT_TRUE(heap.valid());
    }
}

template <class A>
class AllocatorTest : public ::testing::Test {};
using Allocators = ::testing::Types<ResourceAllocator, LinearResourceAllocator, ShardedResourceAllocator>;
TYPED_TEST_SUITE(AllocatorTest, Allocators);

template <class A>
class ExactAllocatorTest : public ::testing::Test {};
using ExactAllocators = ::testing::Types<ResourceAllocator, LinearResourceAllocator>;
TYPED_TEST_SUITE(ExactAllocatorTest, ExactAllocators);

TYPED_TEST(ExactAllocatorTest, SpreadsLoadThenRefusesWhenFull) {
    TypeParam a(3, 2);
    for (ServerId expected : {0u, 1u, 2u, 0u, 1u, 2u}) EXPECT_EQ(a.try_acquire(1), expected);
    EXPECT_EQ(a.try_acquire(1), std::nullopt);
    EXPECT_TRUE(a.release(1, 1));
    EXPECT_EQ(a.try_acquire(1), 1u);
}

TYPED_TEST(AllocatorTest, RejectsBadArguments) {
    EXPECT_THROW(TypeParam(0, 1), std::invalid_argument);
    EXPECT_THROW(TypeParam(1, 0), std::invalid_argument);
    TypeParam a(2, 10);
    EXPECT_EQ(a.try_acquire(0), std::nullopt);
    EXPECT_EQ(a.try_acquire(11), std::nullopt);
    EXPECT_EQ(a.acquire(11), std::nullopt);  // must return, not wait forever
    EXPECT_FALSE(a.release(0, 1));           // nothing held
    EXPECT_FALSE(a.release(99, 1));          // no such server
    EXPECT_THROW((void)a.load(99), std::out_of_range);
}

TYPED_TEST(AllocatorTest, HugeCostsDoNotOverflow) {
    constexpr Load max = std::numeric_limits<Load>::max();
    TypeParam a(1, max);
    EXPECT_EQ(a.try_acquire(max - 1), 0u);
    EXPECT_EQ(a.try_acquire(2), std::nullopt);
    EXPECT_EQ(a.try_acquire(1), 0u);
}

TYPED_TEST(AllocatorTest, BlockedAcquireWakesOnRelease) {
    TypeParam a(1, 1);
    ASSERT_EQ(a.try_acquire(1), 0u);
    std::atomic<bool> got{false};
    std::thread waiter([&] {
        EXPECT_EQ(a.acquire(1), 0u);
        got = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_FALSE(got);
    EXPECT_TRUE(a.release(0, 1));
    waiter.join();
    EXPECT_TRUE(got);
}

// Independent per-server counters confirm that capacity is never exceeded
// while threads race, and that every unit is returned at the end.
TYPED_TEST(AllocatorTest, NeverOversubscribesUnderContention) {
    constexpr std::size_t servers = 8;
    constexpr Load capacity = 10;
    TypeParam a(servers, capacity);
    std::vector<std::atomic<Load>> shadow(servers);
    std::atomic<bool> oversubscribed{false};
    std::vector<std::thread> threads;
    for (unsigned t = 0; t < 8; ++t) {
        threads.emplace_back([&, t] {
            std::mt19937 rng(t);
            std::vector<std::pair<ServerId, Load>> held;
            for (int i = 0; i < 10'000; ++i) {
                const Load cost = 1 + rng() % 4;
                if (const auto s = a.try_acquire(cost)) {
                    if (shadow[*s].fetch_add(cost) + cost > capacity) oversubscribed = true;
                    held.emplace_back(*s, cost);
                }
                if (held.size() > 5 || (!held.empty() && rng() % 2)) {
                    const auto [s, c] = held.back();
                    held.pop_back();
                    shadow[s].fetch_sub(c);
                    EXPECT_TRUE(a.release(s, c));
                }
            }
            for (const auto& [s, c] : held) {
                shadow[s].fetch_sub(c);
                EXPECT_TRUE(a.release(s, c));
            }
        });
    }
    for (auto& t : threads) t.join();
    EXPECT_FALSE(oversubscribed);
    for (ServerId s = 0; s < servers; ++s) EXPECT_EQ(a.load(s), 0u);
}

// Random placement must still find the last free unit anywhere in the pool.
TEST(ShardedAllocator, UsesEveryUnitBeforeRefusing) {
    for (std::size_t shards : {1u, 3u, 8u, 100u}) {
        ShardedResourceAllocator a(10, 7, shards);
        EXPECT_EQ(a.shards(), std::min<std::size_t>(shards, 10));
        std::vector<Load> given(10);
        for (int i = 0; i < 70; ++i) {
            const auto s = a.try_acquire(1);
            ASSERT_TRUE(s.has_value());
            ++given[*s];
        }
        EXPECT_EQ(a.try_acquire(1), std::nullopt);
        for (ServerId s = 0; s < 10; ++s) {
            EXPECT_EQ(given[s], 7u);
            EXPECT_EQ(a.load(s), 7u);
        }
        EXPECT_TRUE(a.release(9, 1));
        EXPECT_EQ(a.try_acquire(1), 9u);
    }
}

// In an empty pool every shard ties, so a thread stays in the slice of the core
// it runs on, and a thread on another core uses other shards.
TEST(ShardedAllocator, CoresPreferTheirOwnShardsOnATie) {
    if (std::thread::hardware_concurrency() < 2) GTEST_SKIP() << "one core means one slice";
    ShardedResourceAllocator a(1024, 100);  // 64 shards of 16 servers
    std::size_t cores[2];
    std::set<std::size_t> used[2];
    for (int t = 0; t < 2; ++t) {
        std::thread([&, t] {
            const PinnedToCore pin(t);
            cores[t] = current_core();
            // A shard stays tied until all 16 of its servers carry a unit.
            for (int i = 0; i < 16; ++i) used[t].insert(*a.try_acquire(1) % 64);
        }).join();
    }
    if (cores[0] == cores[1]) GTEST_SKIP() << "not allowed to use cores 0 and 1";
    for (const std::size_t s : used[0]) EXPECT_FALSE(used[1].contains(s)) << "both cores used shard " << s;
}

// The preference must not pile load onto one group: a single thread still
// spreads 10 units per server over the whole pool, give or take a few.
TEST(ShardedAllocator, PreferenceStillSpreadsTheLoad) {
    ShardedResourceAllocator a(1024, 100);
    for (int i = 0; i < 10'240; ++i) ASSERT_TRUE(a.try_acquire(1).has_value());
    for (ServerId s = 0; s < 1024; ++s) {
        EXPECT_GE(a.load(s), 6u);
        EXPECT_LE(a.load(s), 14u);
    }
}

// With fewer units than threads, most acquires must sleep. A lost wake-up
// would hang this test.
TYPED_TEST(AllocatorTest, BlockingAcquireNeverMissesARelease) {
    TypeParam a(2, 1);
    std::vector<std::thread> threads;
    for (int t = 0; t < 6; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 5'000; ++i) {
                const auto s = a.acquire(1);
                ASSERT_TRUE(s.has_value());
                ASSERT_TRUE(a.release(*s, 1));
            }
        });
    }
    for (auto& t : threads) t.join();
    EXPECT_EQ(a.load(0) + a.load(1), 0u);
}
