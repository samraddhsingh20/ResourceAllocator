// Who causes the slow requests: the allocator or the machine?
//
// Alternates two phases, on threads pinned to one core each:
//   machine    read the clock in a tight loop. Any gap between two readings is
//              time the thread was not running, whatever the code does.
//   allocator  one release plus one acquire per request, as fast as possible.
// For every allocator request over the limit, it also records whether the
// request waited for a lock. It then compares the number of slow requests with
// the number expected if the machine's stalls simply land on running requests.
//
//   ./tail_audit [threads=4] [runs=20] [limit_us=12]
#include <sys/resource.h>

#include <algorithm>
#include <barrier>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

#include "ralloc/affinity.hpp"
#include "ralloc/sharded_allocator.hpp"

using namespace ralloc;
static_assert(RALLOC_COUNT_STEPS);

namespace {

constexpr std::size_t kRequests = 1'000'000;  // per thread and run
constexpr std::size_t kServers = 1024;
constexpr std::size_t kInFlight = 10'240;

std::uint64_t now_ns() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

struct Result {
    std::vector<std::uint32_t> latency = std::vector<std::uint32_t>(kRequests);
    std::uint64_t slow{}, slow_that_waited{}, waits{}, busy_ns{};
    std::uint64_t stalls{}, stalled_ns{}, watched_ns{};
    long sleeps{}, faults{};
};

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

}  // namespace

int main(int argc, char** argv) {
    const std::size_t threads = argc > 1 ? std::strtoul(argv[1], nullptr, 10) : 4;
    const int runs = argc > 2 ? std::atoi(argv[2]) : 20;
    const std::uint64_t limit = (argc > 3 ? std::strtoul(argv[3], nullptr, 10) : 12) * 1000;
    if (threads == 0 || threads > std::thread::hardware_concurrency() || runs < 1) {
        std::fputs("threads must be between 1 and the number of cores\n", stderr);
        return 1;
    }

    std::vector<Result> results(threads);
    std::vector<std::uint32_t> all;
    std::vector<double> p99s, p999s, p9999s, maxima;
    std::uint64_t slow = 0, waited = 0, waits = 0, requests = 0;
    long sleeps = 0, faults = 0;
    double expected = 0;

    std::puts("run    p50    p99  p99.9 p99.99      max (us) | slow  waited | stalls/s");
    for (int run = 0; run < runs; ++run) {
        ShardedResourceAllocator allocator(kServers, 100);
        std::barrier sync(static_cast<std::ptrdiff_t>(threads));
        std::vector<std::thread> pool;
        for (std::size_t t = 0; t < threads; ++t) {
            pool.emplace_back([&, t] {
                const PinnedToCore pin(static_cast<int>(t));
                Result& r = results[t];
                r.slow = r.slow_that_waited = r.stalls = r.stalled_ns = 0;
                std::vector<ServerId> held(kInFlight / threads);
                for (auto& s : held) s = allocator.try_acquire(1).value();

                sync.arrive_and_wait();
                const std::uint64_t watch_start = now_ns();
                for (std::uint64_t last = watch_start; last - watch_start < 500'000'000;) {
                    const std::uint64_t now = now_ns();
                    if (now - last > limit) {
                        ++r.stalls;
                        r.stalled_ns += now - last;
                    }
                    last = now;
                }
                r.watched_ns = now_ns() - watch_start;

                sync.arrive_and_wait();
                rusage before{}, after{};
                getrusage(RUSAGE_THREAD, &before);
                const std::uint64_t waits_before = steps.lock_waits;
                std::uint64_t busy = 0;
                for (std::size_t i = 0, next = 0; i < kRequests; ++i) {
                    const std::uint64_t waits_then = steps.lock_waits;
                    const std::uint64_t start = now_ns();
                    if (!allocator.release(held[next], 1)) std::abort();
                    held[next] = allocator.try_acquire(1).value();
                    const std::uint64_t took = now_ns() - start;
                    if (++next == held.size()) next = 0;
                    r.latency[i] = static_cast<std::uint32_t>(std::min<std::uint64_t>(took, UINT32_MAX));
                    if (took > limit) {
                        ++r.slow;
                        if (steps.lock_waits != waits_then) ++r.slow_that_waited;
                    } else {
                        busy += took;
                    }
                }
                getrusage(RUSAGE_THREAD, &after);
                r.waits = steps.lock_waits - waits_before;
                r.busy_ns = busy;
                r.sleeps = after.ru_nvcsw - before.ru_nvcsw;
                r.faults = after.ru_minflt - before.ru_minflt + after.ru_majflt - before.ru_majflt;
            });
        }
        for (auto& t : pool) t.join();

        std::vector<std::uint32_t> samples;
        std::uint64_t run_slow = 0, run_waited = 0, stalls = 0, running = 0, busy = 0;
        for (const Result& r : results) {
            samples.insert(samples.end(), r.latency.begin(), r.latency.end());
            run_slow += r.slow;
            run_waited += r.slow_that_waited;
            waits += r.waits;
            stalls += r.stalls;
            running += r.watched_ns - r.stalled_ns;
            busy += r.busy_ns;
            sleeps += r.sleeps;
            faults += r.faults;
        }
        // Stalls per nanosecond of running time, times the time spent in requests.
        expected += static_cast<double>(stalls) / static_cast<double>(running) * static_cast<double>(busy);
        slow += run_slow;
        waited += run_waited;
        requests += samples.size();
        std::sort(samples.begin(), samples.end());
        const auto at = [](const std::vector<std::uint32_t>& v, double q) {
            return v[static_cast<std::size_t>(q * static_cast<double>(v.size() - 1))] / 1000.0;
        };
        p99s.push_back(at(samples, .99));
        p999s.push_back(at(samples, .999));
        p9999s.push_back(at(samples, .9999));
        maxima.push_back(at(samples, 1));
        std::printf("%3d %6.2f %6.2f %6.2f %6.2f %8.1f      | %5llu %6llu | %6.0f\n", run + 1, at(samples, .5),
                    p99s.back(), p999s.back(), p9999s.back(), maxima.back(), static_cast<unsigned long long>(run_slow),
                    static_cast<unsigned long long>(run_waited),
                    static_cast<double>(stalls) * 1e9 / static_cast<double>(running));
    }

    const auto line = [](const char* name, const std::vector<double>& v) {
        std::printf("%-7s median %8.2f  lowest %8.2f  highest %8.2f us\n", name, median(v),
                    *std::min_element(v.begin(), v.end()), *std::max_element(v.begin(), v.end()));
    };
    std::printf("\n%zu threads, %d runs, %llu requests\n", threads, runs, static_cast<unsigned long long>(requests));
    line("p99", p99s);
    line("p99.9", p999s);
    line("p99.99", p9999s);
    line("max", maxima);
    std::printf("requests that could block on a lock: %llu\n", static_cast<unsigned long long>(waits));
    std::printf("thread sleeps: %ld, page faults: %ld (both include the measuring code)\n", sleeps, faults);
    std::printf("requests over %llu us: %llu (%.4f%%), of which waited for a lock: %llu\n",
                static_cast<unsigned long long>(limit / 1000), static_cast<unsigned long long>(slow),
                100.0 * static_cast<double>(slow) / static_cast<double>(requests),
                static_cast<unsigned long long>(waited));
    std::printf("expected from the machine's own stalls: %.0f\n", expected);
}
