#pragma once
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

#include "ralloc/adaptive_lock.hpp"

namespace ralloc {

// Bounded, blocking, multi-producer multi-consumer priority queue.
//
// A binary min-heap guarded by one mutex. It is not lock-free.
//   try_push / try_pop : O(log n) comparisons while holding the lock
//   order              : smallest first; equal items leave in arrival order
//   memory             : all storage is reserved in the constructor, so no
//                        push or pop allocates
//
// T must be nothrow-copyable so that an operation cannot fail half way
// through and leave the heap broken. `Less` must be a strict weak ordering
// that does not throw.
template <class T, class Less = std::less<T>>
class ConcurrentMinHeap {
    static_assert(std::is_nothrow_copy_constructible_v<T> && std::is_nothrow_copy_assignable_v<T>);

public:
    explicit ConcurrentMinHeap(std::size_t capacity, Less less = {})
        : capacity_(capacity), less_(std::move(less)) {
        heap_.reserve(capacity);
    }

    ConcurrentMinHeap(const ConcurrentMinHeap&) = delete;
    ConcurrentMinHeap& operator=(const ConcurrentMinHeap&) = delete;

    // Returns false when the queue is full or closed. Refusing work is the
    // backpressure signal: the caller decides whether to retry or drop.
    [[nodiscard]] bool try_push(const T& value) {
        {
            const auto lock = lock_adaptive(mutex_);
            if (closed_ || heap_.size() == capacity_) return false;
            const Entry entry{value, next_sequence_++};
            heap_.push_back(entry);
            sift_up(heap_.size() - 1, entry);
            has_items_.store(true, std::memory_order_relaxed);
        }
        // Notify after unlocking so the woken thread does not immediately
        // block on a mutex that we still hold.
        not_empty_.notify_one();
        return true;
    }

    [[nodiscard]] std::optional<T> try_pop() {
        const auto lock = lock_adaptive(mutex_);
        if (heap_.empty()) return std::nullopt;
        return pop_locked();
    }

    // Blocks until an item arrives. Returns nullopt only when the queue is
    // closed and fully drained.
    //
    // `idle_spins` is how many times to poll before going to sleep. Polling
    // avoids the cost of being woken, at the price of a busy core.
    [[nodiscard]] std::optional<T> wait_pop(std::uint64_t idle_spins = 0) {
        for (std::uint64_t i = 0; i < idle_spins; ++i) {
            // The flag is only a hint. Several pollers may see it and rush in;
            // those that find the queue empty go back to polling.
            if (has_items_.load(std::memory_order_relaxed)) {
                const auto lock = lock_adaptive(mutex_);
                if (!heap_.empty()) return pop_locked();
                if (closed_) return std::nullopt;
            }
            cpu_relax();
        }
        std::unique_lock lock = lock_adaptive(mutex_);
        not_empty_.wait(lock, [this] { return !heap_.empty() || closed_; });
        if (heap_.empty()) return std::nullopt;
        return pop_locked();
    }

    // Refuses new items and wakes every waiter. Queued items can still be popped.
    void close() {
        {
            const auto lock = lock_adaptive(mutex_);
            closed_ = true;
            has_items_.store(true, std::memory_order_relaxed);  // stop pollers
        }
        not_empty_.notify_all();
    }

    [[nodiscard]] std::size_t size() const {
        const auto lock = lock_adaptive(mutex_);
        return heap_.size();
    }

    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

private:
    struct Entry {
        T value;
        std::uint64_t sequence;  // arrival number, breaks ties first-in first-out
    };

    [[nodiscard]] bool before(const Entry& a, const Entry& b) const noexcept {
        if (less_(a.value, b.value)) return true;
        if (less_(b.value, a.value)) return false;
        return a.sequence < b.sequence;
    }

    // Both sifts move a "hole" instead of swapping: one copy per level
    // instead of the three that std::swap makes.
    void sift_up(std::size_t hole, const Entry entry) noexcept {
        while (hole > 0) {
            const std::size_t parent = (hole - 1) / 2;
            if (!before(entry, heap_[parent])) break;
            heap_[hole] = heap_[parent];
            hole = parent;
        }
        heap_[hole] = entry;
    }

    void sift_down(std::size_t hole, const Entry entry) noexcept {
        const std::size_t n = heap_.size();
        for (std::size_t child = 2 * hole + 1; child < n; child = 2 * hole + 1) {
            if (child + 1 < n && before(heap_[child + 1], heap_[child])) ++child;
            if (!before(heap_[child], entry)) break;
            heap_[hole] = heap_[child];
            hole = child;
        }
        heap_[hole] = entry;
    }

    [[nodiscard]] T pop_locked() noexcept {
        const T result = heap_.front().value;
        const Entry last = heap_.back();
        heap_.pop_back();
        if (!heap_.empty()) {
            sift_down(0, last);
        } else if (!closed_) {
            has_items_.store(false, std::memory_order_relaxed);
        }
        return result;
    }

    mutable std::mutex mutex_;
    std::condition_variable not_empty_;
    std::vector<Entry> heap_;
    std::uint64_t next_sequence_{0};
    std::size_t capacity_;
    bool closed_{false};
    [[no_unique_address]] Less less_;
    // On its own cache lines, so that polling does not slow the lock holder.
    alignas(128) std::atomic<bool> has_items_{false};
};

}  // namespace ralloc
