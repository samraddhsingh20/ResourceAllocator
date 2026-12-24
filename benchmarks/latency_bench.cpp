// Per-operation latency percentiles.
//
// Google Benchmark's own "Time" column is an average (and with N threads it is
// wall time divided by the operations of all threads, which is inverse
// throughput, not latency). A percentile needs every individual sample, so
// these benchmarks time each operation, pool the samples of all threads, and
// report p50/p99/p99.9/max as counters. All latencies are in nanoseconds and
// include the cost of reading the clock (see BM_ClockOverhead).
#include <benchmark/benchmark.h>

#if defined(__linux__)
#include <sched.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "ralloc/resource_allocator.hpp"
#include "ralloc/scheduler.hpp"
#include "ralloc/sharded_allocator.hpp"

using namespace ralloc;

namespace {

constexpr int kMaxThreads = 64;
constexpr std::size_t kServers = 1024;
constexpr std::size_t kInFlight = 10'240;  // leases held at every moment

std::uint64_t now_ns() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

// One sample buffer per thread, so that recording never causes contention.
std::vector<std::uint64_t> samples[kMaxThreads];   // response time
std::vector<std::uint64_t> services[kMaxThreads];  // service time

void report(benchmark::State& state, std::vector<std::uint64_t>& all, const std::string& prefix = "") {
    if (all.empty()) return;
    std::sort(all.begin(), all.end());
    const auto at = [&](double q) {
        return static_cast<double>(all[static_cast<std::size_t>(q * static_cast<double>(all.size() - 1))]);
    };
    state.counters[prefix + "p50_ns"] = at(0.50);
    state.counters[prefix + "p99_ns"] = at(0.99);
    state.counters[prefix + "p99.9_ns"] = at(0.999);
    state.counters[prefix + "max_ns"] = at(1.0);
}

// Call after the timing loop. Google Benchmark holds every thread at a barrier
// when the loop ends, so all buffers are complete by then.
void pool_and_report(benchmark::State& state, const std::vector<std::uint64_t> (&buffers)[kMaxThreads],
                     const std::string& prefix = "") {
    if (state.thread_index() != 0) return;
    std::vector<std::uint64_t> all;
    for (int t = 0; t < state.threads(); ++t) all.insert(all.end(), buffers[t].begin(), buffers[t].end());
    report(state, all, prefix);
}

// Gives each thread its own core for the length of a run, so that the OS does
// not move or stack threads. Does nothing with more threads than cores, or
// outside Linux. The old mask must be restored: thread 0 is the main thread,
// and every thread started later would inherit its pinning.
class PinThread {
public:
    explicit PinThread([[maybe_unused]] const benchmark::State& state) {
#if defined(__linux__)
        if (state.threads() > static_cast<int>(std::thread::hardware_concurrency())) return;
        if (sched_getaffinity(0, sizeof(old_), &old_) != 0) return;
        cpu_set_t one;
        CPU_ZERO(&one);
        CPU_SET(static_cast<unsigned>(state.thread_index()), &one);
        pinned_ = sched_setaffinity(0, sizeof(one), &one) == 0;
#endif
    }
    ~PinThread() {
#if defined(__linux__)
        if (pinned_) sched_setaffinity(0, sizeof(old_), &old_);
#endif
    }
    PinThread(const PinThread&) = delete;
    PinThread& operator=(const PinThread&) = delete;

#if defined(__linux__)
private:
    cpu_set_t old_{};
    bool pinned_{false};
#endif
};

struct Leases {
    std::vector<ServerId> ring;
    std::size_t next{0};
};

void check(benchmark::State& state, bool ok) {
    if (!ok) state.SkipWithError("allocator refused a valid request");
}

}  // namespace

static void BM_ClockOverhead(benchmark::State& state) {
    samples[0].clear();
    samples[0].reserve(static_cast<std::size_t>(state.max_iterations));
    for (auto _ : state) {
        const auto start = now_ns();
        samples[0].push_back(now_ns() - start);
    }
    pool_and_report(state, samples);
}
BENCHMARK(BM_ClockOverhead)->Iterations(1'000'000);

// Control experiment: the paced loop of BM_Request with no allocator in it.
// Whatever tail shows up here belongs to the machine, not to our code.
static void BM_PacedNoop(benchmark::State& state) {
    const auto threads = static_cast<std::uint64_t>(state.threads());
    const auto self = static_cast<std::uint64_t>(state.thread_index());
    const std::uint64_t gap = 1'000'000'000ull * threads / static_cast<std::uint64_t>(state.range(0));
    const PinThread pin(state);
    auto& out = samples[self];
    out.clear();
    out.reserve(static_cast<std::size_t>(state.max_iterations));
    std::uint64_t due = 0;
    for (auto _ : state) {
        if (due == 0) due = now_ns() + 5'000'000 + gap * self / threads;
        while (now_ns() < due) {
        }
        out.push_back(now_ns() - due);
        due += gap;
    }
    pool_and_report(state, samples);
}
BENCHMARK(BM_PacedNoop)->Arg(10'000)->Threads(1)->Iterations(20'000)->UseRealTime();
BENCHMARK(BM_PacedNoop)->Arg(10'000)->Threads(2)->Iterations(10'000)->UseRealTime();
BENCHMARK(BM_PacedNoop)->Arg(100'000)->Threads(2)->Iterations(100'000)->UseRealTime();
BENCHMARK(BM_PacedNoop)->Arg(10'000)->Threads(3)->Iterations(6'666)->UseRealTime();

// One request = release the oldest lease, then acquire a new one, so exactly
// kInFlight leases are outstanding whenever no request is executing.
//
// range(0) is the total offered rate in requests per second, 0 meaning "as
// fast as possible". Two latencies are reported:
//   svc_*  service time:  from the call into the allocator to its return
//   (bare) response time: from the moment the request was *due*
// They are equal at saturation. At a fixed rate they differ whenever a thread
// falls behind schedule. Quoting only service time would hide the wait of every
// request queued behind a stall (coordinated omission), so both are shown.
template <class Allocator>
static void BM_Request(benchmark::State& state) {
    static Allocator* allocator = nullptr;
    const auto threads = static_cast<std::size_t>(state.threads());
    const auto self = static_cast<std::size_t>(state.thread_index());
    const std::size_t held = kInFlight / threads;
    const PinThread pin(state);

    // Thread 0 builds the allocator before the start barrier. The others may
    // not touch it until the loop starts, so leases are taken on the first pass.
    if (self == 0) allocator = new Allocator(kServers, 100);
    Leases leases;
    leases.ring.reserve(held);
    auto& out = samples[self];
    out.clear();
    out.reserve(static_cast<std::size_t>(state.max_iterations));
    auto& service = services[self];
    service.clear();
    service.reserve(static_cast<std::size_t>(state.max_iterations));

    const auto rate = static_cast<std::uint64_t>(state.range(0));
    const std::uint64_t gap = rate ? 1'000'000'000ull * threads / rate : 0;
    std::uint64_t due = 0;

    for (auto _ : state) {
        if (leases.ring.empty()) {  // first pass: fill up to the in-flight target
            while (leases.ring.size() < held) {
                const auto server = allocator->try_acquire(1);
                if (!server) break;
                leases.ring.push_back(*server);
            }
            check(state, leases.ring.size() == held);
            due = gap ? now_ns() + 5'000'000 + gap * self / threads : 0;  // staggered start
            continue;
        }
        std::uint64_t start = now_ns();
        while (start < due) start = now_ns();
        const std::uint64_t arrived = gap ? due : start;
        due += gap;
        ServerId& slot = leases.ring[leases.next];
        if (++leases.next == held) leases.next = 0;
        const bool released = allocator->release(slot, 1);
        const auto server = allocator->try_acquire(1);
        const std::uint64_t end = now_ns();
        out.push_back(end - arrived);
        service.push_back(end - start);
        if (!released || !server) {
            check(state, false);
            break;
        }
        slot = *server;
    }

    state.SetItemsProcessed(state.iterations());
    pool_and_report(state, samples);
    pool_and_report(state, services, "svc_");
    if (self == 0) {
        delete allocator;
        allocator = nullptr;
    }
}

// Fixed offered load. Iterations are per thread: about two seconds each.
#define PACED(rate, threads)                 \
    PACED_ONE(ResourceAllocator, rate, threads); \
    PACED_ONE(ShardedResourceAllocator, rate, threads)
#define PACED_ONE(allocator, rate, threads) \
    BENCHMARK(BM_Request<allocator>)->Arg(rate)->Threads(threads)->Iterations(2 * (rate) / (threads))->UseRealTime()
PACED(10'000, 1);
PACED(10'000, 2);
PACED(100'000, 2);
PACED(10'000, 3);
PACED(100'000, 3);
PACED(1'000'000, 3);
PACED_ONE(ShardedResourceAllocator, 2'000'000, 3);

// Saturation: every thread issues its next request at once.
BENCHMARK(BM_Request<ResourceAllocator>)->Arg(0)->ThreadRange(1, 8)->Iterations(1'000'000)->UseRealTime();
BENCHMARK(BM_Request<ShardedLinearAllocator>)->Arg(0)->Threads(4)->Iterations(1'000'000)->UseRealTime();
BENCHMARK(BM_Request<ShardedResourceAllocator>)->Arg(0)->ThreadRange(1, 8)->Iterations(1'000'000)->UseRealTime();
BENCHMARK(BM_Request<LinearResourceAllocator>)->Arg(0)->ThreadRange(1, 4)->Iterations(200'000)->UseRealTime();

// Submit to completion through the queue, a worker wake-up, the allocator and
// an empty handler. Shows what the operating system adds around the allocator.
// range(1) is 1 when idle workers poll instead of sleeping.
static void BM_SchedulerEndToEnd(benchmark::State& state) {
    const auto rate = static_cast<std::uint64_t>(state.range(0));
    const std::uint64_t gap = 1'000'000'000ull / rate;
    std::vector<std::uint64_t> done(static_cast<std::size_t>(state.max_iterations));
    std::uint64_t id = 0;
    {
        Scheduler scheduler({.workers = 2, .servers = kServers, .idle_spins = state.range(1) ? ~std::uint64_t{0} : 0},
                            [&](const Task& t, ServerId) { done[t.id] = now_ns() - t.submit_ns; });
        std::uint64_t due = now_ns() + 5'000'000;
        for (auto _ : state) {
            while (now_ns() < due) {
            }
            if (!scheduler.submit({.id = id, .submit_ns = due, .priority = static_cast<std::uint32_t>(id % 8)})) {
                state.SkipWithError("queue full");
                break;
            }
            ++id;
            due += gap;
        }
        scheduler.shutdown();
    }
    done.resize(id);
    state.SetItemsProcessed(state.iterations());
    report(state, done);
}
BENCHMARK(BM_SchedulerEndToEnd)->Args({10'000, 0})->Iterations(20'000)->UseRealTime();
BENCHMARK(BM_SchedulerEndToEnd)->Args({100'000, 0})->Iterations(200'000)->UseRealTime();
BENCHMARK(BM_SchedulerEndToEnd)->Args({10'000, 1})->Iterations(20'000)->UseRealTime();
BENCHMARK(BM_SchedulerEndToEnd)->Args({100'000, 1})->Iterations(200'000)->UseRealTime();

// How evenly is load spread? One thread, 10,240 leases over 1,024 servers, so a
// perfect spread is 10 per server. Each step releases a random lease and takes
// a new one. Reports the average, over the run, of the highest server load.
template <class Allocator>
static void BM_PeakLoad(benchmark::State& state) {
    Allocator allocator(kServers, 100);
    std::vector<ServerId> leases(kInFlight);
    bool ok = true;
    const auto take = [&](ServerId& slot) {
        const auto server = allocator.try_acquire(1);
        ok &= server.has_value();
        slot = server.value_or(0);
    };
    for (auto& slot : leases) take(slot);
    std::mt19937 rng(7);
    double total = 0, worst = 0;
    std::int64_t looks = 0;
    for (auto _ : state) {
        for (int i = 0; i < 1000; ++i) {
            ServerId& slot = leases[rng() % leases.size()];
            ok &= allocator.release(slot, 1);
            take(slot);
        }
        Load peak = 0;
        for (ServerId s = 0; s < kServers; ++s) peak = std::max(peak, allocator.load(s));
        total += static_cast<double>(peak);
        worst = std::max(worst, static_cast<double>(peak));
        ++looks;
    }
    check(state, ok);
    state.counters["mean_peak"] = total / static_cast<double>(looks);
    state.counters["worst_peak"] = worst;
}
BENCHMARK(BM_PeakLoad<ResourceAllocator>)->Iterations(2000);
BENCHMARK(BM_PeakLoad<ShardedResourceAllocator>)->Iterations(2000);
