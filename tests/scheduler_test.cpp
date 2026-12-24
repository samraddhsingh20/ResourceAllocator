#include <gtest/gtest.h>

#include <atomic>
#include <future>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

#include "ralloc/scheduler.hpp"

using namespace ralloc;

TEST(Scheduler, RunsEveryAcceptedTaskOnceAndFreesTheServers) {
    constexpr std::size_t submitters = 4, each = 5'000;
    std::vector<std::atomic<int>> runs(submitters * each);
    Scheduler scheduler({.workers = 4, .servers = 3, .server_capacity = 5, .queue_capacity = 256},
                        [&](const Task& t, ServerId) { ++runs[t.id]; });
    std::vector<std::thread> threads;
    for (std::size_t s = 0; s < submitters; ++s) {
        threads.emplace_back([&, s] {
            for (std::size_t i = 0; i < each; ++i) {
                const Task task{.id = s * each + i,
                                .priority = static_cast<std::uint32_t>(i % 7),
                                .cost = static_cast<std::uint32_t>(1 + i % 5)};
                while (!scheduler.submit(task)) std::this_thread::yield();
            }
        });
    }
    for (auto& t : threads) t.join();
    scheduler.shutdown();
    for (const auto& r : runs) ASSERT_EQ(r.load(), 1);
    EXPECT_EQ(scheduler.completed(), submitters * each);
    for (ServerId s = 0; s < 3; ++s) EXPECT_EQ(scheduler.allocator().load(s), 0u);
}

TEST(Scheduler, RunsUrgentTasksFirst) {
    std::promise<void> started, gate;
    std::vector<std::uint64_t> order;  // written by the only worker
    Scheduler scheduler({.workers = 1}, [&](const Task& t, ServerId) {
        if (t.id == 0) {
            started.set_value();
            gate.get_future().wait();
        } else {
            order.push_back(t.id);
        }
    });
    ASSERT_TRUE(scheduler.submit({.id = 0}));
    started.get_future().wait();  // the worker is now busy, so the rest queue up
    ASSERT_TRUE(scheduler.submit({.id = 1, .priority = 9}));
    ASSERT_TRUE(scheduler.submit({.id = 2, .priority = 1}));
    ASSERT_TRUE(scheduler.submit({.id = 3, .priority = 5}));
    ASSERT_TRUE(scheduler.submit({.id = 4, .priority = 1}));
    gate.set_value();
    scheduler.shutdown();
    EXPECT_EQ(order, (std::vector<std::uint64_t>{2, 4, 3, 1}));
}

TEST(Scheduler, SurvivesAThrowingHandlerAndReleasesItsServer) {
    Scheduler scheduler({.workers = 2, .servers = 1, .server_capacity = 1}, [](const Task& t, ServerId) {
        if (t.id % 2) throw std::runtime_error("boom");
    });
    for (std::uint64_t i = 0; i < 100; ++i) ASSERT_TRUE(scheduler.submit({.id = i}));
    scheduler.shutdown();
    EXPECT_EQ(scheduler.completed(), 50u);
    EXPECT_EQ(scheduler.failed(), 50u);
    EXPECT_EQ(scheduler.allocator().load(0), 0u);
}

TEST(Scheduler, PollingWorkersRunEverythingAndStillShutDown) {
    std::atomic<int> ran{0};
    Scheduler scheduler({.workers = 2, .idle_spins = ~std::uint64_t{0}}, [&](const Task&, ServerId) { ++ran; });
    for (int i = 0; i < 1000; ++i) ASSERT_TRUE(scheduler.submit({}));
    scheduler.shutdown();
    EXPECT_EQ(ran, 1000);
}

TEST(Scheduler, RejectsImpossibleTasksAndWorkAfterShutdown) {
    Scheduler scheduler({.server_capacity = 10}, [](const Task&, ServerId) {});
    EXPECT_FALSE(scheduler.submit({.cost = 11}));
    EXPECT_FALSE(scheduler.submit({.cost = 0}));
    scheduler.shutdown();
    EXPECT_FALSE(scheduler.submit({}));
}
