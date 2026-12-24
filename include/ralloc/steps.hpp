#pragma once
#include <cstdint>

// Build with -DRALLOC_COUNT_STEPS=1 to count the work each operation does.
// Off by default, when `count` compiles to nothing.
#ifndef RALLOC_COUNT_STEPS
#define RALLOC_COUNT_STEPS 0
#endif

namespace ralloc {

struct Steps {
    std::uint64_t heap_writes{};    // nodes written by a sift
    std::uint64_t lock_attempts{};  // try_lock calls on a shard
    std::uint64_t lock_waits{};     // times an operation could block on a shard
    std::uint64_t cas_retries{};    // releases that raced on one server
};

#if RALLOC_COUNT_STEPS
inline thread_local Steps steps;
inline void count(std::uint64_t Steps::* counter) noexcept { ++(steps.*counter); }
#else
inline void count(std::uint64_t Steps::*) noexcept {}
#endif

}  // namespace ralloc
