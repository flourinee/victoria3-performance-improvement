#pragma once
#include <atomic>
#include <cstdint>

namespace v3::cuda_market::ordered {
constexpr unsigned max_lanes=8;
constexpr unsigned max_candidates=128;
constexpr bool valid_depth(unsigned d) noexcept {
    return d==0 || d==8 || d==16 || d==32 || d==64;
}
constexpr bool valid_lanes(unsigned n) noexcept {
    return n==3 || n==4 || n==6 || n==8;
}

// Before dispatch, fill [0, initial). Each worker starting a candidate
// lends one credit to the next unissued slot, irrespective of start order.
// There is no wait and the cursor never controls the game's task assignment.
struct Horizon {
    unsigned size{},initial{};
    std::atomic<unsigned> assigned{};
    bool reset(unsigned count,unsigned depth) noexcept {
        assigned.store(0,std::memory_order_relaxed);
        size=initial=0;
        if(!count || count>max_candidates || !depth || !valid_depth(depth))return false;
        size=count;
        initial=count<depth ? count : depth;
        return true;
    }
    unsigned advance() noexcept {
        unsigned i=initial+assigned.fetch_add(1,std::memory_order_relaxed);
        return i<size ? i : size;
    }
};
} // namespace v3::cuda_market::ordered
