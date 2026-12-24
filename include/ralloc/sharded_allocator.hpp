#pragma once
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>

#include "ralloc/adaptive_lock.hpp"
#include "ralloc/load_index.hpp"

namespace ralloc {

// ResourceAllocator split into independent shards so that threads rarely meet
// on the same lock. Each shard is a min-heap over its own servers, guarded by
// its own mutex. Server `id` lives in shard `id % shards`.
//
//   acquire  look at two random shards, take the one whose least-loaded server
//            is less loaded ("power of two choices"), then O(log(n/shards))
//   release  go straight to the server's shard, O(log(n/shards))
//
// What is kept: capacity is never exceeded, no unit is lost, and a request is
// refused only after every shard was checked under its lock and had no room.
// What is given up: the chosen server is the least loaded of its shard, not
// necessarily of the whole pool. ResourceAllocator gives the exact answer.
template <class LoadIndex>
class BasicShardedResourceAllocator {
public:
    BasicShardedResourceAllocator(std::size_t servers, Load capacity, std::size_t shards = 64)
        : servers_(servers), capacity_(capacity), shard_count_(std::min(shards, servers)) {
        if (servers == 0 || servers > std::numeric_limits<ServerId>::max() || capacity == 0 || shards == 0) {
            throw std::invalid_argument("ShardedResourceAllocator: need servers, capacity and shards");
        }
        shards_ = std::make_unique<std::unique_ptr<Shard>[]>(shard_count_);
        for (std::size_t s = 0; s < shard_count_; ++s) {
            shards_[s] = std::make_unique<Shard>((servers - s + shard_count_ - 1) / shard_count_);
        }
    }

    // Reserves `cost` units, or returns nullopt if no shard had room when it
    // was checked.
    [[nodiscard]] std::optional<ServerId> try_acquire(Load cost) {
        if (!valid_cost(cost)) return std::nullopt;
        const std::uint64_t random = next_random();
        std::size_t first = pick(static_cast<std::uint32_t>(random));
        std::size_t second = pick(static_cast<std::uint32_t>(random >> 32));
        if (hint(second) < hint(first)) std::swap(first, second);

        // Prefer the better shard, but if someone is using it, the other one
        // now is worth more than the better one later.
        for (const std::size_t s : {first, second}) {
            std::unique_lock lock(shards_[s]->mutex, std::try_to_lock);
            if (lock) {
                if (const auto server = acquire_locked(s, cost)) return server;
            }
        }
        // Both were busy or full. Check every shard, waiting for its lock.
        for (std::size_t i = 0; i < shard_count_; ++i) {
            const std::size_t s = (first + i) % shard_count_;
            const auto lock = lock_adaptive(shards_[s]->mutex);
            if (const auto server = acquire_locked(s, cost)) return server;
        }
        return std::nullopt;
    }

    // As try_acquire, but waits for room. Returns nullopt only for a cost that
    // could never fit.
    [[nodiscard]] std::optional<ServerId> acquire(Load cost) {
        if (!valid_cost(cost)) return std::nullopt;
        if (const auto server = try_acquire(cost)) return server;
        std::unique_lock lock(wait_mutex_);
        // Register first, then look again. A release that this second look
        // misses must take that shard's lock after us, so it is certain to see
        // the raised count and will notify.
        waiters_.fetch_add(1);
        std::optional<ServerId> server;
        while (!(server = try_acquire(cost))) released_.wait(lock);
        waiters_.fetch_sub(1);
        return server;
    }

    // Returns units taken by an acquire of the same cost. Returns false, and
    // changes nothing, for an unknown server or more units than it carries.
    [[nodiscard]] bool release(ServerId server, Load cost) {
        if (server >= servers_ || !valid_cost(cost)) return false;
        Shard& shard = *shards_[server % shard_count_];
        const auto local = static_cast<ServerId>(server / shard_count_);
        {
            const auto lock = lock_adaptive(shard.mutex);
            const Load current = shard.index.load(local);
            if (cost > current) return false;
            shard.set_load(local, current - cost);
        }
        if (waiters_.load() > 0) {
            // Taking the mutex ensures that a registered waiter is really
            // asleep, not between its last look and its wait.
            { const std::lock_guard lock(wait_mutex_); }
            released_.notify_all();
        }
        return true;
    }

    [[nodiscard]] Load load(ServerId server) const {
        if (server >= servers_) throw std::out_of_range("ShardedResourceAllocator: unknown server");
        const Shard& shard = *shards_[server % shard_count_];
        const auto lock = lock_adaptive(shard.mutex);
        return shard.index.load(static_cast<ServerId>(server / shard_count_));
    }

    [[nodiscard]] std::size_t servers() const noexcept { return servers_; }
    [[nodiscard]] Load capacity() const noexcept { return capacity_; }
    [[nodiscard]] std::size_t shards() const noexcept { return shard_count_; }

private:
    // Two 64-byte lines: neighbouring lines are fetched in pairs on Intel, and
    // Apple cores use 128-byte lines.
    static constexpr std::size_t kLine = 128;

    struct Shard {
        explicit Shard(std::size_t n) : index(n) {}

        void set_load(ServerId local, Load load) noexcept {
            index.set_load(local, load);
            const Load least = index.load(index.least_loaded());
            if (least != least_load.load(std::memory_order_relaxed)) {
                least_load.store(least, std::memory_order_relaxed);
            }
        }

        alignas(kLine) mutable std::mutex mutex;
        LoadIndex index;
        // Read by other threads without the lock, so it may be out of date. It
        // only steers the choice of shard; every decision is made under the
        // lock. It has its own line so that readers do not slow the lock down.
        alignas(kLine) std::atomic<Load> least_load{0};
    };

    [[nodiscard]] bool valid_cost(Load cost) const noexcept { return cost > 0 && cost <= capacity_; }

    [[nodiscard]] Load hint(std::size_t s) const noexcept {
        return shards_[s]->least_load.load(std::memory_order_relaxed);
    }

    // Maps 32 random bits to [0, shards) without a division.
    [[nodiscard]] std::size_t pick(std::uint32_t bits) const noexcept {
        return static_cast<std::size_t>((std::uint64_t{bits} * shard_count_) >> 32);
    }

    [[nodiscard]] std::optional<ServerId> acquire_locked(std::size_t s, Load cost) noexcept {
        Shard& shard = *shards_[s];
        const ServerId local = shard.index.least_loaded();
        const Load current = shard.index.load(local);
        if (cost > capacity_ - current) return std::nullopt;
        shard.set_load(local, current + cost);
        return static_cast<ServerId>(local * shard_count_ + s);
    }

    // SplitMix64, one independent stream per thread.
    [[nodiscard]] static std::uint64_t next_random() noexcept {
        static std::atomic<std::uint64_t> threads{0};
        thread_local std::uint64_t state = (threads.fetch_add(1) + 1) * 0xD1342543DE82EF95ull;
        std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }

    const std::size_t servers_;
    const Load capacity_;
    const std::size_t shard_count_;
    std::unique_ptr<std::unique_ptr<Shard>[]> shards_;
    alignas(kLine) std::atomic<std::size_t> waiters_{0};
    std::mutex wait_mutex_;
    std::condition_variable released_;
};

using ShardedResourceAllocator = BasicShardedResourceAllocator<HeapLoadIndex>;
using ShardedLinearAllocator = BasicShardedResourceAllocator<LinearLoadIndex>;

}  // namespace ralloc
