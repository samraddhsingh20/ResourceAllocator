#pragma once
#include <cstdint>

namespace ralloc {

// A unit of work waiting for a server. Plain data, so copying it never
// allocates. A smaller `priority` value is more urgent.
struct Task {
    std::uint64_t id{};
    std::uint64_t submit_ns{};  // steady_clock time, stamped by the submitter
    std::uint32_t priority{};
    std::uint32_t cost{1};      // capacity units this task holds while running
};

struct ByPriority {
    [[nodiscard]] constexpr bool operator()(const Task& a, const Task& b) const noexcept {
        return a.priority < b.priority;
    }
};

}  // namespace ralloc
