#pragma once
#include <algorithm>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>

#include "ralloc/adaptive_lock.hpp"
#include "ralloc/load_index.hpp"
#include "ralloc/steps.hpp"

namespace ralloc {

// ResourceAllocator split into independent shards. Each shard is a min-heap
// over its own servers, guarded by its own mutex. Server `id` lives in shard
// `id % shards`.
//
//   acquire  look at two shards, take the one whose least-loaded server is less
//            loaded ("power of two choices"), then O(log(n/shards)). One of the
//            two comes from the calling thread's own slice of the shards, whose
//            cache lines are often still in this core's cache
//   release  O(log(n/shards)) in the server's own shard
//
// No operation waits for another thread while the pool has room:
//   - release never blocks. The load of each server is an atomic counter, and
//     that is what release changes. If the shard is busy, it leaves a note that
//     the heap is out of date, and the next thread to lock the shard fixes it.
//   - acquire uses try_lock and moves on to another shard when one is busy. It
//     blocks only if every shard it tried was busy or full, because it must not
//     refuse a request without a definite answer.
//
// What is kept: capacity is never exceeded, no unit is lost, and a request is
// refused only after every shard was checked under its lock and had no room.
// What is given up: the chosen server is the least loaded of its shard, not
// necessarily of the whole pool. ResourceAllocator gives the exact answer.
template <class LoadIndex>
class BasicShardedResourceAllocator {
public:
    BasicShardedResourceAllocator(std::size_t servers, Load capacity, std::size_t shards = 64)
        : servers_(servers), capacity_(capacity), shard_count_(std::min(shards, servers)),
          slice_(std::max<std::size_t>(1, shard_count_ / std::max(1u, std::thread::hardware_concurrency()))) {
        if (servers == 0 || servers > std::numeric_limits<ServerId>::max() || capacity == 0 || shards == 0) {
            throw std::invalid_argument("ShardedResourceAllocator: need servers, capacity and shards");
        }
        shards_ = std::make_unique<std::unique_ptr<Shard>[]>(shard_count_);
        for (std::size_t s = 0; s < shard_count_; ++s) {
            shards_[s] = std::make_unique<Shard>((servers - s + shard_count_ - 1) / shard_count_);
        }
    }

    // Reserves `cost` units, or returns nullopt if no shard had room when it
    // was checked. One candidate shard is a random one of the calling thread's
    // own slice, the other a random one of all. On a tie the own slice wins; a
    // less loaded shard elsewhere always beats it, so the load still spreads.
    [[nodiscard]] std::optional<ServerId> try_acquire(Load cost) {
        if (!valid_cost(cost)) return std::nullopt;
        const std::uint64_t random = mix(next_random());
        const std::size_t own = (thread_number() * slice_ + pick(random, slice_)) % shard_count_;
        return try_acquire_from(own, pick(random >> 32, shard_count_), cost);
    }

    // The same, with both candidates derived from `key`, for example a request
    // id. Replaying the same calls in the same order then gives the same
    // servers, whichever threads make them.
    [[nodiscard]] std::optional<ServerId> try_acquire(Load cost, std::uint64_t key) {
        if (!valid_cost(cost)) return std::nullopt;
        const std::uint64_t random = mix(key);
        return try_acquire_from(pick(random, shard_count_), pick(random >> 32, shard_count_), cost);
    }

    // As try_acquire, but waits for room. Returns nullopt only for a cost that
    // could never fit.
    [[nodiscard]] std::optional<ServerId> acquire(Load cost) {
        if (!valid_cost(cost)) return std::nullopt;
        if (const auto server = try_acquire(cost)) return server;
        std::unique_lock lock(wait_mutex_);
        // Register first, then look again; release frees first, then looks for
        // waiters. All four steps are sequentially consistent or ordered by the shard's mutex,
        // so at least one side sees the other and no wake-up is lost.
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
        const std::size_t local = server / shard_count_;

        // From here on the units are free. The loop repeats only if another
        // thread changed this same server in between.
        std::atomic<Load>& held = shard.held[local];
        Load current = held.load(std::memory_order_relaxed);
        do {
            if (cost > current) return false;
        } while (!held.compare_exchange_strong(current, current - cost) && (count(&Steps::cas_retries), true));

        count(&Steps::lock_attempts);
        if (const std::unique_lock lock(shard.mutex, std::try_to_lock); lock) {
            shard.refresh(local);
            shard.publish();
        } else {
            shard.stale[local / 64].fetch_or(std::uint64_t{1} << (local % 64));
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
        return shards_[server % shard_count_]->held[server / shard_count_].load();
    }

    [[nodiscard]] std::size_t servers() const noexcept { return servers_; }
    [[nodiscard]] Load capacity() const noexcept { return capacity_; }
    [[nodiscard]] std::size_t shards() const noexcept { return shard_count_; }

private:
    // Two 64-byte lines: neighbouring lines are fetched in pairs on Intel, and
    // Apple cores use 128-byte lines.
    static constexpr std::size_t kLine = 128;

    struct Shard {
        explicit Shard(std::size_t n)
            : index(n),
              held(std::make_unique<std::atomic<Load>[]>(n)),
              stale_words((n + 63) / 64),
              stale(std::make_unique<std::atomic<std::uint64_t>[]>(stale_words)) {}

        // The functions below need the mutex.
        void refresh(std::size_t local) noexcept { index.set_load(static_cast<ServerId>(local), held[local].load()); }

        // Applies releases that found the shard busy.
        void catch_up() noexcept {
            for (std::size_t w = 0; w < stale_words; ++w) {
                if (stale[w].load() == 0) continue;
                for (std::uint64_t bits = stale[w].exchange(0); bits != 0; bits &= bits - 1) {
                    refresh(w * 64 + static_cast<std::size_t>(std::countr_zero(bits)));
                }
            }
        }

        void publish() noexcept {
            const Load least = index.load(index.least_loaded());
            if (least != least_load.load(std::memory_order_relaxed)) {
                least_load.store(least, std::memory_order_relaxed);
            }
        }

        alignas(kLine) mutable std::mutex mutex;
        // The heap orders servers by the load it last saw. That is never below
        // the true load, because loads only rise under the mutex.
        LoadIndex index;
        std::unique_ptr<std::atomic<Load>[]> held;  // the true load of each server
        std::size_t stale_words;
        std::unique_ptr<std::atomic<std::uint64_t>[]> stale;  // one bit per server
        // Read by other threads without the lock, so it may be out of date. It
        // only steers the choice of shard; every decision is made under the
        // lock. It has its own line so that readers do not slow the lock down.
        alignas(kLine) std::atomic<Load> least_load{0};
    };

    [[nodiscard]] bool valid_cost(Load cost) const noexcept { return cost > 0 && cost <= capacity_; }

    [[nodiscard]] Load hint(std::size_t s) const noexcept {
        return shards_[s]->least_load.load(std::memory_order_relaxed);
    }

    // Maps the low 32 bits of `random` to [0, n) without a division.
    [[nodiscard]] static std::size_t pick(std::uint64_t random, std::size_t n) noexcept {
        return static_cast<std::size_t>(((random & 0xFFFFFFFF) * n) >> 32);
    }

    // Tries the less loaded of two shards, then the other, then all the rest.
    [[nodiscard]] std::optional<ServerId> try_acquire_from(std::size_t first, std::size_t second, Load cost) {
        if (hint(second) < hint(first)) std::swap(first, second);

        // At most shards + 2 attempts, none of which can block.
        bool busy = false;
        std::optional<ServerId> server;
        const auto attempt = [&](std::size_t s) {
            count(&Steps::lock_attempts);
            const std::unique_lock lock(shards_[s]->mutex, std::try_to_lock);
            if (lock) {
                server = acquire_locked(s, cost);
            } else {
                busy = true;
            }
            return server.has_value();
        };
        if (attempt(first) || attempt(second)) return server;
        for (std::size_t i = 1; i <= shard_count_; ++i) {
            if (attempt((first + i) % shard_count_)) return server;
        }
        if (!busy) return std::nullopt;

        // Some shard was busy every time we came by, and the others are full.
        for (std::size_t s = 0; s < shard_count_; ++s) {
            count(&Steps::lock_waits);
            const auto lock = lock_adaptive(shards_[s]->mutex);
            if ((server = acquire_locked(s, cost))) return server;
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<ServerId> acquire_locked(std::size_t s, Load cost) noexcept {
        Shard& shard = *shards_[s];
        shard.catch_up();
        const ServerId local = shard.index.least_loaded();
        if (cost > capacity_ - shard.index.load(local)) {
            shard.publish();
            return std::nullopt;
        }
        const Load before = shard.held[local].fetch_add(cost);
        shard.index.set_load(local, before + cost);
        shard.publish();
        return static_cast<ServerId>(local * shard_count_ + s);
    }

    // The SplitMix64 output function: turns a counter into random-looking bits.
    [[nodiscard]] static std::uint64_t mix(std::uint64_t z) noexcept {
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }

    // 0 for the first thread that asks, 1 for the next, and so on.
    [[nodiscard]] static std::uint64_t thread_number() noexcept {
        static std::atomic<std::uint64_t> threads{0};
        thread_local const std::uint64_t number = threads.fetch_add(1);
        return number;
    }

    // An independent counter per thread; `mix` does the rest.
    [[nodiscard]] static std::uint64_t next_random() noexcept {
        thread_local std::uint64_t state = (thread_number() + 1) * 0xD1342543DE82EF95ull;
        return state += 0x9E3779B97F4A7C15ull;
    }

    const std::size_t servers_;
    const Load capacity_;
    const std::size_t shard_count_;
    // Shards per core. Thread number t prefers the slice that starts at shard
    // t * slice_, so as many threads as cores share no slice.
    const std::size_t slice_;
    std::unique_ptr<std::unique_ptr<Shard>[]> shards_;
    alignas(kLine) std::atomic<std::size_t> waiters_{0};
    std::mutex wait_mutex_;
    std::condition_variable released_;
};

using ShardedResourceAllocator = BasicShardedResourceAllocator<HeapLoadIndex>;
using ShardedLinearAllocator = BasicShardedResourceAllocator<LinearLoadIndex>;

}  // namespace ralloc
