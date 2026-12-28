#pragma once
#include "market_resident.hpp"
#include <cstddef>

namespace v3::cuda_market::live {
#ifdef __CUDACC__
#define V3_BASIS_HD __host__ __device__
#else
#define V3_BASIS_HD
#endif

// Immutable values only. Neither a template address nor a truncated hash
// can identify a market. Keep all bytes of the active prefix initialized.
struct Fixed {
    I original, state, weight, minimum, maximum, price, order;
};
struct Key {
    I divisor;
    U count;
    Fixed rows[max_rows];

    size_t bytes() const noexcept { return offsetof(Key,rows)+size_t(count)*sizeof(Fixed); }
    bool matches(const Key& other) const noexcept {
        return count && count<=max_rows && count==other.count &&
               !std::memcmp(this,&other,bytes());
    }
    // A projection is sufficient for distribution. Never use it for equality.
    U hash() const noexcept {
        U h = 0x9e3779b97f4a7c15ULL ^ U(divisor) ^ (count<<32);
        for (unsigned j=0; j<count; ++j) {
            const auto& r = rows[j];
            h = (h ^ (U(r.original) + (U(r.state)<<19) + (U(r.price)<<43) + U(r.weight) + U(r.order)*37))
                * 0x9e3779b97f4a7c15ULL;
        }
        h = (h ^ (h>>30)) * 0xbf58476d1ce4e5b9ULL;
        return h ^ (h>>32);
    }
};
struct Changes {
    unsigned target, changed;
    I delta[max_rows];
};
struct Probe {
    Key key;
    Changes changes;

    void begin(I divisor, unsigned count) noexcept {
        key.divisor=divisor;
        key.count=count;
        changes.target=changes.changed=0;
    }
    void put(unsigned j, const Row& r) noexcept {
        key.rows[j]={r.original,r.state,r.weight,r.minimum,r.maximum,r.price,0};
        if(r.target) changes.target |= 1u<<j;
        if(r.delta) changes.changed |= 1u<<j;
        changes.delta[j]=r.delta;
    }
    void include_orders() noexcept {
        for(unsigned j=0;j<key.count;j++)key.rows[j].order=changes.delta[j];
    }
    bool from_request(const Request& q) noexcept {
        if (!valid(q)) return false;
        begin(q.divisor,q.count);
        for(unsigned j=0;j<q.count;j++) put(j,q.rows[j]);
        return true;
    }
};
// The packet is a dense array of n headers followed by all active rows.
// Offsets count rows, not bytes. No native pointers cross the device boundary.
struct PacketHeader { I divisor; unsigned first, count; };
struct Totals { U sum, total, next_sum, next_total; };
struct Pair { I clamped, next; };
struct KeyView { I divisor; unsigned count; const Fixed* rows; };
static_assert(sizeof(PacketHeader)==16 && sizeof(Totals)==32 && sizeof(Pair)==16);

struct Basis {
    struct Value {
        U diff;
        I low, high, weight, clamped, next;
    };
    U sum, total, next_sum, next_total;
    Value rows[max_rows];

    // Fixed-point operations are shared with the shipping CPU implementation.
    template<class Input>
    V3_BASIS_HD void prepare(const Input& key) noexcept {
        using namespace market;
        sum=total=next_sum=next_total=0;
        for(unsigned j=0;j<key.count;++j) {
            const Fixed& r=key.rows[j];
            auto& v=rows[j];
            // The measured divisor 200000 reduces to truncation by two only
            // inside the original safe-product branch. Keep every other path.
            const I term=(key.divisor==200000 && U(r.state)+kDivSafeBias<=kDivSafeSpan)
                ? r.state/2 : fixed_div_100k(r.state,key.divisor);
            v.diff=U(r.original)-U(term);
            v.low=fixed_mul_100k(r.weight,r.minimum);
            v.high=fixed_mul_100k(r.weight,r.maximum);
            const I p=price_product(I(v.diff),std::int16_t(r.price));
            v.weight=p>0?p:0;
            v.clamped=0;
            sum+=U(v.weight);
            const I next=r.order?price_product(I(v.diff+U(r.order)),std::int16_t(r.price)):p;
            v.next=next>0?next:0;
            next_sum+=U(v.next);
        }
        if(I(sum)<=0) return;
        for(unsigned j=0;j<key.count;++j) {
            auto& v=rows[j];
            const I scaled=v.weight?fixed_mul_100k(fixed_div_100k(v.weight,I(sum)),key.rows[j].weight):0;
            v.clamped=clamp_exact(scaled,v.low,v.high);
            total+=U(v.clamped);
            if (I(next_sum)<=0) { v.next=0;continue; }
            if (sum==next_sum && v.next==v.weight) v.next=v.clamped;
            else {
                const I changed=v.next?fixed_mul_100k(fixed_div_100k(v.next,I(next_sum)),key.rows[j].weight):0;
                v.next=clamp_exact(changed,v.low,v.high);
            }
            next_total+=U(v.next);
        }
    }
    bool same_orders(const Basis& b, unsigned count) const noexcept {
        if(sum!=b.sum || total!=b.total || next_sum!=b.next_sum || next_total!=b.next_total)
            return false;
        for(unsigned i=0;i<count;i++)
            if(rows[i].clamped!=b.rows[i].clamped || rows[i].next!=b.rows[i].next) return false;
        return true;
    }
    // With the order vector in the key, the GPU owns both normalizations.
    // Only the current target mask is reduced in the synchronous callback.
    Result select(unsigned targets) const noexcept {
        Result out{0,0,0,0,I(sum),I(next_sum)};
        if(I(sum)<=0 || I(next_sum)<=0) return out;
        U a=0,b=0;
        for(unsigned bits=targets;bits;bits&=bits-1) {
            const auto& v=rows[std::countr_zero(bits)];
            a+=U(v.clamped); b+=U(v.next);
        }
        return {I(a),I(b),I(total),I(next_total),I(sum),I(next_sum)};
    }
    // In device code the compact resident key needs only weight and price.
    template<class Source>
    V3_BASIS_HD Result finish(const Source& key,const Changes& change) const noexcept {
        using namespace market;
        U next=sum;
        I replacements[max_rows];
        for(unsigned bits=change.changed;bits;bits&=bits-1) {
#ifdef __CUDA_ARCH__
            const unsigned j=unsigned(__ffs(int(bits))-1);
#else
            const unsigned j=std::countr_zero(bits);
#endif
            const auto& v=rows[j];
            I p=price_product(I(v.diff+U(change.delta[j])),std::int16_t(key.rows[j].price));
            replacements[j]=p>0?p:0;
            next+=U(replacements[j])-U(v.weight);
        }
        Result out{0,0,0,0,I(sum),I(next)};
        if(I(sum)<=0 || I(next)<=0)return out;
        U target=0;
        for(unsigned bits=change.target;bits;bits&=bits-1)
#ifdef __CUDA_ARCH__
            target+=U(rows[__ffs(int(bits))-1].clamped);
#else
            target+=U(rows[std::countr_zero(bits)].clamped);
#endif
        out.target_orig_clamped=I(target);
        out.sum_orig_clamped=I(total);
        if (!change.changed) {
            out.target_new_clamped=I(target);
            out.sum_new_clamped=I(total);
            return out;
        }
        U new_total=0,new_target=0;
        for(unsigned j=0;j<key.count;j++) {
            const auto& v=rows[j];
            const I w=(change.changed & (1u<<j))?replacements[j]:v.weight;
            const I result=(next==sum && w==v.weight)?v.clamped:
                clamp_exact(w?fixed_mul_100k(fixed_div_100k(w,I(next)),key.rows[j].weight):0,
                            v.low,v.high);
            new_total+=U(result);
            if(change.target & (1u<<j))new_target+=U(result);
        }
        out.target_new_clamped=I(new_target);
        out.sum_new_clamped=I(new_total);
        return out;
    }
};
static_assert(sizeof(Key)==912 && sizeof(Fixed)==56 && sizeof(Basis)==800);
static_assert(std::is_trivially_copyable_v<Key> && std::is_trivially_copyable_v<Basis>);
#undef V3_BASIS_HD
} // namespace v3::cuda_market::live
