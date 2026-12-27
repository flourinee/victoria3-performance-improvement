// Isolated single-thread cost model. Rebuild small test objects from complete
// numeric records. No access to a running game, GPU, or its native pointers.
#include "live_basis.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace {
using namespace v3::cuda_market;
namespace m = v3::market_delta_fast;
namespace l = v3::cuda_market::live;
using Byte = unsigned char;
using Clock = std::chrono::steady_clock;

struct Map {
    Byte raw[0x50]{};
    I values[max_rows]{};
    void bind(unsigned n) {
        m::store_pod<I*>(raw+8,values);
        m::store_pod<int>(raw+0x14,int(n));
    }
    void set(unsigned i,I value) {
        values[i]=value;
        if(value) m::store_pod<U>(raw+0x20,m::load_pod<U>(raw+0x20)|(U(1)<<i));
    }
};

struct Mock {
    Byte goods[max_rows][0x50]{}, need[0x58]{},entries[max_rows][0x28]{};
    Map orig{}, state{}, delta{};
    Byte* target=nullptr;
    I divisor{};
    unsigned count{};
    void bind(const Request& input) {
        if(!valid(input)) throw std::runtime_error("invalid sample");
        count=input.count;
        divisor=input.divisor;
        orig.bind(count);state.bind(count);delta.bind(count);
        for(unsigned i=0;i<count;i++){
            const auto& r=input.rows[i];
            if(r.target) {
                if(target) throw std::runtime_error("multiple targets require the original alias layout");
                target=goods[i];
            }
            m::store_pod<int>(goods[i]+0x10,int(i));
            m::store_pod<std::int16_t>(goods[i]+0x44,r.price);
            m::store_pod<I>(entries[i]+8,r.maximum);
            m::store_pod<I>(entries[i]+0x10,r.minimum);
            m::store_pod<I>(entries[i]+0x18,r.weight);
            m::store_pod<const Byte*>(entries[i]+0x20,goods[i]);
            orig.set(i,r.original);state.set(i,r.state);delta.set(i,r.delta);
        }
        if(!target) throw std::runtime_error("expected one target");
        m::store_pod<const Byte*>(need+0x40,entries[0]);
        m::store_pod<int>(need+0x4c,int(count));
    }
};
alignas(16) Byte mgr[0xf20]{};
m::ScratchBuf scratch{};
struct Ready { U hash; l::Key key; l::Basis value; };

[[gnu::noinline]] void original(const Mock& x,Result& out) {
    if(!m::eval_10434d0_fast(&out,x.target,x.need,x.delta.raw,x.orig.raw,x.state.raw,
                              mgr,x.divisor,&scratch)) throw std::runtime_error("CPU fallback");
}

[[gnu::noinline]] U unpack(const Mock& x,l::Probe& p) {
    if(!read_rows(p,x.target,x.need,x.delta.raw,x.orig.raw,x.state.raw,mgr,x.divisor))
        throw std::runtime_error("snapshot failed");
    p.include_orders();
    return p.key.hash();
}

// Grant a perfect index: one ready item per request, never a miss, no
// worker, no atomics or locks. This is intentionally favorable to reuse.
[[gnu::noinline]] void ideal_hit(const Mock& x,const Ready& ready,Result& out) {
    l::Probe p;
    if(unpack(x,p)!=ready.hash || !ready.key.matches(p.key))
        throw std::runtime_error("different key");
    out=ready.value.select(p.changes.target);
}

[[gnu::noinline]] void immediate(const Mock& x,Result& out) {
    l::Probe p;
    unpack(x,p);
    l::Basis b;
    b.prepare(p.key);
    out=b.select(p.changes.target);
}

volatile U sink;
constexpr unsigned block=64;
std::array<Mock,block> mocks;
std::array<Ready,block> prepared;

template<unsigned mode>
double measure(unsigned n) {
    const auto start=Clock::now();
    U sum=0;
    for(unsigned pass=0;pass<8;pass++)for(unsigned i=0;i<n;i++){
        if constexpr(mode==1) {
            l::Probe p;
            sum+=unpack(mocks[i],p)+p.changes.target;
        } else {
            Result out{};
            if constexpr(mode==0) original(mocks[i],out);
            if constexpr(mode==2) ideal_hit(mocks[i],prepared[i],out);
            if constexpr(mode==3) immediate(mocks[i],out);
            sum+=U(out.sum_orig_raw)+U(out.target_new_clamped)+U(out.sum_new_clamped);
        }
    }
    sink=sum;
    return std::chrono::duration<double,std::nano>(Clock::now()-start).count()/8;
}

void run(const char* path) {
    std::ifstream file(path,std::ios::binary);
    Header h{};
    if(!file.read(reinterpret_cast<char*>(&h),sizeof h) || h.format!=magic ||
       h.stride!=sizeof(Sample) || h.completed<1 || h.completed>int(max_calls) ||
       h.capacity!=max_calls)throw std::runtime_error("bad file header");
    m::store_pod<int>(mgr+0x8c,int(max_rows));
    constexpr std::array timers={measure<0>,measure<1>,measure<2>,measure<3>};
    double totals[4]{};
    unsigned rows=0;
    for(unsigned done=0;done<unsigned(h.completed);done+=block){
        const unsigned n=std::min(block,unsigned(h.completed)-done);
        for(unsigned i=0;i<n;i++){
            Sample sample{};
            if(!file.read(reinterpret_cast<char*>(&sample),sizeof sample))
                throw std::runtime_error("truncated sample");
            auto& x=mocks[i];
            x={};x.bind(sample.input);
            rows+=x.count;
            auto& ready=prepared[i];
            l::Probe p{};
            ready.hash=unpack(x,p);
            ready.key=p.key;
            ready.value.prepare(p.key);
            Result y{};
            original(x,y);
            if(std::memcmp(&y,&sample.expected,sizeof(y))) throw std::runtime_error("CPU mismatch");
            ideal_hit(x,ready,y);
            if(std::memcmp(&y,&sample.expected,sizeof(y))) throw std::runtime_error("hit mismatch");
            immediate(x,y);
            if(std::memcmp(&y,&sample.expected,sizeof(y))) throw std::runtime_error("miss mismatch");
        }
        for(unsigned i=0;i<4;i++){
            unsigned j=(i+done/block)%4;
            totals[j]+=timers[j](n);
        }
    }
    std::printf("n=%d rows=%u cpu_ns=%.3f gather_hash_ns=%.3f ideal_hit_ns=%.3f "
                "gather_hash_local_ns=%.3f errors=0\n",h.completed,rows,totals[0]/h.completed,
                totals[1]/h.completed,totals[2]/h.completed,totals[3]/h.completed);
}
}
int main(int argc,char** argv) try {
    if(argc<2)throw std::runtime_error("pass at least one .market file");
    for(int i=1;i<argc;i++)run(argv[i]);
    return 0;
} catch(const std::exception& e){
    std::fprintf(stderr,"%s\n",e.what());return 1;
}
