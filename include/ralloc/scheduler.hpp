#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include "ralloc/affinity.hpp"
#include "ralloc/concurrent_min_heap.hpp"
#include "ralloc/resource_allocator.hpp"
#include "ralloc/task.hpp"

namespace ralloc {

// Joins the two heaps. Submitted tasks wait in a priority queue; each worker
// thread takes the most urgent one, reserves the least-loaded server, runs the
// handler, and gives the server back.
//
// Priorities are static, so a steady stream of urgent tasks can starve the
// less urgent ones.
class Scheduler {
public:
    using Handler = std::function<void(const Task&, ServerId)>;

    struct Config {
        std::size_t workers{2};
        std::size_t servers{16};
        Load server_capacity{100};
        std::size_t queue_capacity{16384};
        // How often an idle worker polls for work before it sleeps. 0 saves
        // CPU; a large value keeps the core busy and cuts the wake-up delay.
        std::uint64_t idle_spins{0};
        // Worker i stays on core first_core + i. Negative means not pinned.
        int first_core{-1};
    };

    Scheduler(const Config& config, Handler handler)
        : queue_(config.queue_capacity),
          allocator_(config.servers, config.server_capacity),
          handler_(std::move(handler)),
          idle_spins_(config.idle_spins) {
        if (config.workers == 0 || !handler_) {
            throw std::invalid_argument("Scheduler: need a worker and a handler");
        }
        workers_.reserve(config.workers);
        try {
            for (std::size_t i = 0; i < config.workers; ++i) {
                const int core = config.first_core < 0 ? -1 : config.first_core + static_cast<int>(i);
                workers_.emplace_back([this, core] {
                    const PinnedToCore pin(core);
                    run();
                });
            }
        } catch (...) {
            shutdown();  // wake the threads that did start, so they can be joined
            throw;
        }
    }

    ~Scheduler() { shutdown(); }
    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;

    // Returns false if the queue is full, the scheduler is shutting down, or
    // the task could never fit on a server.
    [[nodiscard]] bool submit(const Task& task) {
        if (task.cost == 0 || task.cost > allocator_.capacity()) return false;
        return queue_.try_push(task);
    }

    // Stops intake, finishes everything already queued, joins the workers.
    // Call it from the owning thread, never from a handler.
    void shutdown() {
        queue_.close();
        for (std::thread& worker : workers_) {
            if (worker.joinable()) worker.join();
        }
    }

    [[nodiscard]] std::uint64_t completed() const noexcept { return completed_.load(); }
    [[nodiscard]] std::uint64_t failed() const noexcept { return failed_.load(); }
    [[nodiscard]] const ResourceAllocator& allocator() const noexcept { return allocator_; }

private:
    void run() {
        while (const std::optional<Task> task = queue_.wait_pop(idle_spins_)) {
            const std::optional<ServerId> server = allocator_.acquire(task->cost);
            if (!server) {  // unreachable: submit() rejects costs that never fit
                ++failed_;
                continue;
            }
            bool ok = true;
            try {
                handler_(*task, *server);
            } catch (...) {
                ok = false;  // one bad task must not take the worker down
            }
            ok = allocator_.release(*server, task->cost) && ok;
            ++(ok ? completed_ : failed_);
        }
    }

    ConcurrentMinHeap<Task, ByPriority> queue_;
    ResourceAllocator allocator_;
    Handler handler_;
    const std::uint64_t idle_spins_;
    std::atomic<std::uint64_t> completed_{0};
    std::atomic<std::uint64_t> failed_{0};
    std::vector<std::thread> workers_;
};

}  // namespace ralloc
