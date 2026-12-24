# Resource Allocator

A thread-safe C++20 library that hands each incoming request to the least-loaded server in a pool. It is built on two binary min-heaps, each guarded by a mutex.

```
submit(task) ──> ConcurrentMinHeap ──> worker threads ──> ResourceAllocator ──> handler(task, server)
                 most urgent task                         least-loaded server         │
                 O(log n) push/pop                        O(log n) acquire/release <──┘ release
```

| File | What it does |
|---|---|
| `include/ralloc/load_index.hpp` | Indexed min-heap of servers keyed by load, and the linear-scan baseline |
| `include/ralloc/resource_allocator.hpp` | Thread-safe `acquire` / `release` with per-server capacity |
| `include/ralloc/concurrent_min_heap.hpp` | Bounded, blocking priority queue; ties leave in arrival order |
| `include/ralloc/adaptive_lock.hpp` | Retries a `std::mutex` briefly before sleeping on it |
| `include/ralloc/scheduler.hpp` | Worker pool that joins the two heaps |

```cpp
ralloc::ResourceAllocator pool(/*servers=*/1024, /*capacity=*/100);
if (auto server = pool.try_acquire(/*cost=*/5)) {
    // ... send the work to *server ...
    pool.release(*server, 5);
}
```

## Design

- **Indexed heap.** When a request finishes, the load of a server somewhere in the middle of the heap drops. The heap keeps a map from server id to heap slot, so it finds that server in O(1) and repairs the order in O(log n).
- **One mutex, short critical section.** Every operation moves the root or needs the current minimum, so finer locking has little to split. All memory is reserved up front, and a test confirms that the hot path never allocates.
- **Spin, then sleep.** Sleeping on a contended mutex costs tens of microseconds, against well under one for the work it protects. Retrying up to 100 times first cut saturated p99 from 29 to 3 µs with 2 threads and from 46 to 17 µs with 4. The price is a higher median, and with 8 threads on 4 cores throughput fell from 1.76M to 0.80M requests/s.
- **Bounded queue.** A full queue refuses work instead of growing, so overload is visible to the caller.

## Results

Measured in December 2026 on a shared cloud VM: 4 vCPUs of an Intel Xeon at 2.1 GHz, Ubuntu 24.04, GCC 13.3, `-O3`. No core pinning or isolation. Your numbers will differ.

### Heap against linear scan

One release plus one acquire, single thread, no lock (`crossover_bench`):

| Servers | Heap | Linear scan |
|---:|---:|---:|
| 8 | 36 ns | **25 ns** |
| 16 | 38 ns | **33 ns** |
| 32 | **45 ns** | 49 ns |
| 64 | **58 ns** | 91 ns |
| 1,024 | **94 ns** | 923 ns |
| 65,536 | **159 ns** | 73,126 ns |

The scan wins below roughly 32 servers. The heap is about 10x faster at 1,024.

### Latency

`latency_bench` times every request individually and reports percentiles as Google Benchmark counters. One request is one release plus one acquire on 1,024 servers, with about 10,240 leases held throughout. Values are µs, the median of 5 runs with the range in brackets.

| Offered load | Threads | Achieved/s | Service p50 | Service p99 | Service p99.9 |
|---|---:|---:|---:|---:|---:|
| 10k/s | 2 | 9,956 | 0.58 | **1.28** [1.14-1.47] | 2.80 [2.10-25.74] |
| 10k/s | 3 | 9,961 | 0.57 | **1.36** [1.16-4.71] | 6.21 [3.09-43.00] |
| 100k/s | 3 | 99,572 | 0.46 | **0.97** [0.85-1.19] | 5.21 [4.90-5.51] |
| saturated | 1 | 4,767,010 | 0.15 | 0.31 [0.27-0.31] | 0.52 [0.50-0.53] |
| saturated | 2 | 898,996 | 2.46 | 3.85 [3.62-5.84] | 35.85 [35.45-40.75] |
| saturated | 4 | 678,681 | 4.80 | 19.74 [19.52-20.07] | 92.42 [76.97-98.60] |

What these numbers do and do not say:

- **Service time** is the time inside the allocator. Its p99 is under 12 µs at 10k and 100k requests/s, and over 12 µs when 4 threads saturate the lock.
- **Response time**, counted from when each request was due, has a p99 of 11 to 29 µs at those rates. A control loop with no allocator in it shows a p99 of up to 17 µs on the same VM, so most of that tail comes from the machine. The benchmark prints both.
- **Through the scheduler**, submit to completion at 10k/s has a p99 of about 121 µs, because it includes waking a sleeping worker thread.
- The amount of *work* per operation is bounded: O(log n) comparisons, no allocation. Wall-clock latency is not deterministic on a general-purpose OS.
- Throughput falls as threads are added. One lock serialises everything, and passing it between cores costs more than the work it protects.

## Build, test, measure

Needs CMake 3.20+ and a C++20 compiler. GoogleTest and Google Benchmark are downloaded automatically.

```bash
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure

./build/crossover_bench
./build/latency_bench --benchmark_repetitions=5 --benchmark_out=run.json
python3 benchmarks/summarize.py run.json
```

Sanitizers: add `-DRALLOC_SANITIZE=thread` or `-DRALLOC_SANITIZE=address,undefined`.

## Limits

- Servers are identical and the pool size is fixed at construction.
- Priorities are static, so a steady stream of urgent tasks can starve the rest.
- One process only. State is in memory and is lost on exit.
- For more throughput than one lock allows, the next step is sharding: several allocators, each owning part of the pool, at the cost of only approximately least-loaded placement.
