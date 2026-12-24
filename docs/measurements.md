# Measurements

Every number quoted in the README comes from this page.

- **Date:** 24 December 2026
- **Machine:** shared cloud VM, 4 vCPUs of an Intel Xeon at 2.1 GHz (48 KiB L1d and 2 MiB L2 per core), Linux 6.18
- **Compiler:** GCC 13.3.0, CMake Release build (`-O3`), no `-march=native`
- **Isolation:** `BM_Request`, `BM_PacedNoop` and `BM_SchedulerEndToEnd` pin each thread to its own core when there are enough cores. The cores are not isolated, and other tenants share the host. Nothing else of ours was running.
- **Percentiles:** every request is timed with `steady_clock`. The samples of all threads in a run are pooled and sorted, and the value at rank `q * (n - 1)` is taken. Nothing is interpolated, dropped or averaged. Tables show the median of 5 runs, with the lowest and highest run in brackets, in microseconds.
- **Samples per run:** about 20,000 at 10k/s, 200,000 at 100k/s, 2 million at 1M/s, 4 million at 2M/s (sharded only), and 1 million per thread at saturation (200,000 per thread for the linear scan).

## Latency

```bash
./build/latency_bench --benchmark_repetitions=5 --benchmark_out=run.json
python3 benchmarks/summarize.py run.json
```

`BM_SchedulerEndToEnd/<rate>/1` has idle workers poll, `/0` has them sleep; its service time runs from the call to `submit` until the handler runs. For the others, the number after the benchmark name is the offered rate in requests/s, and 0 means saturation. One request is one release plus one acquire on 1,024 servers with about 10,240 leases held.

| benchmark | threads | ops/s | service p50 | service p99 | service p99.9 | response p99 |
|---|---|---|---|---|---|---|
| BM_ClockOverhead | 1 | 0 | - | - | - | 0.04 [0.04-0.05] |
| BM_PacedNoop/10000 | 1 | 0 | - | - | - | 3.11 [0.12-11.60] |
| BM_PacedNoop/10000 | 2 | 0 | - | - | - | 4.91 [0.99-26.63] |
| BM_PacedNoop/100000 | 2 | 0 | - | - | - | 13.21 [4.27-14.48] |
| BM_PacedNoop/10000 | 3 | 0 | - | - | - | 17.79 [0.53-47.64] |
| BM_Request<ResourceAllocator>/10000 | 1 | 9,970 | 0.32 [0.32-0.38] | 0.60 [0.57-3.17] | 1.85 [1.06-3.82] | 0.66 [0.62-15.35] |
| BM_Request<ShardedResourceAllocator>/10000 | 1 | 9,972 | 0.36 [0.35-0.36] | 0.97 [0.82-4.32] | 3.56 [1.45-5.94] | 1.06 [0.90-4.43] |
| BM_Request<ResourceAllocator>/10000 | 2 | 9,960 | 0.58 [0.56-0.62] | 1.30 [1.26-3.96] | 3.91 [3.55-9.68] | 4.01 [1.94-14.98] |
| BM_Request<ShardedResourceAllocator>/10000 | 2 | 9,971 | 0.75 [0.72-0.80] | 1.81 [1.45-7.96] | 5.43 [4.67-26.47] | 3.30 [1.87-117.14] |
| BM_Request<ResourceAllocator>/100000 | 2 | 99,537 | 0.56 [0.50-0.60] | 1.54 [1.25-2.32] | 6.70 [4.83-9.61] | 18.89 [10.84-22.76] |
| BM_Request<ShardedResourceAllocator>/100000 | 2 | 99,684 | 0.66 [0.61-0.69] | 1.61 [1.54-1.72] | 8.08 [4.45-10.25] | 19.74 [13.95-29.21] |
| BM_Request<ResourceAllocator>/10000 | 3 | 9,955 | 0.73 [0.61-0.79] | 2.43 [1.31-19.23] | 11.74 [4.16-37.72] | 6.46 [4.57-27.86] |
| BM_Request<ShardedResourceAllocator>/10000 | 3 | 9,973 | 0.78 [0.73-0.83] | 1.58 [1.53-2.29] | 5.21 [4.03-14.25] | 13.45 [8.66-19.44] |
| BM_Request<ResourceAllocator>/100000 | 3 | 99,560 | 0.55 [0.53-1.39] | 1.22 [1.02-3.03] | 15.33 [5.37-17.51] | 12.97 [11.09-16.65] |
| BM_Request<ShardedResourceAllocator>/100000 | 3 | 99,704 | 0.64 [0.55-0.67] | 1.18 [1.15-1.27] | 9.49 [4.60-16.25] | 12.54 [10.29-14.10] |
| BM_Request<ResourceAllocator>/1000000 | 3 | 897,990 | 2.86 [2.38-2.95] | 9.81 [9.00-10.64] | 36.70 [29.03-45.64] | 355090.33 [132879.02-385532.68] |
| BM_Request<ShardedResourceAllocator>/1000000 | 3 | 996,972 | 0.62 [0.54-0.67] | 1.07 [0.98-1.15] | 7.85 [6.82-10.85] | 22.50 [17.77-40.05] |
| BM_Request<ShardedResourceAllocator>/2000000 | 3 | 1,993,990 | 0.61 [0.52-0.65] | 1.04 [0.98-1.09] | 6.76 [5.30-8.41] | 21.12 [17.48-67.12] |
| BM_Request<ResourceAllocator>/0 | 1 | 5,440,949 | 0.13 [0.12-0.18] | 0.30 [0.22-0.31] | 0.53 [0.43-0.63] | 0.30 [0.22-0.31] |
| BM_Request<ResourceAllocator>/0 | 2 | 1,116,085 | 1.84 [0.27-1.90] | 3.01 [2.25-3.13] | 23.85 [4.85-28.39] | 3.01 [2.25-3.13] |
| BM_Request<ResourceAllocator>/0 | 4 | 798,253 | 4.01 [3.83-4.18] | 16.75 [16.52-17.43] | 58.49 [54.36-62.20] | 16.75 [16.52-17.43] |
| BM_Request<ResourceAllocator>/0 | 8 | 789,863 | 4.04 [3.99-4.09] | 18.70 [18.45-19.34] | 2204.76 [2155.49-2252.62] | 18.70 [18.45-19.34] |
| BM_Request<ShardedLinearAllocator>/0 | 4 | 5,538,474 | 0.57 [0.55-0.58] | 1.03 [0.95-1.06] | 6.42 [5.16-8.04] | 1.03 [0.95-1.06] |
| BM_Request<ShardedResourceAllocator>/0 | 1 | 4,464,752 | 0.17 [0.17-0.20] | 0.30 [0.28-0.32] | 0.57 [0.54-3.00] | 0.30 [0.28-0.32] |
| BM_Request<ShardedResourceAllocator>/0 | 2 | 3,064,464 | 0.56 [0.51-0.57] | 1.07 [1.04-1.18] | 7.74 [6.04-9.54] | 1.07 [1.04-1.18] |
| BM_Request<ShardedResourceAllocator>/0 | 4 | 4,898,374 | 0.68 [0.64-0.76] | 1.17 [1.13-1.28] | 8.61 [7.92-13.38] | 1.17 [1.13-1.28] |
| BM_Request<ShardedResourceAllocator>/0 | 8 | 4,906,203 | 0.71 [0.64-0.72] | 1.23 [1.16-3.10] | 13.22 [6.88-13.97] | 1.23 [1.16-3.10] |
| BM_Request<LinearResourceAllocator>/0 | 1 | 1,000,218 | 0.78 [0.77-0.96] | 1.29 [1.14-1.41] | 12.08 [10.28-15.38] | 1.29 [1.14-1.41] |
| BM_Request<LinearResourceAllocator>/0 | 2 | 581,792 | 2.88 [2.68-3.09] | 13.27 [7.62-16.56] | 68.16 [49.54-69.67] | 13.27 [7.62-16.56] |
| BM_Request<LinearResourceAllocator>/0 | 4 | 522,735 | 5.23 [5.15-5.64] | 27.38 [26.04-29.98] | 216.45 [200.09-249.76] | 27.38 [26.04-29.98] |
| BM_SchedulerEndToEnd/10000/0 | 1 | 9,976 | 14.32 [13.97-15.52] | 90.63 [55.49-110.09] | 177.51 [157.94-210.07] | 146.36 [66.94-1569.49] |
| BM_SchedulerEndToEnd/100000/0 | 1 | 99,733 | 10.55 [8.41-11.61] | 204.21 [170.36-402.73] | 353.23 [259.80-686.76] | 2883.04 [1596.93-4690.11] |
| BM_SchedulerEndToEnd/10000/1 | 1 | 9,976 | 1.05 [0.66-1.10] | 1.84 [1.27-2.04] | 4.48 [4.11-9.68] | 3.53 [1.46-7.53] |
| BM_SchedulerEndToEnd/100000/1 | 1 | 99,751 | 0.94 [0.56-0.97] | 2.05 [1.35-2.62] | 13.21 [5.18-152.36] | 10.16 [6.78-15.78] |

## Tail audit: the allocator or the machine?

`tail_audit` first watches the clock in a tight loop for half a second on each core. Any gap over 12 µs is a stall of the machine, since the loop does nothing else. It then runs 1 million requests per thread and records, for each slow one, whether it waited for a lock. "Expected" is the measured stall rate times the time spent inside requests.

```bash
./build/tail_audit 4 20
```

```
run    p50    p99  p99.9 p99.99      max (us) | slow  waited | stalls/s
  1   0.59   1.07   6.08  26.61   2723.4      |  3071      0 |   1270
  2   0.62   1.13   7.37  27.16   1559.5      |  3177      0 |   1077
  3   0.65   1.18   8.25  29.73   1563.9      |  3234      0 |   1089
  4   0.64   1.18   7.69  30.25   2453.1      |  3444      0 |   1206
  5   0.62   1.17   9.18  37.81   2906.2      |  3653      0 |   1310
  6   0.61   1.16   6.68  26.03   5725.0      |  3005      0 |   1215
  7   0.62   1.17   7.95  28.65   2218.9      |  3216      0 |   1316
  8   0.62   1.15   9.88  41.05   2260.8      |  3493      0 |   1204
  9   0.61   1.16   7.33  28.60    607.8      |  2909      0 |   1132
 10   0.63   1.17   8.15  31.89   1652.0      |  3421      0 |   1269
 11   0.62   1.16   8.45  34.99   1524.1      |  3281      0 |   1230
 12   0.55   1.07   4.97  18.16   2384.4      |  1851      0 |   1002
 13   0.57   1.12   5.34  19.00   1411.3      |  2391      0 |    872
 14   0.56   1.07   5.18  19.62   2820.9      |  1980      0 |    927
 15   0.58   1.11   6.96  27.61   3092.2      |  2816      0 |    939
 16   0.56   1.05   5.42  21.87   1414.8      |  2490      0 |   1172
 17   0.54   1.05   4.59  20.86   4327.3      |  2188      0 |    936
 18   0.58   1.08   7.38  24.75   1225.6      |  2709      0 |    947
 19   0.59   1.10   6.72  26.04   1278.2      |  2885      0 |   1083
 20   0.62   1.12   7.05  30.14   1529.3      |  3183      0 |    970

4 threads, 20 runs, 80000000 requests
p99     median     1.13  lowest     1.05  highest     1.18 us
p99.9   median     7.33  lowest     4.59  highest     9.88 us
p99.99  median    27.61  lowest    18.16  highest    41.05 us
max     median  2218.89  lowest   607.79  highest  5725.02 us
requests that could block on a lock: 0
thread sleeps: 0, page faults: 0 (both include the measuring code)
requests over 12 us: 58397 (0.0730%), of which waited for a lock: 0
expected from the machine's own stalls: 54577
```

```bash
./build/tail_audit 1 5
```

```
run    p50    p99  p99.9 p99.99      max (us) | slow  waited | stalls/s
  1   0.19   0.40   0.89  25.45    146.6      |   260      0 |   1305
  2   0.16   0.22   0.38  12.28     99.0      |   117      0 |   1034
  3   0.21   0.29   0.52  17.00    279.7      |   279      0 |   1228
  4   0.20   0.33   0.55  19.81    230.0      |   281      0 |   1384
  5   0.16   0.26   0.47  12.59     73.2      |   116      0 |    611

1 threads, 5 runs, 5000000 requests
p99     median     0.29  lowest     0.22  highest     0.40 us
p99.9   median     0.52  lowest     0.38  highest     0.89 us
p99.99  median    17.00  lowest    12.28  highest    25.45 us
max     median   146.63  lowest    73.21  highest   279.74 us
requests that could block on a lock: 0
thread sleeps: 0, page faults: 0 (both include the measuring code)
requests over 12 us: 1053 (0.0211%), of which waited for a lock: 0
expected from the machine's own stalls: 1081
```

The binary counts steps, so its timings include that small extra cost.

## Before and after lock waiting was removed

The sharded allocator at commit 2381ca2, which could sleep on a busy shard, against the version that cannot. The two builds were run alternately, 8 times each with 2 repetitions, because the load on the host changes over time. Medians in microseconds, with the lowest and highest of 16 runs.

| Threads | Version | Requests/s | p50 | p99 | p99.9 |
|---:|---|---:|---:|---:|---:|
| 4 | before | 4.82M | 0.65 | 1.30 [1.24-1.39] | 13.73 [11.39-17.15] |
| 4 | after | 4.76M | 0.69 | 1.20 [1.07-1.32] | 9.66 [6.15-15.48] |
| 8 | before | 4.92M | 0.62 | 1.31 [1.24-1.71] | 20.61 [17.05-26.77] |
| 8 | after | 5.16M | 0.68 | 1.18 [1.11-1.35] | 10.50 [7.01-14.50] |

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
