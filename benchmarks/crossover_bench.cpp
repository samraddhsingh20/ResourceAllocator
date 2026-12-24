// Heap against linear scan, one thread, no lock: what does the data structure
// itself cost, and from how many servers does the heap win?
//
// One iteration is one release plus one acquire on a pool in steady state.
#include <benchmark/benchmark.h>

#include <cstdint>
#include <random>
#include <vector>

#include "ralloc/load_index.hpp"

using namespace ralloc;

template <class Index>
static void BM_ReleaseThenAcquire(benchmark::State& state) {
    const auto n = static_cast<std::size_t>(state.range(0));
    std::mt19937 rng(7);
    Index index(n);
    for (std::size_t i = 0; i < n; ++i) index.set_load(static_cast<ServerId>(i), 50 + rng() % 50);

    // Drawn in advance so the random generator is not part of the measurement.
    std::vector<ServerId> victims(1 << 16);
    for (auto& v : victims) v = static_cast<ServerId>(rng() % n);

    std::size_t i = 0;
    for (auto _ : state) {
        const ServerId victim = victims[i++ & (victims.size() - 1)];
        const Load load = index.load(victim);
        if (load > 0) index.set_load(victim, load - 1);
        ServerId best = index.least_loaded();
        index.set_load(best, index.load(best) + 1);
        benchmark::DoNotOptimize(best);
    }
    state.SetComplexityN(state.range(0));
}

BENCHMARK(BM_ReleaseThenAcquire<HeapLoadIndex>)->RangeMultiplier(2)->Range(2, 1 << 16)->Complexity(benchmark::oLogN);
BENCHMARK(BM_ReleaseThenAcquire<LinearLoadIndex>)->RangeMultiplier(2)->Range(2, 1 << 16)->Complexity(benchmark::oN);
