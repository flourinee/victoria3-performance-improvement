#pragma once
#include "../economy/market_delta_fast.hpp"
#include <bit>
#include <type_traits>

namespace v3::pop_jobs {
using I=std::int64_t;
using U=std::uint64_t;
enum Kind : unsigned { qualification, migration, support, kinds };
constexpr unsigned all=(1u<<kinds)-1;
constexpr unsigned lanes=8;

// Fixed, pointer-free wire format. Unused words must be zero. Every operation
// is a pure function; writes, random draws and engine callbacks stay on CPU.
struct Input {
    Kind kind{};
    unsigned flags{};
    I v[9]{};
    U hash() const noexcept {
        U h=0x9e3779b97f4a7c15ULL ^ flags;
        for(I x:v) h=(h ^ U(x))*0x9e3779b97f4a7c15ULL;
        h=(h^(h>>30))*0xbf58476d1ce4e5b9ULL;
        return h^(h>>32);
    }
    bool equal(const Input& other) const noexcept {
        return std::memcmp(this,&other,sizeof(Input))==0;
    }
};
struct Output { I v[lanes]{}; };
static_assert(sizeof(Input)==80 && sizeof(Output)==64 &&
              std::has_unique_object_representations_v<Input> &&
              std::has_unique_object_representations_v<Output>);

#ifdef __CUDACC__
#define V3_JOB_HD __host__ __device__
#else
#define V3_JOB_HD
#endif
V3_JOB_HD inline I plus(I a,I b) noexcept {return I(U(a)+U(b));}
V3_JOB_HD inline I times(I a,I b) noexcept {return I(U(a)*U(b));}
V3_JOB_HD inline I rounded(I a) noexcept {return plus(a,a<0?-50000:50000)/100000;}

// Only ordinary occupations. The host validates bounds and handles both
// special occupations, final clamps and writes in original order.
V3_JOB_HD inline I proportional(I amount,I rate) noexcept {
    return amount*rate/100000;
}

// Native 0x14efcf0, after the CPU has resolved the culture and state data.
V3_JOB_HD inline I share(const Input& in) noexcept {
    using namespace market_delta_fast;
    const auto* v=in.v;
    I src=100000, dst=100000;
    if((in.flags&3u)==1u)dst=plus(dst,v[3]);
    if((in.flags&3u)==2u)src=plus(src,v[3]);
    if((in.flags&12u)==4u)src=plus(src,v[4]);
    if((in.flags&12u)==8u)dst=plus(dst,v[4]);
    const I diff=I(U(fixed_mul_100k(v[1],dst))-U(fixed_mul_100k(v[0],src)));
    if(diff<=v[5])return 0;
    const I base=rounded(fixed_mul_100k(diff,v[6]));
    const I pop=fixed_mul_100k(times(v[2],100000),diff);
    const I total=plus(base,rounded(fixed_div_100k(pop,v[7])));
    return total>0?total:0;
}

// Native 0xe5f51a..0xe5f8b4. Produce one contribution, never an unordered
// reduction. The caller adds all six words to its own accumulator.
V3_JOB_HD inline void movement(const Input& in,Output& out) noexcept {
    using namespace market_delta_fast;
    const auto* v=in.v;
    out.v[0]=v[0];out.v[1]=v[1];out.v[2]=in.flags?v[2]:0;
    const I total=plus(v[3],v[4]);
    if(v[0]<=0 || v[3]<=0 || total<=0)return;
    const I ratio=fixed_div_100k(v[3],total);
    const I cap=fixed_mul_100k(v[3],v[5]);
    const I part=ratio<cap?ratio:cap;
    out.v[3]=rounded(fixed_mul_100k(part,times(v[0],100000)));
    out.v[4]=rounded(times(part,v[1]));
    out.v[5]=in.flags?rounded(times(v[2],part)):0;
}
V3_JOB_HD inline Output compute(const Input& in) noexcept {
    Output out{};
    switch(in.kind){
    case qualification:
        for(unsigned i=0;i<lanes;i++)out.v[i]=proportional(in.v[i+1],in.v[0]);
        break;
    case migration: out.v[0]=share(in);break;
    case support: movement(in,out);break;
    default: break;
    }
    return out;
}
#undef V3_JOB_HD

#ifdef V3_LIVE_MARKET
struct Ticket {
    Output value{};
    U epoch{};
    bool checking{};
};
bool enabled(Kind kind) noexcept;
bool lookup(const Input& in,Ticket& ticket) noexcept;
void verify(const Ticket& ticket,Kind kind,const Output& reference) noexcept;
#endif
} // namespace v3::pop_jobs
