#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include "producer_window.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::producer_window {
namespace {
using Scale = Byte* (WINAPI*)(Byte*, I);
using Price = I* (WINAPI*)(const Byte*, I*, const Byte*, const Byte*, const Byte*);
using Market = I* (WINAPI*)(I*, const Byte*, const Byte*, const Byte*, const Byte*, const Byte*);
Scale scale{};
Price price{};
Market market{};
Byte* image{};
I frequency{};
bool check_values{};
thread_local Probe probe{};
struct Group {
    std::uintptr_t key;
    unsigned count;
};
thread_local Group* active{};
using Counter = std::atomic<unsigned long long>;
Counter total_candidates{}, max_candidates{}, empty_groups{};
Counter produced{}, invalid{}, overwritten{}, goods{}, peak_goods{}, changed{}, not_paired{};
Counter price_calls{}, market_calls{}, unpaired_market{}, market_changed{}, leaves{}, peak_leaves{};

void maximum(Counter& c, U v) noexcept {
    auto old = c.load(std::memory_order_relaxed);
    while (old < v && !c.compare_exchange_weak(old, v, std::memory_order_relaxed)) {}
}
I now() noexcept {
    LARGE_INTEGER q{};
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}
bool solo() noexcept { return !__atomic_load_n(image + 0x5c9d578, __ATOMIC_ACQUIRE); }
struct Delay {
    Counter n{}, lt10{}, lt100{}, longer{}, ticks{}, maximum_ticks{};
    void add(I t) noexcept {
        if (t < 0) { ++invalid; return; }
        const auto us = double(t)*1e6 / double(frequency);
        ++n;
        ticks += U(t);
        maximum(maximum_ticks,U(t));
        if (us < 10) ++lt10;
        else if (us < 100) ++lt100;
        else ++longer;
    }
    double mean() const noexcept {
        return n.load() ? double(ticks.load())*1e6 / frequency / n.load() : 0;
    }
};
Delay before_price, before_market;

// 0xc873a0 scales the temporary map at rbp+0xf0. The preceding map
// at rbp+0x140 is a different input. Do not match unrelated producers.
Byte* WINAPI on_scale(Byte* map, I factor) {
    const auto ret = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    Byte* result = scale(map,factor);
    if (ret != reinterpret_cast<std::uintptr_t>(image + 0xc873a5)) return result;
    if (!solo()) { probe.stage = Probe::idle; return result; }
    ++produced;
    if (probe.stage == Probe::produced) ++overwritten;
    // Caller frame confirmed by the site and 0xc873c0 signatures. It uses
    // rbp+0x240 as the goods vector and rbp+0x24c as its element count.
    // Its stack map starts at rbp+0xf0. Never retain the vector pointer.
    const auto width = map ? market_delta_fast::load_pod<unsigned>(map + (0x24c-0xf0)) : 0;
    if (result != map || !probe.publish(map,session_reset::generation(),check_values,width)) {
        probe.stage = Probe::idle;
        ++invalid;
        return result;
    }
    total_candidates += width;
    maximum(max_candidates,width);
    if (!width) ++empty_groups;
    if (check_values) {
        const unsigned n = std::popcount(probe.sample.words[0]) + std::popcount(probe.sample.words[1]);
        goods += n;
        maximum(peak_goods,n);
    }
    probe.ready = now();
    return result;
}

I* WINAPI on_price(const Byte* state, I* out, const Byte* good, const Byte* num, const Byte* den) {
    if (__builtin_return_address(0) == image + 0xc87796 && solo()) {
        const auto t = now();
        ++price_calls;
        if (!probe.consume(num,session_reset::generation(),Probe::produced)) ++not_paired;
        else {
            if (probe.first_price) before_price.add(t-probe.ready);
            probe.first_price = false;
            if (check_values && !probe.sample.matches(num)) ++changed;
        }
    }
    return price(state,out,good,num,den);
}

I* WINAPI on_market(I* out, const Byte* good, const Byte* state, const Byte* delta,
                    const Byte* orig, const Byte* state_map) {
    Group* previous = active;
    active = nullptr;
    struct Restore { Group* p; ~Restore() { active = p; } } guard{previous};
    if (__builtin_return_address(0) != image + 0xc877e6 || !solo())
        return market(out,good,state,delta,orig,state_map);
    const auto t = now();
    ++market_calls;
    if (!probe.consume(delta,session_reset::generation(),Probe::priced)) ++unpaired_market;
    else {
        if (probe.first_market) before_market.add(t-probe.ready);
        probe.first_market = false;
        if (check_values && !probe.sample.matches(delta)) ++market_changed;
    }
    Group scope{reinterpret_cast<std::uintptr_t>(delta),0};
    active = &scope;
    auto* result = market(out,good,state,delta,orig,state_map);
    leaves += scope.count;
    maximum(peak_leaves,scope.count);
    return result;
}

template<std::size_t N> bool signature(Byte* base, std::size_t rva, const char (&bytes)[N]) {
    static_assert(N==25);
    return !std::memcmp(base+rva,bytes,24);
}
} // namespace

void leaf(const Byte* delta) noexcept {
    if (active && active->key == reinterpret_cast<std::uintptr_t>(delta)) ++active->count;
}

bool prepare(Byte* base, bool test) {
    wchar_t option[4]{};
    if (!test || GetEnvironmentVariableW(L"V3PERF_PRODUCER_WINDOW",option,4)!=1 ||
        (option[0]!=L'1' && option[0]!=L'2')) return true;
    check_values = option[0]==L'2';
    LARGE_INTEGER f{};
    if (!base || !QueryPerformanceFrequency(&f) || f.QuadPart<=0 ||
        !signature(base,0x148b700,"\x48\x89\x54\x24\x10\x57\x48\x83\xec\x50\x83\x79\x48\x00\x48\x8b\xf9\x75\x1f\x48\x85\xd2\x75\x1a") ||
        !signature(base,0xc87390,"\x00\xe8\x6a\x43\x80\x00\x48\x8b\xd3\x48\x8d\x8d\xf0\x00\x00\x00\xe8\x5b\x43\x80\x00\x48\x8b\x07") ||
        !signature(base,0xc873c0,"\x48\x8b\x8d\x40\x02\x00\x00\x48\x89\x4d\xc8\x48\x63\x85\x4c\x02\x00\x00\x48\x8d\x04\xc1\x48\x89") ||
        !signature(base,0xdbbba0,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x20\x57\x41\x56\x41\x57\x48\x83\xec\x20") ||
        !signature(base,0xc87780,"\x48\x8d\x95\x98\x01\x00\x00\x48\x8b\x85\x48\x04\x00\x00\x48\x8b\x08\xe8\x0a\x44\x13\x00\x48\x8b") ||
        !signature(base,0x1043ce0,"\x4c\x8b\xdc\x4d\x89\x4b\x20\x49\x89\x4b\x08\x53\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48") ||
        !signature(base,0xc877d2,"\x4c\x8b\x00\x48\x8b\x54\x24\x70\x48\x8d\x8d\x90\x01\x00\x00\xe8\xfa\xc4\x3b\x00\x4c\x8b\x20\x48"))
        return false;
    frequency=f.QuadPart;
    image=base;
    if (MH_CreateHook(base+0x148b700,reinterpret_cast<void*>(on_scale),reinterpret_cast<void**>(&scale))!=MH_OK)
        return false;
    if (MH_CreateHook(base+0xdbbba0,reinterpret_cast<void*>(on_price),reinterpret_cast<void**>(&price))!=MH_OK) {
        MH_RemoveHook(base+0x148b700);
        return false;
    }
    if (MH_CreateHook(base+0x1043ce0,reinterpret_cast<void*>(on_market),reinterpret_cast<void**>(&market))!=MH_OK) {
        MH_RemoveHook(base+0xdbbba0);
        MH_RemoveHook(base+0x148b700);
        return false;
    }
    return true;
}

std::size_t summary(char* buf, std::size_t cap) noexcept {
    if (!image || !buf || !cap) return 0;
    int n=std::snprintf(buf,cap,
        "[producer_window] values=%u produced=%llu invalid=%llu overwritten=%llu active_rows=%llu "
        "max_rows=%llu price=%llu unpaired=%llu mismatch=%llu price_us=%.3f price_hist=%llu/%llu/%llu "
        "market=%llu unpaired_market=%llu market_mismatch=%llu market_us=%.3f market_hist=%llu/%llu/%llu "
        "leaves=%llu max_leaves=%llu candidates=%llu max_candidates=%llu empty_groups=%llu "
        "first_prices=%llu first_markets=%llu\n",
        unsigned(check_values),produced.load(),invalid.load(),overwritten.load(),goods.load(),peak_goods.load(),
        price_calls.load(),not_paired.load(),changed.load(),before_price.mean(),
        before_price.lt10.load(),before_price.lt100.load(),before_price.longer.load(),
        market_calls.load(),unpaired_market.load(),market_changed.load(),before_market.mean(),
        before_market.lt10.load(),before_market.lt100.load(),before_market.longer.load(),
        leaves.load(),peak_leaves.load(),total_candidates.load(),max_candidates.load(),
        empty_groups.load(),before_price.n.load(),before_market.n.load());
    return n>0 && std::size_t(n)<cap ? std::size_t(n) : 0;
}
} // namespace v3::producer_window
