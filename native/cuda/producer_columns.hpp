#pragma once
#include "../economy/market_delta_fast.hpp"
#include <cstdint>

namespace v3::producer_columns {
using I = std::int64_t;
using U = std::uint64_t;
enum Lane : unsigned { Orders, StateMerge, Potential, Lanes };
#ifdef __CUDACC__
#define COLUMN_HD __host__ __device__
#else
#define COLUMN_HD
#endif
COLUMN_HD inline I evaluate(unsigned lane,I x,I y) noexcept {
    return lane==StateMerge ? I(U(x)+U(y)) : market_delta_fast::fixed_mul_100k(x,y);
}
#undef COLUMN_HD
} // namespace v3::producer_columns

#ifndef __CUDACC__
#include <atomic>
#include <memory>
#include <algorithm>

namespace v3::producer_columns {
// Producers claim disjoint logical ranges. Publication occurs once per group
// after the original consumer returned. Only the controller advances tail.
template<unsigned Capacity>
struct Ring {
    static_assert(Capacity && (Capacity & (Capacity-1))==0);
    static constexpr unsigned mask=Capacity-1;
    struct Entry { std::atomic<unsigned> count{}; I expected{}; };
    I* x{};
    I* y{};
    Entry meta[Capacity]{};
    alignas(64) std::atomic<U> head{};
    alignas(64) std::atomic<U> tail{};
    std::atomic<U> dropped{},cancelled{};
    static constexpr unsigned invalid=1u<<31;
    void bind(I* storage) noexcept { x=storage;y=x+Capacity; }
    bool reserve(unsigned n,U& pos) noexcept {
        if(!n || !x || n>Capacity)return false;
        pos=head.load(std::memory_order_relaxed);
        for(;;){
            const U out=tail.load(std::memory_order_acquire);
            if(pos<out){pos=head.load(std::memory_order_relaxed);continue;}
            if(pos-out>Capacity-n){dropped+=n;return false;}
            if(head.compare_exchange_weak(pos,pos+n,std::memory_order_relaxed))return true;
        }
    }
    void publish(U pos,unsigned n) noexcept {
        meta[pos&mask].count.store(n,std::memory_order_release);
    }
    void cancel(U pos,unsigned n) noexcept {
        cancelled+=n;
        publish(pos,n|invalid);
    }
    bool skip() noexcept {
        const auto pos=tail.load(std::memory_order_relaxed);
        auto& item=meta[pos&mask];
        const unsigned n=item.count.load(std::memory_order_acquire);
        if(!(n&invalid))return false;
        item.count.store(0,std::memory_order_relaxed);
        tail.store(pos+(n&~invalid),std::memory_order_release);
        return true;
    }
    // Return only a complete prefix. Never split a reservation on release.
    unsigned available(unsigned limit,U end) const noexcept {
        const U pos=tail.load(std::memory_order_relaxed);
        unsigned n=0;
        while(pos+n<end){
            unsigned k=meta[(pos+n)&mask].count.load(std::memory_order_acquire);
            if(!k || k>limit-n)break;
            n+=k;
        }
        return n;
    }
    void release(unsigned n) noexcept {
        const auto start=tail.load(std::memory_order_relaxed);
        for(unsigned i=0;i<n;){
            auto& item=meta[(start+i)&mask];
            i+=item.count.exchange(0,std::memory_order_relaxed);
        }
        tail.store(start+n,std::memory_order_release);
    }
};
} // namespace v3::producer_columns
#endif
