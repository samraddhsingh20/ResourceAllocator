# Resource Allocator

A thread-safe C++20 library that hands each incoming request to the least-loaded server in a pool. It is built on binary min-heaps guarded by mutexes. On a 4-vCPU cloud VM with 4 threads calling it non-stop, the sharded allocator handles 5.4 million requests/s with a p99 of 1.2 µs.

```
submit(task) ──> ConcurrentMinHeap ──> worker threads ──> ResourceAllocator ──> handler(task, server)
                 most urgent task                         least-loaded server         │
                 O(log n) push/pop                        O(log n) acquire/release <──┘ release
```

| File | What it does |
|---|---|
| `include/ralloc/load_index.hpp` | Indexed min-heap of servers keyed by load, and the linear-scan baseline |
| `include/ralloc/resource_allocator.hpp` | Thread-safe `acquire` / `release` with per-server capacity |
| `include/ralloc/sharded_allocator.hpp` | The same interface split across many small heaps, each with its own lock |
| `include/ralloc/concurrent_min_heap.hpp` | Bounded, blocking priority queue; ties leave in arrival order |
| `include/ralloc/adaptive_lock.hpp` | Retries a `std::mutex` briefly before sleeping on it |
| `include/ralloc/scheduler.hpp` | Worker pool that joins the two heaps |

```cpp
ralloc::ShardedResourceAllocator pool(/*servers=*/1024, /*capacity=*/100);
if (auto server = pool.try_acquire(/*cost=*/5)) {
    // ... send the work to *server ...
    pool.release(*server, 5);
}
```

## Design

- **Indexed heap.** When a request finishes, the load of a server somewhere in the middle of the heap drops. The heap keeps a map from server id to heap slot, so it finds that server in O(1) and repairs the order in O(log n).
- **Two allocators.** `ResourceAllocator` has one heap and one mutex, and always picks the least-loaded server. `ShardedResourceAllocator` splits the pool into 64 heaps, each with its own mutex. It looks at two random shards and uses the one whose best server is less loaded ("power of two choices").
- **What sharding gives up.** The server chosen is the least loaded in its shard, not always in the whole pool. With an ideal load of 10 per server, the busiest server had 11. Capacity is still never exceeded, and a request is refused only after every shard has been checked under its lock.
- **Short critical sections.** All memory is reserved up front, and a test confirms that the hot path never allocates.
- **Spin, then sleep.** On the single-lock allocator, sleeping on a contended mutex costs tens of microseconds, against well under one for the work the lock protects. Retrying up to 100 times first cuts saturated p99 from 28 to 3.5 µs with 2 threads and from 45 to 20 µs with 4. The price is a higher median, and with 8 threads on 4 cores throughput falls from 1.83M to 0.70M requests/s.
- **Polling workers.** A scheduler worker can poll for tasks instead of sleeping (`idle_spins`). This avoids the wake-up delay but keeps a core busy.
- **Bounded queue.** A full queue refuses work instead of growing, so overload is visible to the caller.

## Results

Measured in December 2026 on a shared cloud VM: 4 vCPUs of an Intel Xeon at 2.1 GHz, Ubuntu 24.04, GCC 13.3, `-O3`. Threads were pinned in the latency tests, but the cores were not isolated. Your numbers will differ. [docs/measurements.md](docs/measurements.md) has the commands, the method and the full output behind every figure here.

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

**Saturated: every thread issues its next request at once**

| Allocator | Threads | Requests/s | p50 | p99 | p99.9 |
|---|---:|---:|---:|---:|---:|
| Linear scan, one lock | 4 | 546,314 | 5.50 | 23.63 [22.33-25.73] | 199.53 [162.28-239.93] |
| Heap, one lock | 4 | 716,719 | 4.68 | 17.84 [17.61-18.10] | 34.54 [31.24-48.83] |
| **Heaps, 64 shards** | 1 | 5,126,637 | 0.15 | **0.22** [0.21-0.22] | 0.39 [0.38-0.41] |
| **Heaps, 64 shards** | 2 | 3,589,522 | 0.48 | **0.94** [0.93-0.96] | 3.98 [3.83-4.49] |
| **Heaps, 64 shards** | 4 | 5,382,009 | 0.59 | **1.17** [1.16-1.19] | 5.25 [5.20-6.90] |
| **Heaps, 64 shards** | 8 | 5,427,608 | 0.57 | **1.19** [1.16-1.21] | 16.14 [14.26-18.09] |

**Fixed rate: sharded allocator, 3 threads**

| Offered/s | Achieved/s | Service p99 | Service p99.9 | Response p99 |
|---:|---:|---:|---:|---:|
| 10,000 | 9,973 | **1.47** [1.44-2.74] | 2.92 [2.60-7.40] | 9.40 [1.97-13.23] |
| 100,000 | 99,707 | **1.04** [0.99-1.13] | 3.44 [2.00-16.15] | 10.69 [10.44-12.58] |
| 1,000,000 | 997,045 | **0.95** [0.93-2.92] | 5.44 [4.74-16.45] | 18.25 [10.55-5941.16] |
| 2,000,000 | 1,994,078 | **1.01** [0.96-1.05] | 5.19 [4.42-12.24] | 17.92 [14.87-1461.28] |

What these numbers do and do not say:

- **Service time** is the time inside the allocator. For the sharded version its p99 stayed under 4 µs in every run at every load tested. The single-lock version is slightly faster when there is little contention, and exceeds 12 µs when 4 threads saturate it.
- **Response time** counts from when each request was due, so it includes waiting behind a stall. It is higher and varies much more. A control loop with no allocator has a median p99 of 3 to 10 µs on the same VM, and single runs up to 22, so much of this is the machine.
- **Through the scheduler**, submit to completion at 10k/s has a p99 of 15 µs [1.5-29.8] with polling workers and 93 µs [58-126] with sleeping ones.
- **Not deterministic.** Work per operation is bounded: a limited number of heap levels and shard visits, and no allocation. Wall-clock time is not, because the OS or the hypervisor can pause a thread at any moment. The slowest individual requests take milliseconds.
- **The heap is not what makes sharding fast.** With 1,024 servers in 64 shards, each heap holds only 16, where a scan is as good: the sharded linear version reached 6.6M requests/s. The heap pays off when shards are larger.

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
- The scheduler uses the single-lock allocator, because its task queue has one lock anyway.
