#pragma once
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

}  // namespace ralloc
