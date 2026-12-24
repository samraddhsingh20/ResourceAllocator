#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include "ralloc/steps.hpp"

namespace ralloc {

using ServerId = std::uint32_t;
using Load = std::uint64_t;

// A "load index" answers one question: which server has the least load?
// Both classes below share one interface and the same tie rule (lowest id
// wins), so they are interchangeable and can be compared directly.
// Neither is thread-safe; ResourceAllocator supplies the lock.

// Indexed binary min-heap.
//   least_loaded O(1), load O(1), set_load O(log n)
//
// An ordinary heap cannot change the key of an item in the middle, because it
// does not know where that item is. `position_` stores the heap slot of every
// server, which makes finding it O(1) and moving it O(log n).
class HeapLoadIndex {
public:
    explicit HeapLoadIndex(std::size_t servers) : heap_(servers), position_(servers) {
        // All loads are zero and ids ascend, so this is already a valid heap.
        for (std::size_t i = 0; i < servers; ++i) {
            heap_[i] = Node{0, static_cast<ServerId>(i)};
            position_[i] = static_cast<std::uint32_t>(i);
        }
    }

    [[nodiscard]] std::size_t size() const noexcept { return heap_.size(); }
    [[nodiscard]] ServerId least_loaded() const noexcept { return heap_.front().id; }
    [[nodiscard]] Load load(ServerId id) const noexcept { return heap_[position_[id]].load; }

    void set_load(ServerId id, Load load) noexcept {
        const std::size_t slot = position_[id];
        const Load old = heap_[slot].load;
        const Node node{load, id};
        if (load < old) {
            sift_up(slot, node);
        } else if (load > old) {
            sift_down(slot, node);
        }
    }

    // Checks the heap property and the position map. O(n), for tests.
    [[nodiscard]] bool valid() const noexcept {
        for (std::size_t i = 0; i < heap_.size(); ++i) {
            if (position_[heap_[i].id] != i) return false;
            if (i > 0 && before(heap_[i], heap_[(i - 1) / 2])) return false;
        }
        return true;
    }

private:
    struct Node {
        Load load;
        ServerId id;
    };

    [[nodiscard]] static bool before(const Node& a, const Node& b) noexcept {
        return a.load != b.load ? a.load < b.load : a.id < b.id;
    }

    void place(std::size_t slot, const Node& node) noexcept {
        count(&Steps::heap_writes);
        heap_[slot] = node;
        position_[node.id] = static_cast<std::uint32_t>(slot);
    }

    void sift_up(std::size_t hole, const Node node) noexcept {
        while (hole > 0) {
            const std::size_t parent = (hole - 1) / 2;
            if (!before(node, heap_[parent])) break;
            place(hole, heap_[parent]);
            hole = parent;
        }
        place(hole, node);
    }

    void sift_down(std::size_t hole, const Node node) noexcept {
        const std::size_t n = heap_.size();
        for (std::size_t child = 2 * hole + 1; child < n; child = 2 * hole + 1) {
            if (child + 1 < n && before(heap_[child + 1], heap_[child])) ++child;
            if (!before(heap_[child], node)) break;
            place(hole, heap_[child]);
            hole = child;
        }
        place(hole, node);
    }

    std::vector<Node> heap_;
    std::vector<std::uint32_t> position_;  // server id -> slot in heap_
};

// The baseline: scan every server.
//   least_loaded O(n), load O(1), set_load O(1)
class LinearLoadIndex {
public:
    explicit LinearLoadIndex(std::size_t servers) : loads_(servers) {}

    [[nodiscard]] std::size_t size() const noexcept { return loads_.size(); }
    [[nodiscard]] Load load(ServerId id) const noexcept { return loads_[id]; }
    void set_load(ServerId id, Load load) noexcept { loads_[id] = load; }

    [[nodiscard]] ServerId least_loaded() const noexcept {
        std::size_t best = 0;
        for (std::size_t i = 1; i < loads_.size(); ++i) {
            if (loads_[i] < loads_[best]) best = i;
        }
        return static_cast<ServerId>(best);
    }

private:
    std::vector<Load> loads_;
};

}  // namespace ralloc
