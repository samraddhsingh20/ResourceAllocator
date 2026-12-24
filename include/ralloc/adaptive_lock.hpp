#pragma once
#include <mutex>
#include <thread>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

// Lock attempts before sleeping. 0 gives a plain std::mutex lock, which is how
// the benefit of spinning is measured.
#ifndef RALLOC_SPINS
#define RALLOC_SPINS 100
#endif

namespace ralloc {

inline void cpu_relax() noexcept {
#if defined(__x86_64__) || defined(_M_X64)
    _mm_pause();
#elif defined(__aarch64__)
    asm volatile("isb");  // on many ARM cores `yield` returns at once; isb really waits
#else
    std::this_thread::yield();
#endif
}

// Locks a std::mutex, retrying briefly before letting the kernel suspend us.
//
// The critical sections here last a fraction of a microsecond, while sleeping
// on a mutex and being woken again costs tens of microseconds. So the holder
// has usually finished before a sleep would even have begun. The retry count
// is bounded: if the holder was itself descheduled, spinning only burns CPU,
// and blocking is the right answer.
[[nodiscard]] inline std::unique_lock<std::mutex> lock_adaptive(std::mutex& mutex) {
    for (int i = 0; i < RALLOC_SPINS; ++i) {
        if (mutex.try_lock()) return {mutex, std::adopt_lock};
        cpu_relax();
    }
    return std::unique_lock(mutex);
}

}  // namespace ralloc
