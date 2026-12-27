#pragma once
#include "market_batch.hpp"
#include <bit>

namespace v3::cuda_market {
#ifdef __CUDACC__
#define V3_ROW_HD __host__ __device__
#else
#define V3_ROW_HD
#endif

// A slot represents one immutable input (including ordering, divisor, target
// mask and limits). Only order deltas may change in its lifetime.
struct ResidentRow {
    U difference;
    I weight, low, high, current;
    std::int16_t price;
    std::uint16_t target;
};
struct Resident {
    ResidentRow row[max_rows];
    U original_sum, original_total, original_target, current_sum;
    unsigned count;

    V3_ROW_HD static I contribution(const ResidentRow& r, I w, I sum) noexcept {
        using namespace market;
        return clamp_exact(w ? fixed_mul_100k(fixed_div_100k(w, sum), r.weight) : 0,
                           r.low, r.high);
    }
    V3_ROW_HD static I price(const ResidentRow& r, I delta) noexcept {
        I p = market::price_product(I(r.difference + U(delta)), r.price);
        return p > 0 ? p : 0;
    }

    // Prepare once on the CPU. A nonpositive initial *new* sum must not
    // erase the original clamped totals: later edits can make it positive.
    bool bind(const Request& q) noexcept {
        using namespace market;
        count = 0;
        if (!valid(q)) return false;
        count = q.count;
        original_sum = current_sum = original_total = original_target = 0;
        for (unsigned j = 0; j < count; ++j) {
            auto& r = row[j];
            const auto& v = q.rows[j];
            r.difference = U(v.original) - U(fixed_div_100k(v.state, q.divisor));
            r.price = v.price;
            r.weight = v.weight;
            r.low = fixed_mul_100k(v.weight, v.minimum);
            r.high = fixed_mul_100k(v.weight, v.maximum);
            r.target = v.target;
            r.current = price(r, v.delta);
            current_sum += U(r.current);
            original_sum += U(price(r, 0));
        }
        if (I(original_sum) > 0) for (unsigned j = 0; j < count; ++j) {
            const auto& r = row[j];
            const I x = contribution(r, price(r, 0), I(original_sum));
            original_total += U(x);
            if (r.target) original_target += U(x);
        }
        return true;
    }

    // Values are absolute replacement deltas in increasing row order.
    // The caller validates the bitmask against this slot before dispatch.
    V3_ROW_HD Result apply(unsigned mask, const I* values) noexcept {
        U sum = current_sum;
        for (unsigned j = 0; j < count; ++j) {
            if (!(mask & (1u << j))) continue;
            auto& r = row[j];
            const I next = price(r, *values++);
            sum += U(next) - U(r.current);
            r.current = next;
        }
        current_sum = sum;
        Result out{0,0,0,0,I(original_sum),I(sum)};
        if (I(original_sum) <= 0 || I(sum) <= 0) return out;
        U total = 0, target = 0;
        // A denominator change affects even the rows that weren't edited.
        for (unsigned j = 0; j < count; ++j) {
            const auto& r = row[j];
            const I x = contribution(r, r.current, I(sum));
            total += U(x);
            if (r.target) target += U(x);
        }
        out.target_orig_clamped = I(original_target);
        out.sum_orig_clamped = I(original_total);
        out.target_new_clamped = I(target);
        out.sum_new_clamped = I(total);
        return out;
    }
};
#undef V3_ROW_HD

struct Edit {
    unsigned slot, offset, mask;
};
static_assert(sizeof(Edit) == 12 && max_rows == 16);

// A sorted, unique write set prevents concurrent writes to one resident slot.
// No allocation and no O(n) lookup through unchanged requests. Both queues
// consume slices of this same list; IDs below split belong to the device.
struct Journal {
    Edit* edits;
    I* values;
    const unsigned* widths;
    unsigned capacity, split;
    U epoch;
    unsigned size = 0, used = 0, device = 0, device_values = 0;
    bool ok = true;

    bool append(unsigned slot, unsigned mask, const I* source, unsigned n) noexcept {
        if (!ok || !epoch || !edits || !values || !widths || !source ||
            capacity > max_calls || split > capacity || slot >= capacity ||
            (size && edits[size-1].slot >= slot) || !mask || widths[slot] > max_rows ||
            (mask >> widths[slot]) || n != unsigned(std::popcount(mask))) {
            ok = false;
            return false;
        }
        edits[size++] = {slot, used, mask};
        for (unsigned k = 0; k < n; ++k) values[used++] = source[k];
        if (slot < split) {
            device = size;
            device_values = used;
        }
        return true;
    }
};
} // namespace v3::cuda_market
