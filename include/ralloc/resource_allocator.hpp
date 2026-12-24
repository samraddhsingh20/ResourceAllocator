#pragma once
#include <condition_variable>
#include <cstddef>
#include <limits>
#include <mutex>
#include <optional>
#include <stdexcept>

#include "ralloc/adaptive_lock.hpp"
#include "ralloc/load_index.hpp"

namespace ralloc {

// Assigns requests to the least-loaded server in a fixed pool of identical
// servers, each able to carry `capacity` units of load.
//
// All public functions are thread-safe. One mutex guards the index.
template <class LoadIndex>
class BasicResourceAllocator {
public:
    BasicResourceAllocator(std::size_t servers, Load capacity) : index_(servers), capacity_(capacity) {
        if (servers == 0 || servers > std::numeric_limits<ServerId>::max() || capacity == 0) {
            throw std::invalid_argument("ResourceAllocator: need at least one server with capacity");
        }
    }

    // Reserves `cost` units. Returns nullopt if no server has room. Checking
    // only the least-loaded server is enough: capacities are equal, so if it
    // cannot take the request, no server can.
    [[nodiscard]] std::optional<ServerId> try_acquire(Load cost) {
        const auto lock = lock_adaptive(mutex_);
        return acquire_locked(cost);
    }

    // As try_acquire, but waits for room. Returns nullopt only for a cost that
    // could never fit.
    [[nodiscard]] std::optional<ServerId> acquire(Load cost) {
        if (!valid_cost(cost)) return std::nullopt;
        std::unique_lock lock = lock_adaptive(mutex_);
        std::optional<ServerId> server = acquire_locked(cost);
        while (!server) {
            ++waiters_;
            released_.wait(lock);
            --waiters_;
            server = acquire_locked(cost);
        }
        return server;
    }

    // Returns units taken by an acquire of the same cost. Returns false, and
    // changes nothing, for an unknown server or more units than it carries.
    [[nodiscard]] bool release(ServerId server, Load cost) {
        bool wake = false;
        {
            const auto lock = lock_adaptive(mutex_);
            if (server >= index_.size() || !valid_cost(cost)) return false;
            const Load current = index_.load(server);
            if (cost > current) return false;
            index_.set_load(server, current - cost);
            wake = waiters_ > 0;
        }
        // Waiters may need different amounts, so waking only one could pick a
        // thread that still does not fit while another would have.
        if (wake) released_.notify_all();
        return true;
    }

    [[nodiscard]] Load load(ServerId server) const {
        const auto lock = lock_adaptive(mutex_);
        if (server >= index_.size()) throw std::out_of_range("ResourceAllocator: unknown server");
        return index_.load(server);
    }

    [[nodiscard]] std::size_t servers() const noexcept { return index_.size(); }
    [[nodiscard]] Load capacity() const noexcept { return capacity_; }

private:
    [[nodiscard]] bool valid_cost(Load cost) const noexcept { return cost > 0 && cost <= capacity_; }

    [[nodiscard]] std::optional<ServerId> acquire_locked(Load cost) noexcept {
        if (!valid_cost(cost)) return std::nullopt;
        const ServerId server = index_.least_loaded();
        const Load current = index_.load(server);
        // Written as a subtraction because current + cost could overflow.
        if (cost > capacity_ - current) return std::nullopt;
        index_.set_load(server, current + cost);
        return server;
    }

    mutable std::mutex mutex_;
    std::condition_variable released_;
    LoadIndex index_;
    std::size_t waiters_{0};
    const Load capacity_;
};

using ResourceAllocator = BasicResourceAllocator<HeapLoadIndex>;
using LinearResourceAllocator = BasicResourceAllocator<LinearLoadIndex>;

}  // namespace ralloc
