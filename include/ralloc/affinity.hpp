#pragma once
#include <atomic>
#include <cstddef>

#if defined(__linux__)
#include <sched.h>
#endif

namespace ralloc {

// Keeps the calling thread on one core until destroyed, then restores the old
// setting (threads inherit it, so leaving it behind would pin others too).
// Without a fixed core, the OS may move a thread and leave its cache behind.
// Linux only; does nothing elsewhere or if the core is not available.
class PinnedToCore {
public:
    explicit PinnedToCore([[maybe_unused]] int core) noexcept {
#if defined(__linux__)
        if (core < 0 || core >= CPU_SETSIZE || sched_getaffinity(0, sizeof(old_), &old_) != 0) return;
        cpu_set_t one;
        CPU_ZERO(&one);
        CPU_SET(static_cast<unsigned>(core), &one);
        pinned_ = sched_setaffinity(0, sizeof(one), &one) == 0;
#endif
    }
    ~PinnedToCore() {
#if defined(__linux__)
        if (pinned_) sched_setaffinity(0, sizeof(old_), &old_);
#endif
    }
    PinnedToCore(const PinnedToCore&) = delete;
    PinnedToCore& operator=(const PinnedToCore&) = delete;

private:
#if defined(__linux__)
    cpu_set_t old_{};
    bool pinned_{false};
#endif
};

// The core this thread runs on now. The answer may be out of date as soon as it
// is given, so use it only as a hint. Where the OS cannot say, each thread gets
// a fixed number of its own instead: 0 for the first that asks, then 1, ...
inline std::size_t current_core() noexcept {
#if defined(__linux__)
    if (const int core = sched_getcpu(); core >= 0) return static_cast<std::size_t>(core);
#endif
    static std::atomic<std::size_t> threads{0};
    thread_local const std::size_t number = threads.fetch_add(1);
    return number;
}

}  // namespace ralloc
