# Resource Allocator

A thread-safe C++20 library that hands each incoming request to the least-loaded server in a pool. It is built on binary min-heaps guarded by mutexes. With 4 threads calling it non-stop, the sharded allocator handles 6 to 15 million requests/s with a p99 of 0.4 to 1.0 µs, depending on the cloud machine. In 80 million requests on each of three machines, none waited for a lock.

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
| `include/ralloc/affinity.hpp`, `steps.hpp` | Thread pinning and core numbers, and optional counting of the work each operation does |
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
- **Two allocators.** `ResourceAllocator` has one heap and one mutex, and always picks the least-loaded server. `ShardedResourceAllocator` splits the pool into 64 heaps, each with its own mutex. It looks at two shards and uses the one whose best server is less loaded ("power of two choices").
- **A slice of the shards per core.** With 64 shards and 4 cores, each core has 16 shards of its own. One of the two candidates comes from the slice of the core the thread is on, and the other from anywhere. On a tie the own shard wins, because its data is often still in that core's cache. In alternating runs with 4 threads, this raised throughput from 4.6M to 5.8M requests/s and cut p99.9 from 12.0 to 6.9 µs.
- **What sharding gives up.** The server chosen is the least loaded in its shard, not always in the whole pool. With an ideal load of 10 per server, the busiest server had 12 or 13. Capacity is still never exceeded, and a request is refused only after every shard has been checked under its lock.
- **No waiting on locks.** `release` lowers an atomic counter and never blocks. If the shard is busy, it leaves a note, and the next thread to lock the shard updates the heap. `acquire` skips a busy shard and tries another. It blocks only if every shard was busy or full.
- **Short critical sections.** All memory is reserved up front, and a test confirms that the hot path never allocates.
- **Spin, then sleep.** On the single-lock allocator, sleeping on a contended mutex costs tens of microseconds, against well under one for the work the lock protects. Retrying up to 100 times first cuts saturated p99 from 28 to 3.5 µs with 2 threads and from 45 to 20 µs with 4. The price is a higher median, and with 8 threads on 4 cores throughput falls from 1.83M to 0.70M requests/s.
- **Polling workers.** A scheduler worker can poll for tasks instead of sleeping (`idle_spins`). This avoids the wake-up delay but keeps a core busy.
- **Bounded queue.** A full queue refuses work instead of growing, so overload is visible to the caller.

## Results

Measured in December 2026 on a shared cloud VM: 4 vCPUs of an Intel Xeon at 2.1 GHz, Ubuntu 24.04, GCC 13.3, `-O3`. Threads were pinned in the latency tests, but the cores were not isolated. The last table in this section repeats the main test on two quieter machines. Your numbers will differ. [docs/measurements.md](docs/measurements.md) has the commands, the method and the full output behind every figure here.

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

The scan wins below roughly 32 servers. The heap is about 12x faster at 1,024 on this machine. The gain depends on the processor: 5x to 6x on two newer Intel machines and 14x on an ARM server (see [measurements](docs/measurements.md)).

### Latency

`latency_bench` times every request individually and reports percentiles as Google Benchmark counters. One request is one release plus one acquire on 1,024 servers, with about 10,240 leases held throughout. Values are µs, the median of 5 runs with the range in brackets.

**Saturated: every thread issues its next request at once**

| Allocator | Threads | Requests/s | p50 | p99 | p99.9 |
|---|---:|---:|---:|---:|---:|
| Linear scan, one lock | 4 | 563,622 | 3.83 | 30.34 [25.62-36.38] | 384.09 [331.06-421.37] |
| Heap, one lock | 1 | 5,083,466 | 0.14 | 0.29 [0.26-0.32] | 0.54 [0.50-2.03] |
| Heap, one lock | 4 | 739,864 | 4.24 | 18.60 [17.00-19.24] | 74.17 [64.03-77.88] |
| **Heaps, 64 shards** | 1 | 3,303,832 | 0.24 | **0.33** [0.33-0.50] | 0.65 [0.58-3.37] |
| **Heaps, 64 shards** | 2 | 6,988,208 | 0.23 | **0.32** [0.32-0.87] | 3.41 [0.55-5.72] |
| **Heaps, 64 shards** | 4 | 6,039,027 | 0.47 | **1.00** [0.98-1.06] | 5.63 [5.13-5.84] |
| **Heaps, 64 shards** | 8 | 6,428,061 | 0.50 | **1.04** [1.00-2.83] | 6.23 [5.30-6.45] |

The 2-thread row varies most: other sessions gave about 3.4M requests/s. One thread with a plain lock is hard to beat, because nothing has to move between cores. Four threads on the sharded allocator do about 20% more in total, but each of them does far less.

**Fixed rate: sharded allocator, 3 threads**

| Offered/s | Achieved/s | Service p99 | Service p99.9 | Response p99 |
|---:|---:|---:|---:|---:|
| 10,000 | 9,974 | **1.71** [1.53-2.07] | 4.34 [3.93-16.31] | 17.40 [15.16-22.78] |
| 100,000 | 99,720 | **1.05** [1.03-1.09] | 6.96 [3.97-16.30] | 16.48 [12.36-553.26] |
| 1,000,000 | 997,103 | **0.99** [0.96-1.04] | 6.47 [5.37-7.14] | 14.81 [14.44-348.96] |
| 2,000,000 | 1,994,224 | **0.97** [0.95-0.98] | 5.89 [5.35-6.31] | 27.25 [18.02-29.99] |

**Through the scheduler, from `submit` to the handler, 2 workers**

| Offered/s | Workers | p50 | p99 | p99.9 |
|---:|---|---:|---:|---:|
| 10,000 | polling | 1.15 | **2.25** [1.88-5.08] | 6.72 [4.55-86.63] |
| 100,000 | polling | 1.00 | **4.41** [2.84-60.07] | 28.98 [18.75-521.66] |
| 10,000 | sleeping | 13.82 | 46.95 [34.14-60.48] | 148.18 [133.28-155.04] |

**The same tests on quieter machines**

GitHub's hosted runners also have 4 vCPUs, but their stalls are far rarer. The first three columns come from 20 runs of `tail_audit` with 4 threads at full speed: the median and range of p99 and p99.9 in µs, and the share of all 80 million requests that took over 12 µs.

| Machine | p99 | p99.9 | Over 12 µs | Requests/s, 4 threads | Scheduler p99, 10,000/s, sleeping |
|---|---:|---:|---:|---:|---:|
| Xeon VM, as above | 0.96 [0.91-1.11] | 4.90 [3.90-10.05] | 0.057% | 6.0M | 46.95 [34.14-60.48] |
| ARM Neoverse-V3 | **0.68** [0.67-0.68] | **0.81** [0.80-0.82] | 0.0008% | 9.6M | 8.58 [8.27-8.75] |
| AMD EPYC 9V74 | **0.36** [0.35-0.37] | **0.45** [0.43-0.45] | 0.0033% | 15.6M | 11.14 [11.06-60.47] |

- **Service time** is the time inside the allocator, or from `submit` to the handler. **Response time** counts from when the request was due, so it includes waiting behind a stall. A loop with no allocator already shows a median response p99 of 2 to 21 µs on the Xeon VM.
- **The heap is not what makes sharding fast.** With 1,024 servers in 64 shards, each heap holds only 16, where a scan is as good: the sharded linear version reached 7.0M requests/s. The heap pays off when shards are larger.
- **A rival design does well.** If one thread owns a plain heap and three clients hand it their requests, the four threads together reach 5.1M requests/s with a p99 of 0.77 µs and always pick the least-loaded server (`BM_OwnerThread`). On all three machines that is less throughput than the sharded version and a better p99. It also needs a whole core that does nothing else, and every client stalls when the OS pauses the owner.

### What is deterministic, and what is not

**Bounded work.** For a pool of `n` servers in `S` shards, let `m = ceil(n/S)` be the most servers in one shard:

| Operation | Lock attempts | Heap writes | Can it block? |
|---|---|---|---|
| `release` | 1 | at most `floor(log2 m) + 1` | Never on a shard; briefly on another mutex if a caller is asleep in `acquire` |
| `try_acquire` | at most `S + 2` | at most `(m + 1) * (floor(log2 m) + 1)` | Only if every shard was busy or full |

`bounded_work_test` checks these limits on every operation while 4 threads compete. One caveat: `release` retries if another thread changes the same server at that instant, and that retry count has no hard limit. The most seen was 1.

**Repeatable decisions.** The same calls in the same order, with the same keys, give the same servers and the same number of steps. This too is tested. With several threads, the order depends on the OS.

**Not deterministic: time.** The OS and hypervisor can freeze a thread at any moment. `tail_audit` makes 80 million saturated requests from 4 threads, in 20 runs. On the Xeon VM:

- p99 stayed between 0.91 and 1.11 µs across all 20 runs
- none waited for a lock, slept or caused a page fault
- 45,542 (0.06%) took over 12 µs, and the slowest took 12.3 ms
- the freezes measured on the same cores with no allocator running predict about 43,600 of those

So nearly all of the slow requests match the machine's own pauses. The quieter machines support this. The code is the same, but on the ARM machine only 660 of 80 million requests took over 12 µs, and p99 stayed between 0.67 and 0.68 µs in all 20 runs. The slowest there still took 3.0 ms, so there is no hard limit on any single request.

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

The `Measure` workflow runs the benchmarks on GitHub's x86 and ARM machines.

Sanitizers: add `-DRALLOC_SANITIZE=thread` or `-DRALLOC_SANITIZE=address,undefined`.

## Limits

- Servers are identical and the pool size is fixed at construction.
- Priorities are static, so a steady stream of urgent tasks can starve the rest.
- One process only. State is in memory and is lost on exit.
- The scheduler uses the single-lock allocator, because its task queue has one lock anyway.
