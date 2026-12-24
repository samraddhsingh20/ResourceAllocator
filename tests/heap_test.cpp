#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <queue>
#include <random>
#include <thread>
#include <vector>

#include "ralloc/concurrent_min_heap.hpp"
#include "ralloc/task.hpp"

using namespace ralloc;

TEST(ConcurrentMinHeap, PopsInSortedOrder) {
    ConcurrentMinHeap<int> heap(8);
    for (int v : {5, 1, 4, 1, 3}) ASSERT_TRUE(heap.try_push(v));
    for (int v : {1, 1, 3, 4, 5}) EXPECT_EQ(heap.try_pop(), v);
    EXPECT_EQ(heap.try_pop(), std::nullopt);
}

TEST(ConcurrentMinHeap, EqualPrioritiesLeaveInArrivalOrder) {
    ConcurrentMinHeap<Task, ByPriority> heap(100);
    for (std::uint64_t id = 0; id < 100; ++id) {
        ASSERT_TRUE(heap.try_push(Task{.id = 99 - id, .priority = static_cast<std::uint32_t>(id % 3)}));
    }
    std::uint32_t last_priority = 0;
    std::uint64_t last_id = 1000;
    while (auto t = heap.try_pop()) {
        if (t->priority != last_priority) last_id = 1000;
        EXPECT_GE(t->priority, last_priority);
        EXPECT_LT(t->id, last_id);
        last_priority = t->priority;
        last_id = t->id;
    }
}

TEST(ConcurrentMinHeap, RefusesWhenFullOrClosedAndDrainsAfterClose) {
    ConcurrentMinHeap<int> heap(2);
    EXPECT_TRUE(heap.try_push(2));
    EXPECT_TRUE(heap.try_push(1));
    EXPECT_FALSE(heap.try_push(0));
    EXPECT_EQ(heap.try_pop(), 1);
    heap.close();
    EXPECT_FALSE(heap.try_push(0));
    EXPECT_EQ(heap.wait_pop(), 2);
    EXPECT_EQ(heap.wait_pop(), std::nullopt);
}

TEST(ConcurrentMinHeap, MatchesStdPriorityQueueOnRandomOperations) {
    std::mt19937 rng(42);
    ConcurrentMinHeap<int> heap(500);
    std::priority_queue<int, std::vector<int>, std::greater<>> model;
    for (int i = 0; i < 200'000; ++i) {
        if (rng() % 2) {
            const int v = static_cast<int>(rng() % 1000);
            const bool pushed = heap.try_push(v);
            ASSERT_EQ(pushed, model.size() < 500);
            if (pushed) model.push(v);
        } else {
            const auto got = heap.try_pop();
            ASSERT_EQ(got.has_value(), !model.empty());
            if (got) {
                ASSERT_EQ(*got, model.top());
                model.pop();
            }
        }
    }
}

namespace {
struct CountingLess {
    std::size_t* count;
    bool operator()(int a, int b) const noexcept {
        ++*count;
        return a < b;
    }
};
}  // namespace

// The O(log n) claim, checked as a hard bound on work, not as a timing.
TEST(ConcurrentMinHeap, ComparisonsPerOperationAreLogarithmic) {
    constexpr int n = 1 << 16;
    std::size_t count = 0;
    ConcurrentMinHeap<int, CountingLess> heap(n, CountingLess{&count});
    std::size_t worst_push = 0, worst_pop = 0;
    for (int i = n; i > 0; --i) {  // descending: every push climbs to the root
        count = 0;
        ASSERT_TRUE(heap.try_push(i));
        worst_push = std::max(worst_push, count);
    }
    while (true) {
        count = 0;
        if (!heap.try_pop()) break;
        worst_pop = std::max(worst_pop, count);
    }
    // At most 2 user comparisons per ordering test; 1 test per level going up,
    // 2 per level going down; 16 levels.
    EXPECT_LE(worst_push, 2u * 16);
    EXPECT_LE(worst_pop, 4u * 16);
    EXPECT_GE(worst_push, 16u);
}

TEST(ConcurrentMinHeap, ManyProducersAndConsumersLoseAndDuplicateNothing) {
    constexpr int producers = 4, consumers = 4, each = 20'000;
    ConcurrentMinHeap<int> heap(1024);
    std::vector<std::atomic<int>> seen(producers * each);
    std::vector<std::thread> producing, consuming;
    for (int c = 0; c < consumers; ++c) {
        consuming.emplace_back([&] {
            while (auto v = heap.wait_pop()) ++seen[static_cast<std::size_t>(*v)];
        });
    }
    for (int p = 0; p < producers; ++p) {
        producing.emplace_back([&, p] {
            for (int i = 0; i < each; ++i) {
                while (!heap.try_push(p * each + i)) std::this_thread::yield();
            }
        });
    }
    for (auto& t : producing) t.join();
    heap.close();
    for (auto& t : consuming) t.join();
    for (const auto& s : seen) ASSERT_EQ(s.load(), 1);
}

TEST(ConcurrentMinHeap, CloseWakesBlockedConsumers) {
    ConcurrentMinHeap<int> heap(4);
    std::vector<std::thread> threads;
    for (int i = 0; i < 3; ++i) {
        threads.emplace_back([&] { EXPECT_EQ(heap.wait_pop(), std::nullopt); });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    heap.close();
    for (auto& t : threads) t.join();
}
