#pragma once
#include <cstdint>

namespace v3::cuda_market::ordered {
// Advisory only. Each scoring thread learns independently. Statistics never
// authorize a cache hit, and abandoning the fast path never changes order.
enum class Path { device, probe, small, cold, congested };
struct Feedback {
    unsigned seen{}, ready{}, guesses{}, matches{}, skipped{};
    bool blocked{},inaccurate{};
    static constexpr unsigned floor(unsigned size) noexcept {
        return size==2 ? 42 : size==3 ? 35 : size<=5 ? 28 : 22;
    }
    bool observe(unsigned size,unsigned n,unsigned hits,unsigned tries,unsigned right) noexcept {
        if(!n || hits>n || right>tries)return false;
        seen+=n;ready+=hits;guesses+=tries;matches+=right;
        if(seen<32)return false;
        const bool old=blocked;
        // A separate exact-match gate prevents frequent wrong forecasts from
        // hiding behind hits in the per-price mirror. Reopening needs margin.
        inaccurate=guesses>=8 && matches*100<guesses*(blocked?50u:40u);
        const bool timely=ready*100>=seen*(floor(size)+(blocked?5u:0u));
        blocked=inaccurate || !timely;
        seen=ready=guesses=matches=0;
        if(old!=blocked)skipped=0;
        return old!=blocked;
    }
    Path choose(bool busy) noexcept {
        if(blocked){
            if((++skipped&7u)!=0)return Path::cold;
            return Path::probe;
        }
        if(busy && (++skipped&7u)!=0)return Path::congested;
        return Path::device;
    }
};
struct Governor {
    std::uint64_t epoch{};
    Feedback bins[4]{};
    void reset_if_needed(std::uint64_t value) noexcept {
        if(epoch!=value){*this={};epoch=value;}
    }
    Feedback& bin(unsigned n) noexcept {
        return bins[n<=2?0:n==3?1:n<=5?2:3];
    }
    bool speculate(unsigned level,unsigned n,bool busy) noexcept {
        if(level==5)return true;
        if(level==6)return n>=3;
        if(n<2 || busy)return false;
        auto& b=bin(n);
        return !b.blocked || (b.skipped&7u)==7;
    }
    Path select(unsigned level,unsigned n,bool busy) noexcept {
        if(level==5)return Path::device;
        if(level==6)return n>=3 ? Path::device : Path::small;
        return n<2 ? Path::small : bin(n).choose(busy);
    }
};
} // namespace v3::cuda_market::ordered
