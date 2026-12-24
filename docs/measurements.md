# Measurements

Every number quoted in the README comes from this page.

- **Date:** 24 December 2026
- **Machine:** shared cloud VM, 4 vCPUs of an Intel Xeon at 2.1 GHz (48 KiB L1d and 2 MiB L2 per core), Linux 6.18
- **Compiler:** GCC 13.3.0, CMake Release build (`-O3`), no `-march=native`
- **Isolation:** none. No pinning, no isolated cores, other tenants on the host. Nothing else of ours was running.
- **Percentiles:** every request is timed with `steady_clock`. The samples of all threads in a run are pooled and sorted, and the value at rank `q * (n - 1)` is taken. Nothing is interpolated, dropped or averaged. Tables show the median of 5 runs, with the lowest and highest run in brackets, in microseconds.
- **Samples per run:** about 20,000 at 10k/s, 200,000 at 100k/s, 2 million at 1M/s, and 1 million per thread at saturation (200,000 per thread for the linear scan).

## Latency

```bash
./build/latency_bench --benchmark_repetitions=5 --benchmark_out=run.json
python3 benchmarks/summarize.py run.json
```

The number after the benchmark name is the offered rate in requests/s, and 0 means saturation. One request is one release plus one acquire on 1,024 servers with about 10,240 leases held.

| benchmark | threads | ops/s | service p50 | service p99 | service p99.9 | response p99 |
|---|---|---|---|---|---|---|
| BM_ClockOverhead | 1 | 0 | - | - | - | 0.05 [0.05-0.06] |
| BM_PacedNoop/10000 | 1 | 0 | - | - | - | 2.80 [1.08-12.12] |
| BM_PacedNoop/10000 | 2 | 0 | - | - | - | 18.63 [0.15-73.28] |
| BM_PacedNoop/100000 | 2 | 0 | - | - | - | 21.18 [8.86-22.53] |
| BM_PacedNoop/10000 | 3 | 0 | - | - | - | 8.15 [3.19-27.19] |
| BM_Request<ResourceAllocator>/10000 | 1 | 9,972 | 0.32 [0.28-0.43] | 0.93 [0.85-1.30] | 2.64 [1.97-3.56] | 17.68 [3.37-783.10] |
| BM_Request<ResourceAllocator>/10000 | 2 | 9,956 | 0.60 [0.26-0.63] | 1.50 [0.71-3.92] | 4.25 [3.29-6.11] | 22.78 [4.23-231.14] |
| BM_Request<ResourceAllocator>/100000 | 2 | 99,510 | 0.46 [0.42-0.48] | 0.91 [0.75-0.99] | 4.21 [2.67-6.96] | 18.61 [15.01-24.25] |
| BM_Request<ResourceAllocator>/10000 | 3 | 9,957 | 0.56 [0.56-0.59] | 1.18 [1.10-1.30] | 1.96 [1.87-3.55] | 9.93 [2.19-19.04] |
| BM_Request<ResourceAllocator>/100000 | 3 | 99,576 | 0.50 [0.46-0.55] | 1.16 [0.93-3.09] | 4.91 [3.81-5.96] | 13.78 [11.52-153.84] |
| BM_Request<ResourceAllocator>/1000000 | 3 | 807,345 | 3.24 [3.00-3.25] | 11.55 [11.23-11.70] | 44.91 [40.65-48.41] | 515197.48 [410156.16-570398.06] |
| BM_Request<ResourceAllocator>/0 | 1 | 6,272,869 | 0.12 [0.11-0.16] | 0.21 [0.19-0.25] | 0.43 [0.40-0.47] | 0.21 [0.19-0.25] |
| BM_Request<ResourceAllocator>/0 | 2 | 930,637 | 2.40 [0.23-2.55] | 3.54 [3.30-3.65] | 27.59 [15.68-29.64] | 3.54 [3.30-3.65] |
| BM_Request<ResourceAllocator>/0 | 4 | 680,502 | 4.67 [4.56-4.79] | 19.93 [19.53-20.71] | 89.59 [79.34-107.72] | 19.93 [19.53-20.71] |
| BM_Request<ResourceAllocator>/0 | 8 | 695,547 | 4.51 [4.49-4.64] | 23.86 [23.15-25.11] | 2586.15 [2526.20-2638.09] | 23.86 [23.15-25.11] |
| BM_Request<LinearResourceAllocator>/0 | 1 | 1,125,095 | 0.77 [0.77-0.77] | 1.31 [1.25-1.49] | 11.49 [10.86-11.78] | 1.31 [1.25-1.49] |
| BM_Request<LinearResourceAllocator>/0 | 2 | 705,629 | 2.45 [2.32-2.94] | 11.30 [5.24-12.16] | 52.85 [37.58-63.27] | 11.30 [5.24-12.16] |
| BM_Request<LinearResourceAllocator>/0 | 4 | 625,605 | 4.80 [4.66-5.29] | 21.45 [20.95-24.16] | 181.03 [145.82-207.50] | 21.45 [20.95-24.16] |
| BM_SchedulerEndToEnd/10000 | 1 | 9,976 | - | - | - | 112.67 [78.55-128.22] |
| BM_SchedulerEndToEnd/100000 | 1 | 99,746 | - | - | - | 3329.87 [2131.89-5252.77] |

## Saturation without spinning

The same benchmark with a plain `std::mutex` lock:

```bash
cmake -S . -B build-nospin -DCMAKE_CXX_FLAGS=-DRALLOC_SPINS=0
cmake --build build-nospin --target latency_bench
./build-nospin/latency_bench --benchmark_filter='BM_Request<Res.*/0/' --benchmark_repetitions=5 --benchmark_out=nospin.json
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
