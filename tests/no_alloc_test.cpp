// Replaces global new and delete to prove that the hot paths never allocate.
// A separate binary, so the replacement cannot affect the other tests.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <new>

#include "ralloc/concurrent_min_heap.hpp"
#include "ralloc/resource_allocator.hpp"
#include "ralloc/sharded_allocator.hpp"
#include "ralloc/task.hpp"

static std::atomic<std::size_t> allocations{0};

void* operator new(std::size_t size) {
    ++allocations;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

int main() {
    using namespace ralloc;
    ConcurrentMinHeap<Task, ByPriority> queue(10'000);
    ResourceAllocator allocator(1'000, 100);
    ShardedResourceAllocator sharded(1'000, 100);
    const std::size_t before = allocations;
    if (before == 0) {
        std::puts("FAIL: the counter is not hooked up");
        return 1;
    }
    bool ok = true;
    for (std::uint32_t i = 0; i < 10'000; ++i) ok &= queue.try_push({.id = i, .priority = i * 7919 % 1000});
    ok &= !queue.try_push({});
    while (const auto task = queue.try_pop()) {
        const auto server = allocator.try_acquire(5);
        ok &= server.has_value();
        if (server && task->id % 2) ok &= allocator.release(*server, 5);
        const auto other = sharded.try_acquire(5);
        ok &= other.has_value();
        if (other && task->id % 2) ok &= sharded.release(*other, 5);
    }
    const std::size_t made = allocations - before;
    std::printf("%s: %zu allocations on the hot path\n", ok && made == 0 ? "PASS" : "FAIL", made);
    return ok && made == 0 ? 0 : 1;
}
