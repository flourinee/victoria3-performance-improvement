#pragma once

#include "market_sample.hpp"

namespace v3::cuda_market {
#ifdef __CUDACC__
#define V3_BATCH_HD __host__ __device__
#else
#define V3_BATCH_HD
#endif

// All products go through the engine-compatible fixed-point primitives.
// Only the two weight arrays are private to the evaluating thread.
template<class Rows>
V3_BATCH_HD inline Result evaluate_rows(const Rows& q) noexcept {
    using namespace market;
    I before[max_rows], after[max_rows];
    U sum0 = 0, sum1 = 0;
    if (q.count > max_rows) return {};
    for (unsigned j = 0; j < q.count; ++j) {
        const auto& row = q.rows[j];
        const I t = (!row.state && q.divisor) ? 0 : fixed_div_100k(row.state, q.divisor);
        const U diff = U(row.original) - U(t);
        const I p = price_product(I(diff), row.price);
        const I next = row.delta ? price_product(I(diff + U(row.delta)), row.price) : p;
        before[j] = p > 0 ? p : 0;
        after[j] = next > 0 ? next : 0;
        sum0 += U(before[j]);
        sum1 += U(after[j]);
    }
    Result out{0, 0, 0, 0, I(sum0), I(sum1)};
    if (I(sum0) <= 0 || I(sum1) <= 0) return out;
    for (unsigned j = 0; j < q.count; ++j) {
        const auto& row = q.rows[j];
        const I lo = fixed_mul_100k(row.weight, row.minimum);
        const I hi = fixed_mul_100k(row.weight, row.maximum);
        const I first = before[j] ? fixed_mul_100k(fixed_div_100k(before[j], I(sum0)), row.weight) : 0;
        const I x = clamp_exact(first, lo, hi);
        I y = x;
        if (sum0 != sum1 || before[j] != after[j]) {
            const I second = after[j] ? fixed_mul_100k(fixed_div_100k(after[j], I(sum1)), row.weight) : 0;
            y = clamp_exact(second, lo, hi);
        }
        out.sum_orig_clamped = I(U(out.sum_orig_clamped) + U(x));
        out.sum_new_clamped = I(U(out.sum_new_clamped) + U(y));
        if (row.target) {
            out.target_orig_clamped = I(U(out.target_orig_clamped) + U(x));
            out.target_new_clamped = I(U(out.target_new_clamped) + U(y));
        }
    }
    return out;
}
V3_BATCH_HD inline Result evaluate(const Request& q) noexcept { return evaluate_rows(q); }
#undef V3_BATCH_HD
} // namespace v3::cuda_market
