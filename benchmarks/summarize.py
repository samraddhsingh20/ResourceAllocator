"""Condense repeated latency_bench runs into one line per benchmark.

  ./latency_bench --benchmark_repetitions=5 --benchmark_out=run.json
  python3 benchmarks/summarize.py run.json

Prints microseconds as median [min-max] over the repetitions.
"""
import json
import statistics
import sys

runs = {}
for b in json.load(open(sys.argv[1]))["benchmarks"]:
    if b["run_type"] == "iteration" and "p99_ns" in b:
        runs.setdefault((b["name"].split("/iterations")[0], b["threads"]), []).append(b)


def cell(rows, key):
    values = [r[key] / 1000 for r in rows if key in r]
    if not values:
        return "-"
    return f"{statistics.median(values):.2f} [{min(values):.2f}-{max(values):.2f}]"


print("| benchmark | threads | ops/s | service p50 | service p99 | service p99.9 | response p99 |")
print("|---|---|---|---|---|---|---|")
for (name, threads), rows in runs.items():
    rate = statistics.median(r.get("items_per_second", 0) for r in rows)
    cells = [cell(rows, k) for k in ("svc_p50_ns", "svc_p99_ns", "svc_p99.9_ns", "p99_ns")]
    print(f"| {name} | {threads} | {rate:,.0f} | " + " | ".join(cells) + " |")
