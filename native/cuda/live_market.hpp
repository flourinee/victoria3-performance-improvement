#pragma once
#include "../economy/market_delta_fast.hpp"
#include <cstdint>

namespace v3::cuda_market::live {
void start(const unsigned char* role) noexcept;
void report() noexcept;
struct Trial {
    market_delta_fast::NeedDeltaOut prediction;
    std::uint64_t generation;
    bool check;
};
bool try_compute(Trial& trial, market_delta_fast::NeedDeltaOut* out,
                 const unsigned char* good, const unsigned char* need,
                 const unsigned char* delta, const unsigned char* orig,
                 const unsigned char* state, const unsigned char* mgr,
                 std::int64_t divisor) noexcept;
void verify(const Trial& trial, const market_delta_fast::NeedDeltaOut& cpu) noexcept;
}
