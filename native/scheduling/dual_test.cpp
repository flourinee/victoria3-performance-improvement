#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "dual_policy.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#ifdef V3_DRIVER_TEST
#include "../cuda/dual_driver.hpp"
#endif

using namespace v3::dual;
static Request a;
static Answer ref;
#ifdef V3_DRIVER_TEST
static Device gpu;
#else
static I memory[cells];
static Wave w;
static Output out;
#endif
static void verify(){
    assert(a.valid());
    cpu(a,ref);
#ifdef V3_DRIVER_TEST
    auto& w=gpu.packet();
    auto& out=gpu.result();
#endif
    w.reset();
    assert(w.append(a));
#ifdef V3_DRIVER_TEST
    assert(gpu.run());
#else
    for(unsigned i=0;i<a.h.n;i++)execute(w,0,a.h.n-i-1,memory,out);
#endif
    for(unsigned i=0;i<a.h.n;i++)assert(out.x[i]==ref.x[i]);
}
static void policy(){
    Page p;
    auto v=p.begin(1,9);assert(v);p.put(0,7);p.finish(v,true);
    U lease{};
    assert(!p.acquire(2,9,lease) && !p.acquire(1,9+states,lease));
    assert(p.acquire(1,9,lease) && p.matches(0,7) && !p.matches(1,7));
    assert(!p.begin(1,9) && p.revision!=lease);
    p.release();
    assert(!p.acquire(1,9,lease));
    v=p.begin(1,9);assert(v);++p.pending;p.finish(v,true);
    assert(!p.begin(1,9));--p.pending;
    assert(!p.acquire(1,9,lease));
    Ticket x,y;
    assert(x.claim() && !x.claim() && y.claim());
    x.phase=Offered;y.phase=Offered;
    assert(x.start() && y.start() && y.finish());
    assert(x.cancel() && !x.finish() && !x.claim());
    assert(!y.cancel() && y.phase==Owned);
    y.phase=Offered;bool withdrawn=false;assert(!y.cancel(&withdrawn) && withdrawn && !y.start());
    Feedback f;
    assert(f.route(1,false)==Feedback::Local);
    for(int i=0;i<8;i++)f.local(1000);
    for(int i=0;i<3;i++){
        if(i)for(int j=0;j<1023;j++)assert(f.route(1,false)==Feedback::Local);
        assert(f.route(1,false)==Feedback::Probe);f.sample(300,false);
    }
    assert(f.route(1,false)==Feedback::Device && f.route(1,true)==Feedback::Local);
    f.sample(400,false);assert(f.route(1,false)==Feedback::Device);
    f.sample(400,true);assert(f.route(1,false)==Feedback::Local);
    assert(f.route(2,false)==Feedback::Local && !f.host_ns);
}
int main(int argc,char** argv){
    policy();
#ifdef V3_DRIVER_TEST
    if(argc<2 || !gpu.init(std::atoi(argv[1]),argc>2))return 2;
    std::printf("CUDA LUID %016llx mapped %u\n",gpu.luid,unsigned(gpu.mapped));
#else
    (void)argc;(void)argv;
#endif
    static constexpr I extremes[]={0,1,-1,100000,-100000,123456,-45000,0xb504f334LL,
        -0xb504f334LL,INT64_MAX,INT64_MIN};
    for(auto k:extremes){
        a.reset(StateNeeds,needs);
        a.h.write_page=page_start(StateNeeds,31);
        a.h.coefficient=k;
        for(unsigned i=0;i<needs;i++){
            a.base[i]=INT64_MAX;a.key[i]=i%64;a.value[i]=extremes[i%11];
        }
        verify();
        a.reset(MarketNeeds,128,256);
        for(unsigned i=0;i<128;i++)a.base[i]=0;
        for(unsigned i=0;i<max_terms;i++)a.source(i,i%128<64?ref.x[64+i%128]:-77,
            i%128<64?page_start(MarketNeeds,31)+i%128:none);
        verify();
    }
    a.reset(StateStats,statistics);a.h.write_page=page_start(StateStats,states-1);
    for(unsigned i=0;i<statistics;i++){a.key[i]=i;a.value[i]=i*11;a.base[i]=INT64_MAX;}
    verify();
    a.reset(CountryStats,statistics);
    for(unsigned i=0;i<statistics;i++)a.source(i,ref.x[i],page_start(CountryStats,states-1)+i);
    verify();
    a.key[1]=cells;assert(!a.valid());
    a.reset(MarketNeeds,128,257);assert(!a.valid());
    a.reset(StateNeeds,0);assert(!a.valid());
    a.reset(StateStats,1);a.key[0]=statistics;assert(!a.valid());
    a.reset(StateStats,2);a.key[0]=a.key[1]=1;assert(!a.valid());
    std::puts("PASS dual chains: fixed point, repeated IDs, 32768 terms, page epochs, cancellation and routing");
}
