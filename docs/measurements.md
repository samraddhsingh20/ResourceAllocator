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

`BM_OwnerThread` is a rival design in which one extra thread owns the heap and the clients, 1 or 3 of them, hand it their requests. `BM_SchedulerEndToEnd/<rate>/1` has idle workers poll, `/0` has them sleep; its service time runs from the call to `submit` until the handler runs. For the others, the number after the benchmark name is the offered rate in requests/s, and 0 means saturation. One request is one release plus one acquire on 1,024 servers with about 10,240 leases held.

| benchmark | threads | ops/s | service p50 | service p99 | service p99.9 | response p99 |
|---|---|---|---|---|---|---|
| BM_ClockOverhead | 1 | 0 | - | - | - | 0.05 [0.05-0.05] |
| BM_PacedNoop/10000 | 1 | 0 | - | - | - | 2.32 [0.12-3.97] |
| BM_PacedNoop/10000 | 2 | 0 | - | - | - | 3.74 [0.11-19.17] |
| BM_PacedNoop/100000 | 2 | 0 | - | - | - | 12.00 [8.79-194.67] |
| BM_PacedNoop/10000 | 3 | 0 | - | - | - | 20.51 [9.73-1274.06] |
| BM_Request<ResourceAllocator>/10000 | 1 | 9,972 | 0.29 [0.26-0.33] | 0.75 [0.69-0.77] | 2.26 [1.80-26.85] | 21.87 [1.12-994.36] |
| BM_Request<ShardedResourceAllocator>/10000 | 1 | 9,971 | 0.37 [0.34-0.62] | 1.08 [0.94-1.71] | 3.86 [1.92-5.00] | 3.51 [1.13-18.28] |
| BM_Request<ResourceAllocator>/10000 | 2 | 9,964 | 0.49 [0.44-0.51] | 1.11 [1.06-25.53] | 3.25 [2.91-43.73] | 1.67 [1.30-30.86] |
| BM_Request<ShardedResourceAllocator>/10000 | 2 | 9,972 | 0.73 [0.70-0.78] | 1.58 [1.46-1.73] | 4.23 [3.35-4.62] | 2.47 [1.65-4.01] |
| BM_Request<ResourceAllocator>/100000 | 2 | 99,546 | 0.44 [0.43-0.45] | 1.01 [0.82-1.04] | 4.89 [3.13-31.02] | 19.87 [11.85-37.11] |
| BM_Request<ShardedResourceAllocator>/100000 | 2 | 99,697 | 0.55 [0.53-0.56] | 1.08 [1.07-1.12] | 5.61 [2.96-8.13] | 15.53 [7.62-24.43] |
| BM_Request<ResourceAllocator>/10000 | 3 | 9,963 | 0.48 [0.46-0.52] | 1.22 [1.05-1.30] | 3.15 [2.41-4.03] | 14.04 [6.14-148.96] |
| BM_Request<ShardedResourceAllocator>/10000 | 3 | 9,974 | 0.73 [0.69-0.81] | 1.71 [1.53-2.07] | 4.34 [3.93-16.31] | 17.40 [15.16-22.78] |
| BM_Request<ResourceAllocator>/100000 | 3 | 99,531 | 0.48 [0.45-0.49] | 1.05 [0.98-1.12] | 5.72 [3.82-12.51] | 25.45 [15.64-61.01] |
| BM_Request<ShardedResourceAllocator>/100000 | 3 | 99,720 | 0.52 [0.43-0.53] | 1.05 [1.03-1.09] | 6.96 [3.97-16.30] | 16.48 [12.36-553.26] |
| BM_Request<ResourceAllocator>/1000000 | 3 | 857,933 | 2.97 [2.90-3.01] | 10.15 [9.87-10.78] | 46.60 [40.57-48.61] | 390753.81 [370621.02-500259.49] |
| BM_Request<ShardedResourceAllocator>/1000000 | 3 | 997,103 | 0.52 [0.49-0.54] | 0.99 [0.96-1.04] | 6.47 [5.37-7.14] | 14.81 [14.44-348.96] |
| BM_Request<ShardedResourceAllocator>/2000000 | 3 | 1,994,224 | 0.50 [0.49-0.54] | 0.97 [0.95-0.98] | 5.89 [5.35-6.31] | 27.25 [18.02-29.99] |
| BM_Request<ResourceAllocator>/0 | 1 | 5,083,466 | 0.14 [0.13-0.19] | 0.29 [0.26-0.32] | 0.54 [0.50-2.03] | 0.29 [0.26-0.32] |
| BM_Request<ResourceAllocator>/0 | 2 | 1,070,496 | 1.96 [0.27-2.01] | 3.22 [2.14-5.20] | 27.51 [4.54-30.78] | 3.22 [2.14-5.20] |
| BM_Request<ResourceAllocator>/0 | 4 | 739,864 | 4.24 [3.93-4.54] | 18.60 [17.00-19.24] | 74.17 [64.03-77.88] | 18.60 [17.00-19.24] |
| BM_Request<ResourceAllocator>/0 | 8 | 762,445 | 4.23 [4.18-4.25] | 19.27 [18.60-21.91] | 2474.12 [2444.80-2506.19] | 19.27 [18.60-21.91] |
| BM_Request<ShardedLinearAllocator>/0 | 4 | 7,048,004 | 0.40 [0.38-0.44] | 0.80 [0.78-0.84] | 4.29 [3.97-5.61] | 0.80 [0.78-0.84] |
| BM_Request<ShardedResourceAllocator>/0 | 1 | 3,303,832 | 0.24 [0.24-0.24] | 0.33 [0.33-0.50] | 0.65 [0.58-3.37] | 0.33 [0.33-0.50] |
| BM_Request<ShardedResourceAllocator>/0 | 2 | 6,988,208 | 0.23 [0.23-0.44] | 0.32 [0.32-0.87] | 3.41 [0.55-5.72] | 0.32 [0.32-0.87] |
| BM_Request<ShardedResourceAllocator>/0 | 4 | 6,039,027 | 0.47 [0.46-0.49] | 1.00 [0.98-1.06] | 5.63 [5.13-5.84] | 1.00 [0.98-1.06] |
| BM_Request<ShardedResourceAllocator>/0 | 8 | 6,428,061 | 0.50 [0.48-0.50] | 1.04 [1.00-2.83] | 6.23 [5.30-6.45] | 1.04 [1.00-2.83] |
| BM_Request<LinearResourceAllocator>/0 | 1 | 880,528 | 0.98 [0.78-1.17] | 1.50 [1.42-1.59] | 14.71 [11.88-15.25] | 1.50 [1.42-1.59] |
| BM_Request<LinearResourceAllocator>/0 | 2 | 700,166 | 2.42 [1.66-2.57] | 6.81 [2.55-8.85] | 49.52 [25.33-57.33] | 6.81 [2.55-8.85] |
| BM_Request<LinearResourceAllocator>/0 | 4 | 563,622 | 3.83 [3.68-4.07] | 30.34 [25.62-36.38] | 384.09 [331.06-421.37] | 30.34 [25.62-36.38] |
| BM_OwnerThread | 1 | 2,158,406 | - | - | - | 0.65 [0.25-0.68] |
| BM_OwnerThread | 3 | 5,144,588 | - | - | - | 0.77 [0.62-0.81] |
| BM_SchedulerEndToEnd/10000/0 | 1 | 9,976 | 13.82 [13.51-14.06] | 46.95 [34.14-60.48] | 148.18 [133.28-155.04] | 51.56 [37.90-78.19] |
| BM_SchedulerEndToEnd/100000/0 | 1 | 99,746 | 10.90 [9.89-12.31] | 281.91 [183.10-291.77] | 662.18 [278.56-766.24] | 3616.32 [1763.64-4678.86] |
| BM_SchedulerEndToEnd/10000/1 | 1 | 9,976 | 1.15 [1.14-1.19] | 2.25 [1.88-5.08] | 6.72 [4.55-86.63] | 5.17 [3.19-17.41] |
| BM_SchedulerEndToEnd/100000/1 | 1 | 99,751 | 1.00 [0.92-1.01] | 4.41 [2.84-60.07] | 28.98 [18.75-521.66] | 14.00 [10.15-1266.40] |

## Tail audit: the allocator or the machine?

`tail_audit` first watches the clock in a tight loop for half a second on each core. Any gap over 12 µs is a stall of the machine, since the loop does nothing else. It then runs 1 million requests per thread and records, for each slow one, whether it waited for a lock. "Expected" is the measured stall rate times the time spent inside requests.

```bash
./build/tail_audit 4 20
```

```
run    p50    p99  p99.9 p99.99      max (us) | slow  waited | stalls/s
  1   0.43   0.98   5.24  23.73    914.4      |  2248      0 |   1087
  2   0.46   0.98   5.35  26.76   1726.7      |  2784      0 |   1152
  3   0.47   1.02   5.17  25.61    647.6      |  2421      0 |   1279
  4   0.49   1.03   5.07  22.35   2240.7      |  2613      0 |   1278
  5   0.48   1.11  10.05  26.46   3137.0      |  3440      0 |   1359
  6   0.49   0.99   6.19  32.75   1889.8      |  2590      0 |   1174
  7   0.44   0.98   4.88  22.59   2678.2      |  2139      0 |   1195
  8   0.47   0.97   4.90  23.71   1621.0      |  2347      0 |    954
  9   0.45   0.94   4.56  20.55    605.9      |  2195      0 |   1062
 10   0.47   0.96   5.09  28.46   1633.3      |  2316      0 |   1057
 11   0.45   0.96   5.41  27.37   1336.0      |  2343      0 |   1189
 12   0.44   0.94   4.78  25.70  12278.0      |  2496      0 |   1212
 13   0.42   0.94   4.79  22.63   1496.0      |  2267      0 |   1104
 14   0.41   0.95   4.66  18.57   1234.7      |  1514      0 |   1053
 15   0.45   0.98   5.44  25.36   2373.6      |  2194      0 |   1260
 16   0.41   0.91   3.90  18.65   1269.4      |  1503      0 |    929
 17   0.42   0.93   4.10  22.42   1259.5      |  1692      0 |    913
 18   0.41   0.91   4.07  22.03   1851.3      |  2213      0 |   1235
 19   0.42   0.95   4.71  31.97   2741.1      |  2473      0 |   1378
 20   0.43   0.94   3.90  21.96   1196.2      |  1754      0 |    996

4 threads, 20 runs, 80000000 requests
p99     median     0.96  lowest     0.91  highest     1.11 us
p99.9   median     4.90  lowest     3.90  highest    10.05 us
p99.99  median    23.73  lowest    18.57  highest    32.75 us
max     median  1633.30  lowest   605.86  highest 12278.05 us
requests that could block on a lock: 0
thread sleeps: 0, page faults: 0 (both include the measuring code)
requests over 12 us: 45542 (0.0569%), of which waited for a lock: 0
expected from the machine's own stalls: 43559
```

```bash
./build/tail_audit 1 5
```

```
run    p50    p99  p99.9 p99.99      max (us) | slow  waited | stalls/s
  1   0.21   0.33   0.58  25.62     91.9      |   252      0 |    880
  2   0.22   0.32   0.57  35.75    100.3      |   306      0 |   1709
  3   0.18   0.30   0.53  18.38    110.5      |   223      0 |   1003
  4   0.21   0.29   0.46  16.93    131.0      |   271      0 |   1301
  5   0.21   0.31   0.64  17.05    156.0      |   273      0 |   1137

1 threads, 5 runs, 5000000 requests
p99     median     0.31  lowest     0.29  highest     0.33 us
p99.9   median     0.57  lowest     0.46  highest     0.64 us
p99.99  median    18.38  lowest    16.93  highest    35.75 us
max     median   110.54  lowest    91.92  highest   156.02 us
requests that could block on a lock: 0
thread sleeps: 0, page faults: 0 (both include the measuring code)
requests over 12 us: 1325 (0.0265%), of which waited for a lock: 0
expected from the machine's own stalls: 1292
```

The binary counts steps, so its timings include that small extra cost.

## Quieter machines: GitHub's ARM and x86 runners

The `Measure` workflow runs the same programs on GitHub's hosted machines, which have 4 vCPUs each. They are also shared cloud machines, but their stalls are far rarer than on the VM above. GitHub picks the machine, so the processor can differ from run to run. This is [run 51685582356](https://github.com/samraddhsingh20/ResourceAllocator/actions/runs/51685582356) at commit 369f1ac, GCC 13.3.0.

### ARM Neoverse-V3

`tail_audit` with 1, 3 and 4 threads:

```
1 threads, 10 runs, 10000000 requests
p99     median     0.20  lowest     0.19  highest     0.21 us
p99.9   median     0.36  lowest     0.36  highest     0.37 us
p99.99  median     1.78  lowest     1.75  highest     2.13 us
max     median    13.62  lowest    10.62  highest   329.03 us
requests that could block on a lock: 0
thread sleeps: 0, page faults: 0 (both include the measuring code)
requests over 12 us: 12 (0.0001%), of which waited for a lock: 0
expected from the machine's own stalls: 4

3 threads, 10 runs, 30000000 requests
p99     median     0.66  lowest     0.66  highest     0.67 us
p99.9   median     0.78  lowest     0.76  highest     0.80 us
p99.99  median     2.45  lowest     2.42  highest     2.50 us
max     median   243.55  lowest    41.46  highest   324.04 us
requests that could block on a lock: 0
thread sleeps: 0, page faults: 0 (both include the measuring code)
requests over 12 us: 56 (0.0002%), of which waited for a lock: 0
expected from the machine's own stalls: 68

4 threads, 20 runs, 80000000 requests
p99     median     0.68  lowest     0.67  highest     0.68 us
p99.9   median     0.81  lowest     0.80  highest     0.82 us
p99.99  median     4.37  lowest     2.86  highest     8.25 us
max     median   503.80  lowest   166.18  highest  3012.83 us
requests that could block on a lock: 0
thread sleeps: 0, page faults: 0 (both include the measuring code)
requests over 12 us: 660 (0.0008%), of which waited for a lock: 0
expected from the machine's own stalls: 517
```

`latency_bench`:

| benchmark | threads | ops/s | service p50 | service p99 | service p99.9 | response p99 |
|---|---|---|---|---|---|---|
| BM_ClockOverhead | 1 | 0 | - | - | - | 0.03 [0.03-0.03] |
| BM_Request<ResourceAllocator>/10000 | 1 | 9,974 | 0.11 [0.11-0.12] | 0.14 [0.13-0.15] | 0.16 [0.16-0.24] | 0.15 [0.15-0.17] |
| BM_Request<ShardedResourceAllocator>/10000 | 1 | 9,973 | 0.14 [0.14-0.14] | 0.18 [0.18-0.18] | 0.21 [0.21-0.22] | 0.20 [0.20-0.20] |
| BM_Request<ResourceAllocator>/10000 | 2 | 9,970 | 0.26 [0.25-0.26] | 0.43 [0.36-0.44] | 0.52 [0.42-0.54] | 0.45 [0.38-0.47] |
| BM_Request<ShardedResourceAllocator>/10000 | 2 | 9,973 | 0.36 [0.35-0.37] | 0.63 [0.59-0.96] | 0.81 [0.68-1.83] | 0.65 [0.61-1.34] |
| BM_Request<ResourceAllocator>/100000 | 2 | 99,691 | 0.26 [0.25-0.26] | 0.40 [0.39-0.41] | 0.47 [0.46-0.51] | 0.42 [0.41-1.43] |
| BM_Request<ShardedResourceAllocator>/100000 | 2 | 99,715 | 0.36 [0.35-0.36] | 0.64 [0.64-0.64] | 0.71 [0.71-0.71] | 0.66 [0.66-0.67] |
| BM_Request<ResourceAllocator>/10000 | 3 | 9,971 | 0.28 [0.27-0.28] | 0.41 [0.40-0.41] | 0.50 [0.47-0.52] | 0.42 [0.41-0.43] |
| BM_Request<ShardedResourceAllocator>/10000 | 3 | 9,975 | 0.39 [0.39-0.40] | 0.64 [0.63-0.65] | 0.72 [0.72-0.75] | 0.66 [0.66-0.67] |
| BM_Request<ResourceAllocator>/100000 | 3 | 99,675 | 0.28 [0.28-0.40] | 0.49 [0.48-0.88] | 0.59 [0.56-1.37] | 0.52 [0.51-0.93] |
| BM_Request<ShardedResourceAllocator>/100000 | 3 | 99,729 | 0.38 [0.38-0.38] | 0.69 [0.68-0.69] | 0.74 [0.74-0.75] | 0.72 [0.70-0.72] |
| BM_Request<ResourceAllocator>/0 | 1 | 7,832,485 | 0.09 [0.09-0.10] | 0.26 [0.26-0.27] | 0.37 [0.36-0.39] | 0.26 [0.26-0.27] |
| BM_Request<ResourceAllocator>/0 | 2 | 2,830,211 | 0.66 [0.66-0.66] | 1.47 [1.47-1.48] | 2.30 [2.28-2.32] | 1.47 [1.47-1.48] |
| BM_Request<ResourceAllocator>/0 | 4 | 1,618,493 | 1.95 [1.84-1.98] | 9.13 [8.47-9.28] | 14.82 [13.96-15.14] | 9.13 [8.47-9.28] |
| BM_Request<ResourceAllocator>/0 | 8 | 1,508,202 | 2.16 [2.11-2.18] | 9.80 [8.60-9.85] | 113.60 [55.06-139.07] | 9.80 [8.60-9.85] |
| BM_Request<ShardedLinearAllocator>/0 | 4 | 10,242,410 | 0.33 [0.33-0.34] | 0.60 [0.59-0.60] | 0.73 [0.72-0.75] | 0.60 [0.59-0.60] |
| BM_Request<ShardedResourceAllocator>/0 | 1 | 5,889,764 | 0.13 [0.13-0.13] | 0.29 [0.28-0.29] | 0.41 [0.40-0.41] | 0.29 [0.28-0.29] |
| BM_Request<ShardedResourceAllocator>/0 | 2 | 5,239,882 | 0.33 [0.33-0.33] | 0.59 [0.59-0.59] | 0.71 [0.70-0.72] | 0.59 [0.59-0.59] |
| BM_Request<ShardedResourceAllocator>/0 | 4 | 9,631,960 | 0.34 [0.33-0.35] | 0.66 [0.64-0.66] | 0.82 [0.79-0.94] | 0.66 [0.64-0.66] |
| BM_Request<ShardedResourceAllocator>/0 | 8 | 10,942,830 | 0.36 [0.35-0.36] | 0.67 [0.67-0.68] | 0.82 [0.81-0.84] | 0.67 [0.67-0.68] |
| BM_Request<LinearResourceAllocator>/0 | 1 | 1,213,129 | 0.75 [0.75-0.75] | 0.89 [0.88-0.90] | 1.07 [1.06-1.07] | 0.89 [0.88-0.90] |
| BM_Request<LinearResourceAllocator>/0 | 2 | 1,101,178 | 0.94 [0.83-2.19] | 12.37 [5.35-14.21] | 56.77 [37.54-59.98] | 12.37 [5.35-14.21] |
| BM_Request<LinearResourceAllocator>/0 | 4 | 959,549 | 2.45 [2.39-2.52] | 43.63 [43.50-47.52] | 169.75 [167.77-174.98] | 43.63 [43.50-47.52] |
| BM_OwnerThread | 1 | 3,287,943 | - | - | - | 0.32 [0.30-0.35] |
| BM_OwnerThread | 3 | 8,098,159 | - | - | - | 0.54 [0.53-0.54] |
| BM_SchedulerEndToEnd/10000/0 | 1 | 9,976 | 6.91 [6.89-7.08] | 8.58 [8.27-8.75] | 52.21 [22.47-106.91] | 9.34 [8.91-10.14] |
| BM_SchedulerEndToEnd/100000/0 | 1 | 99,751 | 6.92 [6.87-7.13] | 8.48 [8.39-17.42] | 126.60 [23.77-183.49] | 8.63 [8.54-632.96] |
| BM_SchedulerEndToEnd/10000/1 | 1 | 9,976 | 0.73 [0.69-0.84] | 1.45 [1.42-1.50] | 1.54 [1.49-1.61] | 1.47 [1.44-1.52] |
| BM_SchedulerEndToEnd/100000/1 | 1 | 99,751 | 0.61 [0.61-0.61] | 1.37 [1.36-1.38] | 1.42 [1.42-1.43] | 1.39 [1.37-1.40] |

### AMD EPYC 9V74

`tail_audit` with 1, 3 and 4 threads:

```
1 threads, 10 runs, 10000000 requests
p99     median     0.15  lowest     0.15  highest     0.16 us
p99.9   median     0.18  lowest     0.18  highest     0.21 us
p99.99  median     6.20  lowest     6.13  highest     6.56 us
max     median    16.64  lowest    13.32  highest    34.40 us
requests that could block on a lock: 0
thread sleeps: 0, page faults: 0 (both include the measuring code)
requests over 12 us: 50 (0.0005%), of which waited for a lock: 0
expected from the machine's own stalls: 55

3 threads, 10 runs, 30000000 requests
p99     median     0.35  lowest     0.34  highest     0.35 us
p99.9   median     0.43  lowest     0.42  highest     0.44 us
p99.99  median     8.47  lowest     8.31  highest     8.74 us
max     median    78.77  lowest    38.42  highest   514.03 us
requests that could block on a lock: 0
thread sleeps: 0, page faults: 0 (both include the measuring code)
requests over 12 us: 287 (0.0010%), of which waited for a lock: 0
expected from the machine's own stalls: 195

4 threads, 20 runs, 80000000 requests
p99     median     0.36  lowest     0.35  highest     0.37 us
p99.9   median     0.45  lowest     0.43  highest     0.45 us
p99.99  median     8.96  lowest     8.73  highest     9.40 us
max     median   997.30  lowest   200.38  highest  3943.90 us
requests that could block on a lock: 0
thread sleeps: 0, page faults: 0 (both include the measuring code)
requests over 12 us: 2663 (0.0033%), of which waited for a lock: 0
expected from the machine's own stalls: 2495
```

`latency_bench`:

| benchmark | threads | ops/s | service p50 | service p99 | service p99.9 | response p99 |
|---|---|---|---|---|---|---|
| BM_ClockOverhead | 1 | 0 | - | - | - | 0.03 [0.03-0.03] |
| BM_Request<ResourceAllocator>/10000 | 1 | 9,973 | 0.11 [0.11-0.11] | 0.33 [0.32-0.33] | 0.45 [0.43-0.47] | 0.35 [0.34-0.35] |
| BM_Request<ShardedResourceAllocator>/10000 | 1 | 9,973 | 0.16 [0.16-0.16] | 0.52 [0.51-0.53] | 0.68 [0.66-0.70] | 0.54 [0.52-0.55] |
| BM_Request<ResourceAllocator>/10000 | 2 | 9,972 | 0.15 [0.15-0.15] | 0.41 [0.41-0.42] | 0.55 [0.53-0.56] | 0.43 [0.43-0.44] |
| BM_Request<ShardedResourceAllocator>/10000 | 2 | 9,975 | 0.20 [0.20-0.20] | 0.60 [0.59-0.61] | 0.80 [0.79-0.82] | 4.50 [0.60-8.68] |
| BM_Request<ResourceAllocator>/100000 | 2 | 99,706 | 0.14 [0.14-0.14] | 0.26 [0.25-0.26] | 0.39 [0.36-0.39] | 0.28 [0.27-3.55] |
| BM_Request<ShardedResourceAllocator>/100000 | 2 | 99,732 | 0.17 [0.17-0.17] | 0.33 [0.33-0.34] | 0.56 [0.55-0.57] | 6.33 [2.25-7.36] |
| BM_Request<ResourceAllocator>/10000 | 3 | 9,971 | 0.20 [0.19-0.20] | 0.45 [0.44-0.49] | 0.61 [0.57-0.65] | 0.48 [0.46-2.14] |
| BM_Request<ShardedResourceAllocator>/10000 | 3 | 9,976 | 0.26 [0.26-0.27] | 0.63 [0.62-0.65] | 0.83 [0.81-0.89] | 0.66 [0.64-2.64] |
| BM_Request<ResourceAllocator>/100000 | 3 | 99,682 | 0.18 [0.18-0.18] | 0.30 [0.30-0.31] | 0.44 [0.43-0.48] | 0.41 [0.39-6.59] |
| BM_Request<ShardedResourceAllocator>/100000 | 3 | 99,737 | 0.21 [0.21-0.21] | 0.41 [0.40-0.43] | 0.60 [0.59-8.50] | 0.56 [0.53-3.02] |
| BM_Request<ResourceAllocator>/0 | 1 | 11,670,017 | 0.06 [0.06-0.06] | 0.07 [0.07-0.08] | 0.11 [0.11-0.11] | 0.07 [0.07-0.08] |
| BM_Request<ResourceAllocator>/0 | 2 | 7,168,621 | 0.23 [0.22-0.23] | 0.45 [0.45-0.45] | 0.51 [0.50-0.51] | 0.45 [0.45-0.45] |
| BM_Request<ResourceAllocator>/0 | 4 | 3,213,652 | 0.86 [0.82-1.24] | 4.88 [4.81-5.22] | 11.96 [11.62-12.15] | 4.88 [4.81-5.22] |
| BM_Request<ResourceAllocator>/0 | 8 | 2,557,389 | 1.22 [1.21-1.23] | 5.29 [5.26-5.30] | 22.77 [21.53-27.70] | 5.29 [5.26-5.30] |
| BM_Request<ShardedLinearAllocator>/0 | 4 | 15,032,597 | 0.21 [0.21-0.22] | 0.34 [0.34-0.35] | 0.42 [0.41-0.43] | 0.34 [0.34-0.35] |
| BM_Request<ShardedResourceAllocator>/0 | 1 | 6,510,816 | 0.13 [0.13-0.13] | 0.16 [0.16-0.16] | 0.19 [0.19-0.20] | 0.16 [0.16-0.16] |
| BM_Request<ShardedResourceAllocator>/0 | 2 | 10,428,047 | 0.16 [0.16-0.16] | 0.20 [0.20-0.20] | 0.24 [0.24-0.24] | 0.20 [0.20-0.20] |
| BM_Request<ShardedResourceAllocator>/0 | 4 | 15,565,125 | 0.20 [0.20-0.20] | 0.35 [0.35-0.36] | 0.43 [0.43-0.48] | 0.35 [0.35-0.36] |
| BM_Request<ShardedResourceAllocator>/0 | 8 | 16,985,831 | 0.21 [0.21-0.22] | 0.37 [0.36-0.37] | 0.45 [0.45-0.45] | 0.37 [0.36-0.37] |
| BM_Request<LinearResourceAllocator>/0 | 1 | 1,534,328 | 0.59 [0.59-0.59] | 0.60 [0.60-0.60] | 1.17 [1.06-1.23] | 0.60 [0.60-0.60] |
| BM_Request<LinearResourceAllocator>/0 | 2 | 949,278 | 1.99 [1.99-1.99] | 2.03 [2.02-2.06] | 10.66 [10.46-11.25] | 2.03 [2.02-2.06] |
| BM_Request<LinearResourceAllocator>/0 | 4 | 887,466 | 2.06 [2.02-2.10] | 13.29 [12.64-13.38] | 412.93 [396.53-420.58] | 13.29 [12.64-13.38] |
| BM_OwnerThread | 1 | 5,740,895 | - | - | - | 0.17 [0.17-0.17] |
| BM_OwnerThread | 3 | 12,450,676 | - | - | - | 0.26 [0.26-0.52] |
| BM_SchedulerEndToEnd/10000/0 | 1 | 9,976 | 8.48 [8.45-8.49] | 11.14 [11.06-60.47] | 108.24 [18.59-233.83] | 12.29 [11.19-121.33] |
| BM_SchedulerEndToEnd/100000/0 | 1 | 99,751 | 7.99 [7.97-8.04] | 14.29 [10.06-15.05] | 23.40 [19.45-43.95] | 17.16 [17.01-17.67] |
| BM_SchedulerEndToEnd/10000/1 | 1 | 9,976 | 0.35 [0.35-0.35] | 0.57 [0.56-0.57] | 0.91 [0.82-1.68] | 0.73 [0.68-1.03] |
| BM_SchedulerEndToEnd/100000/1 | 1 | 99,751 | 0.33 [0.33-0.33] | 0.47 [0.47-0.49] | 0.72 [0.71-7.68] | 1.18 [0.96-3.58] |

## Before and after shards were tied to cores

One candidate shard used to be random like the other. Now it comes from the slice of the shards that belongs to the core the thread runs on. Both versions were run alternately, 12 times each, swapping which went first. Medians in microseconds, with the lowest and highest run.

| Threads | Version | Requests/s | p50 | p99 | p99.9 |
|---:|---|---:|---:|---:|---:|
| 1 | before | 3.82M | 0.20 | 0.32 [0.27-3.52] | 0.71 [0.38-4.09] |
| 1 | after | 3.80M | 0.20 | 0.31 [0.26-3.44] | 0.68 [0.44-4.03] |
| 2 | before | 3.17M | 0.54 | 1.03 [0.96-4.04] | 6.24 [4.67-10.31] |
| 2 | after | 3.43M | 0.41 | 0.90 [0.82-3.79] | 5.06 [3.84-7.12] |
| 4 | before | 4.59M | 0.70 | 1.22 [1.13-4.16] | 12.01 [9.62-18.94] |
| 4 | after | 5.81M | 0.49 | 0.99 [0.90-1.20] | 6.89 [4.62-8.03] |
| 8 | before | 4.99M | 0.68 | 1.23 [1.09-4.10] | 11.73 [6.40-18.06] |
| 8 | after | 6.33M | 0.51 | 1.04 [0.94-4.04] | 7.00 [4.90-8.86] |

With one thread the result depends on the session: in two earlier ones the new version was about 15% slower (4.61M against 3.94M requests/s, and 4.73M against 4.06M).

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

The gain at 1,024 servers on other machines, measured on 30 December 2026:

| Machine | Heap | Linear scan | Gain |
|---|---:|---:|---:|
| Intel Xeon 6975P (GitHub runner) | 53 ns | 296 ns | 5.6x |
| Intel Xeon (cloud VM) | 56 ns | 300 ns | 5.4x |
| ARM Neoverse (GitHub runner) | 49 ns | 708 ns | 14x |

## Balance

`BM_PeakLoad` in `latency_bench`: one thread, 10,240 one-unit leases on 1,024 servers, so a perfect spread is 10 per server. Each step releases a random lease and takes a new one. The highest load on any server is read every 1,000 steps, 2,000 times per run.

| Allocator | Mean peak | Worst peak |
|---|---:|---:|
| `ResourceAllocator` | 10 | 10 |
| `ShardedResourceAllocator`, 64 shards | 12.04 | 13 |

The means of the 5 sharded runs were 12.03 to 12.04. All runs release leases in the same random order, so this is one scenario repeated and not five independent ones. Before shards were tied to cores, the peak was 11.
