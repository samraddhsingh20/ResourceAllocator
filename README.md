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
- **Spin, then sleep.** Sleeping on a contended mutex costs tens of microseconds, against well under one for the work it protects. Retrying up to 100 times first cuts saturated p99 from 28 to 3.5 µs with 2 threads and from 45 to 20 µs with 4. The price is a higher median, and with 8 threads on 4 cores throughput falls from 1.83M to 0.70M requests/s.
- **Bounded queue.** A full queue refuses work instead of growing, so overload is visible to the caller.

## Results

Measured in December 2026 on a shared cloud VM: 4 vCPUs of an Intel Xeon at 2.1 GHz, Ubuntu 24.04, GCC 13.3, `-O3`. No core pinning or isolation. Your numbers will differ. [docs/measurements.md](docs/measurements.md) has the commands, the method and the full output behind every figure here.

### Heap against linear scan

One release plus one acquire, single thread, no lock (`crossover_bench`):

| Servers | Heap | Linear scan |
|---:|---:|---:|
| 8 | 37 ns | **26 ns** |
| 16 | 38 ns | **34 ns** |
| 32 | **45 ns** | 51 ns |
| 64 | **57 ns** | 92 ns |
| 1,024 | **91 ns** | 1,071 ns |
| 65,536 | **164 ns** | 69,869 ns |

The scan wins below roughly 32 servers. The heap is about 12x faster at 1,024.

### Latency

`latency_bench` times every request individually and reports percentiles as Google Benchmark counters. One request is one release plus one acquire on 1,024 servers, with about 10,240 leases held throughout. Values are µs, the median of 5 runs with the range in brackets.

| Offered load | Threads | Achieved/s | Service p50 | Service p99 | Service p99.9 |
|---|---:|---:|---:|---:|---:|
| 10k/s | 2 | 9,956 | 0.60 | **1.50** [0.71-3.92] | 4.25 [3.29-6.11] |
| 10k/s | 3 | 9,957 | 0.56 | **1.18** [1.10-1.30] | 1.96 [1.87-3.55] |
| 100k/s | 3 | 99,576 | 0.50 | **1.16** [0.93-3.09] | 4.91 [3.81-5.96] |
| saturated | 1 | 6,272,869 | 0.12 | 0.21 [0.19-0.25] | 0.43 [0.40-0.47] |
| saturated | 2 | 930,637 | 2.40 | 3.54 [3.30-3.65] | 27.59 [15.68-29.64] |
| saturated | 4 | 680,502 | 4.67 | 19.93 [19.53-20.71] | 89.59 [79.34-107.72] |

What these numbers do and do not say:

- **Service time** is the time inside the allocator. Its p99 is under 12 µs at 10k and 100k requests/s, and over 12 µs when 4 threads saturate the lock.
- **Response time**, counted from when each request was due, has a median p99 of 10 to 23 µs at those rates, and single runs reached 783 µs. A control loop with no allocator in it shows a median p99 of up to 21 µs on the same VM, so most of that tail comes from the machine. The benchmark prints both.
- **Through the scheduler**, submit to completion at 10k/s has a p99 of about 113 µs, because it includes waking a sleeping worker thread.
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
