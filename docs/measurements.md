# Measurements

Every number quoted in the README comes from this page.

- **Date:** 24 December 2026
- **Machine:** shared cloud VM, 4 vCPUs of an Intel Xeon at 2.1 GHz (48 KiB L1d and 2 MiB L2 per core), Linux 6.18
- **Compiler:** GCC 13.3.0, CMake Release build (`-O3`), no `-march=native`
- **Isolation:** `BM_Request` and `BM_PacedNoop` pin each thread to its own core when there are enough cores. The cores are not isolated, and other tenants share the host. Nothing else of ours was running.
- **Percentiles:** every request is timed with `steady_clock`. The samples of all threads in a run are pooled and sorted, and the value at rank `q * (n - 1)` is taken. Nothing is interpolated, dropped or averaged. Tables show the median of 5 runs, with the lowest and highest run in brackets, in microseconds.
- **Samples per run:** about 20,000 at 10k/s, 200,000 at 100k/s, 2 million at 1M/s, 4 million at 2M/s, and 1 million per thread at saturation (200,000 per thread for the linear scan).

## Latency

```bash
./build/latency_bench --benchmark_repetitions=5 --benchmark_out=run.json
python3 benchmarks/summarize.py run.json
```

`BM_SchedulerEndToEnd/<rate>/1` has idle workers poll, `/0` has them sleep. For the others, the number after the benchmark name is the offered rate in requests/s, and 0 means saturation. One request is one release plus one acquire on 1,024 servers with about 10,240 leases held.

| benchmark | threads | ops/s | service p50 | service p99 | service p99.9 | response p99 |
|---|---|---|---|---|---|---|
| BM_ClockOverhead | 1 | 0 | - | - | - | 0.04 [0.03-0.04] |
| BM_PacedNoop/10000 | 1 | 0 | - | - | - | 2.75 [0.13-4.44] |
| BM_PacedNoop/10000 | 2 | 0 | - | - | - | 9.55 [0.11-21.97] |
| BM_PacedNoop/100000 | 2 | 0 | - | - | - | 6.19 [1.53-8.20] |
| BM_PacedNoop/10000 | 3 | 0 | - | - | - | 6.66 [0.62-12.40] |
| BM_Request<ResourceAllocator>/10000 | 1 | 9,973 | 0.21 [0.20-0.26] | 0.56 [0.51-0.70] | 1.69 [1.02-1.98] | 1.72 [0.82-16.93] |
| BM_Request<ShardedResourceAllocator>/10000 | 1 | 9,973 | 0.28 [0.27-0.34] | 1.02 [0.84-1.09] | 2.84 [2.26-26.90] | 4.56 [2.57-23.45] |
| BM_Request<ResourceAllocator>/10000 | 2 | 9,957 | 0.51 [0.50-0.52] | 1.06 [0.92-1.12] | 1.93 [1.74-2.10] | 7.30 [1.77-16.19] |
| BM_Request<ShardedResourceAllocator>/10000 | 2 | 9,971 | 0.69 [0.62-0.74] | 1.48 [1.16-3.23] | 2.54 [2.27-4.50] | 5.15 [1.43-14.76] |
| BM_Request<ResourceAllocator>/100000 | 2 | 99,517 | 0.40 [0.40-0.44] | 0.70 [0.69-2.86] | 2.65 [1.31-13.68] | 6.54 [3.10-11.01] |
| BM_Request<ShardedResourceAllocator>/100000 | 2 | 99,695 | 0.50 [0.49-0.51] | 0.96 [0.93-0.99] | 1.39 [1.29-3.41] | 7.90 [2.39-12.15] |
| BM_Request<ResourceAllocator>/10000 | 3 | 9,963 | 0.53 [0.49-0.55] | 1.09 [1.02-1.37] | 2.21 [2.02-4.02] | 7.51 [2.94-14.72] |
| BM_Request<ShardedResourceAllocator>/10000 | 3 | 9,973 | 0.74 [0.73-0.77] | 1.47 [1.44-2.74] | 2.92 [2.60-7.40] | 9.40 [1.97-13.23] |
| BM_Request<ResourceAllocator>/100000 | 3 | 99,608 | 0.45 [0.44-0.84] | 0.81 [0.77-3.40] | 3.10 [2.81-15.23] | 11.27 [8.87-13.73] |
| BM_Request<ShardedResourceAllocator>/100000 | 3 | 99,707 | 0.55 [0.54-0.60] | 1.04 [0.99-1.13] | 3.44 [2.00-16.15] | 10.69 [10.44-12.58] |
| BM_Request<ResourceAllocator>/1000000 | 3 | 850,530 | 3.06 [2.97-3.08] | 10.43 [10.10-10.90] | 29.09 [22.45-51.89] | 429870.74 [395648.26-484338.11] |
| BM_Request<ShardedResourceAllocator>/1000000 | 3 | 997,045 | 0.54 [0.53-0.58] | 0.95 [0.93-2.92] | 5.44 [4.74-16.45] | 18.25 [10.55-5941.16] |
| BM_Request<ShardedResourceAllocator>/2000000 | 3 | 1,994,078 | 0.54 [0.52-0.56] | 1.01 [0.96-1.05] | 5.19 [4.42-12.24] | 17.92 [14.87-1461.28] |
| BM_Request<ResourceAllocator>/0 | 1 | 6,275,850 | 0.12 [0.12-0.12] | 0.20 [0.19-0.21] | 0.41 [0.40-2.54] | 0.20 [0.19-0.21] |
| BM_Request<ResourceAllocator>/0 | 2 | 979,449 | 2.20 [2.10-2.24] | 3.43 [3.38-3.50] | 21.20 [18.32-25.56] | 3.43 [3.38-3.50] |
| BM_Request<ResourceAllocator>/0 | 4 | 716,719 | 4.68 [4.62-4.83] | 17.84 [17.61-18.10] | 34.54 [31.24-48.83] | 17.84 [17.61-18.10] |
| BM_Request<ResourceAllocator>/0 | 8 | 724,332 | 4.59 [4.56-4.68] | 19.06 [18.92-19.81] | 3741.60 [3025.24-3800.51] | 19.06 [18.92-19.81] |
| BM_Request<ShardedLinearAllocator>/0 | 4 | 6,642,067 | 0.45 [0.45-0.46] | 0.86 [0.84-0.87] | 4.20 [3.92-6.20] | 0.86 [0.84-0.87] |
| BM_Request<ShardedResourceAllocator>/0 | 1 | 5,126,637 | 0.15 [0.15-0.15] | 0.22 [0.21-0.22] | 0.39 [0.38-0.41] | 0.22 [0.21-0.22] |
| BM_Request<ShardedResourceAllocator>/0 | 2 | 3,589,522 | 0.48 [0.48-0.49] | 0.94 [0.93-0.96] | 3.98 [3.83-4.49] | 0.94 [0.93-0.96] |
| BM_Request<ShardedResourceAllocator>/0 | 4 | 5,382,009 | 0.59 [0.59-0.60] | 1.17 [1.16-1.19] | 5.25 [5.20-6.90] | 1.17 [1.16-1.19] |
| BM_Request<ShardedResourceAllocator>/0 | 8 | 5,427,608 | 0.57 [0.56-0.60] | 1.19 [1.16-1.21] | 16.14 [14.26-18.09] | 1.19 [1.16-1.21] |
| BM_Request<LinearResourceAllocator>/0 | 1 | 859,304 | 1.12 [1.12-1.12] | 1.49 [1.35-1.54] | 12.04 [11.54-12.08] | 1.49 [1.35-1.54] |
| BM_Request<LinearResourceAllocator>/0 | 2 | 573,752 | 3.01 [2.95-3.10] | 12.30 [8.17-12.57] | 63.64 [45.36-65.91] | 12.30 [8.17-12.57] |
| BM_Request<LinearResourceAllocator>/0 | 4 | 546,314 | 5.50 [5.30-5.67] | 23.63 [22.33-25.73] | 199.53 [162.28-239.93] | 23.63 [22.33-25.73] |
| BM_SchedulerEndToEnd/10000/0 | 1 | 9,976 | - | - | - | 92.53 [57.79-125.71] |
| BM_SchedulerEndToEnd/100000/0 | 1 | 99,737 | - | - | - | 2507.97 [1209.06-2673.44] |
| BM_SchedulerEndToEnd/10000/1 | 1 | 9,976 | - | - | - | 14.70 [1.46-29.80] |
| BM_SchedulerEndToEnd/100000/1 | 1 | 99,751 | - | - | - | 15.34 [12.50-51.27] |

## Saturation without spinning

`ResourceAllocator` with a plain `std::mutex` lock. This run was taken before thread pinning was added, so compare it with the unpinned spinning figures from the same session: 3.54 µs p99 with 2 threads, 19.93 with 4 and 23.86 with 8, at 0.93M, 0.68M and 0.70M requests/s.

```bash
cmake -S . -B build-nospin -DCMAKE_CXX_FLAGS=-DRALLOC_SPINS=0
cmake --build build-nospin --target latency_bench
./build-nospin/latency_bench --benchmark_filter='BM_Request<Res.*/0/' \
    --benchmark_repetitions=5 --benchmark_out=nospin.json
```

| benchmark | threads | ops/s | service p50 | service p99 | service p99.9 | response p99 |
|---|---|---|---|---|---|---|
| BM_Request<ResourceAllocator>/0 | 1 | 6,714,672 | 0.10 [0.10-0.11] | 0.15 [0.14-0.31] | 0.38 [0.24-0.59] | 0.15 [0.14-0.31] |
| BM_Request<ResourceAllocator>/0 | 2 | 1,078,936 | 0.27 [0.22-0.49] | 28.24 [1.28-28.48] | 43.32 [13.40-45.07] | 28.24 [1.28-28.48] |
| BM_Request<ResourceAllocator>/0 | 4 | 840,342 | 0.45 [0.43-0.46] | 44.55 [44.07-44.94] | 73.82 [73.54-73.96] | 44.55 [44.07-44.94] |
| BM_Request<ResourceAllocator>/0 | 8 | 1,826,165 | 0.18 [0.17-0.19] | 77.75 [76.72-79.19] | 165.86 [159.63-167.99] | 77.75 [76.72-79.19] |

## Heap against linear scan

```bash
./build/crossover_bench --benchmark_min_time=0.05s --benchmark_repetitions=5 \
    --benchmark_enable_random_interleaving=true --benchmark_report_aggregates_only=true
```

Median time of one release plus one acquire. These are averages within a run, not percentiles. The heap at 65,536 servers varied by 14% between runs; the others varied by under 10%.

| Servers | Heap | Linear scan |
|---:|---:|---:|
| 8 | 37 ns | 26 ns |
| 16 | 38 ns | 34 ns |
| 32 | 45 ns | 51 ns |
| 64 | 57 ns | 92 ns |
| 1,024 | 91 ns | 1,071 ns |
| 65,536 | 164 ns | 69,869 ns |

## Balance

`BM_PeakLoad` in `latency_bench`: one thread, 10,240 one-unit leases on 1,024 servers, so a perfect spread is 10 per server. Each step releases a random lease and takes a new one. The highest load on any server is read every 1,000 steps, 2,000 times per run.

| Allocator | Mean peak | Worst peak |
|---|---:|---:|
| `ResourceAllocator` | 10 | 10 |
| `ShardedResourceAllocator`, 64 shards | 11 | 11 |

All 5 runs gave the same values. They use the same random sequence, so this is one scenario repeated and not five independent ones.
