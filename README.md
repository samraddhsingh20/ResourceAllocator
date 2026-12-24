# Resource Allocator

A thread-safe C++20 library that hands each incoming request to the least-loaded server in a pool. It is built on binary min-heaps guarded by mutexes. On a 4-vCPU cloud VM with 4 threads calling it non-stop, the sharded allocator handles 4.9 million requests/s with a p99 of 1.2 µs, and no request ever waits for a lock.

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
| `include/ralloc/affinity.hpp`, `steps.hpp` | Thread pinning, and optional counting of the work each operation does |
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
- **No waiting on locks.** `release` lowers an atomic counter and never blocks. If the shard is busy, it leaves a note, and the next thread to lock the shard updates the heap. `acquire` skips a busy shard and tries another. It blocks only if every shard was busy or full.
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
| Linear scan, one lock | 4 | 522,735 | 5.23 | 27.38 [26.04-29.98] | 216.45 [200.09-249.76] |
| Heap, one lock | 4 | 798,253 | 4.01 | 16.75 [16.52-17.43] | 58.49 [54.36-62.20] |
| **Heaps, 64 shards** | 1 | 4,464,752 | 0.17 | **0.30** [0.28-0.32] | 0.57 [0.54-3.00] |
| **Heaps, 64 shards** | 2 | 3,064,464 | 0.56 | **1.07** [1.04-1.18] | 7.74 [6.04-9.54] |
| **Heaps, 64 shards** | 4 | 4,898,374 | 0.68 | **1.17** [1.13-1.28] | 8.61 [7.92-13.38] |
| **Heaps, 64 shards** | 8 | 4,906,203 | 0.71 | **1.23** [1.16-3.10] | 13.22 [6.88-13.97] |

**Fixed rate: sharded allocator, 3 threads**

| Offered/s | Achieved/s | Service p99 | Service p99.9 | Response p99 |
|---:|---:|---:|---:|---:|
| 10,000 | 9,973 | **1.58** [1.53-2.29] | 5.21 [4.03-14.25] | 13.45 [8.66-19.44] |
| 100,000 | 99,704 | **1.18** [1.15-1.27] | 9.49 [4.60-16.25] | 12.54 [10.29-14.10] |
| 1,000,000 | 996,972 | **1.07** [0.98-1.15] | 7.85 [6.82-10.85] | 22.50 [17.77-40.05] |
| 2,000,000 | 1,993,990 | **1.04** [0.98-1.09] | 6.76 [5.30-8.41] | 21.12 [17.48-67.12] |

**Through the scheduler, from `submit` to the handler, 2 workers**

| Offered/s | Workers | p50 | p99 | p99.9 |
|---:|---|---:|---:|---:|
| 10,000 | polling | 1.05 | **1.84** [1.27-2.04] | 4.48 [4.11-9.68] |
| 100,000 | polling | 0.94 | **2.05** [1.35-2.62] | 13.21 [5.18-152.36] |
| 10,000 | sleeping | 14.32 | 90.63 [55.49-110.09] | 177.51 [157.94-210.07] |

- **Service time** is the time inside the allocator, or from `submit` to the handler. **Response time** counts from when the request was due, so it includes waiting behind a stall. A loop with no allocator already shows a median response p99 of 3 to 18 µs on this VM.
- **The heap is not what makes sharding fast.** With 1,024 servers in 64 shards, each heap holds only 16, where a scan is as good: the sharded linear version reached 5.5M requests/s. The heap pays off when shards are larger.

### What is deterministic, and what is not

**Bounded work.** For a pool of `n` servers in `S` shards, let `m = ceil(n/S)` be the most servers in one shard:

| Operation | Lock attempts | Heap writes | Can it block? |
|---|---|---|---|
| `release` | 1 | at most `floor(log2 m) + 1` | Never on a shard; briefly on another mutex if a caller is asleep in `acquire` |
| `try_acquire` | at most `S + 2` | at most `(m + 1) * (floor(log2 m) + 1)` | Only if every shard was busy or full |

`bounded_work_test` checks these limits on every operation while 4 threads compete. One caveat: `release` retries if another thread changes the same server at that instant, and that retry count has no hard limit. The most seen was 1.

**Repeatable decisions.** The same calls in the same order, with the same keys, give the same servers and the same number of steps. This too is tested. With several threads, the order depends on the OS.

**Not deterministic: time.** The OS and hypervisor can freeze a thread at any moment. In 80 million saturated requests from 4 threads:

- p99 stayed between 1.05 and 1.18 µs across all 20 runs
- none waited for a lock, slept or caused a page fault
- 58,397 (0.07%) took over 12 µs, and the slowest took 5.7 ms
- the freezes measured on the same cores with no allocator running predict about 54,600 of those

So nearly all of the slow requests match the machine's own pauses. The figures are in [docs/measurements.md](docs/measurements.md).

## Build, test, measure

Needs CMake 3.20+ and a C++20 compiler. GoogleTest and Google Benchmark are downloaded automatically.

```bash
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure

./build/crossover_bench
./build/latency_bench --benchmark_repetitions=5 --benchmark_out=run.json
python3 benchmarks/summarize.py run.json
./build/tail_audit            # Linux only
```

Sanitizers: add `-DRALLOC_SANITIZE=thread` or `-DRALLOC_SANITIZE=address,undefined`.

## Limits

- Servers are identical and the pool size is fixed at construction.
- Priorities are static, so a steady stream of urgent tasks can starve the rest.
- One process only. State is in memory and is lost on exit.
- The scheduler uses the single-lock allocator, because its task queue has one lock anyway.
