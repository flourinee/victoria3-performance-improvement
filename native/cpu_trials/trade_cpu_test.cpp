#include "trade_cpu.hpp"
#include <cassert>
#include <climits>
#include <thread>
#include <cstdio>
using namespace v3::trade_cpu;
static void test(){
    B maps[stride*8]{};
    EmptyView view;
    for(unsigned i=0;i<512;++i){
        const unsigned d=(i/3)%2,id=(i*17)%128;
        const I val=i%2?I(i+1):-I(i+1);
        assert(view.build(maps,id,d,val,128));
        assert(view.equal(view.data));
        for(unsigned j=0;j<8;++j){
            auto* p=view.data+j*stride;
            assert(get<U>(maps+j*stride,32)==0 && get<U>(maps+j*stride,40)==0);
            for(unsigned k=0;k<128;++k){
                I x{};
                assert(v3::market_delta_fast::map_lookup_checked(p,k,128,x));
                assert(x==((d==j%4 && k==id)?val:0));
            }
        }
    }
    for(auto off:{8u,16u,32u,40u,48u,56u,72u}){
        maps[7*stride+off]=1;
        assert(!view.build(maps,2,1,1,128));
        maps[7*stride+off]=0;
    }
    assert(!view.build(maps,128,0,1,128) && !view.build(maps,5,2,1,128));
    assert(!view.build(maps,5,0,0,128) && !view.build(maps,5,0,2,5));
    B owner[0x900]{}, data[96*10]{};
    set(owner,0x888,data+0);set<unsigned>(owner,0x894,7);
    Pairs hints;
    data[4]=1;set<unsigned>(data,8,10);
    hints.remember(owner,10,data+16);
    assert(hints.lookup(owner,10)==data+16);
    assert(!hints.lookup(owner,10+128));
    set<unsigned>(data,8,11);assert(!hints.lookup(owner,10));
    hints.remember(owner,11,data+16);
    assert(hints.lookup(owner,11)==data+16);
    data[4]=0;assert(!hints.lookup(owner,11));
    hints.remember(owner,11,data+96*8+16);assert(!hints.lookup(owner,11));
    data[4]=1;set(owner,0x888,data+96);assert(!hints.lookup(owner,11));
    Modifier mod;
    std::memset(data,0,sizeof(data));set(owner,0x18,data+0);set<unsigned>(owner,0x24,7);
    bool hit{};I value{};
    assert(mod.read(owner,19,7,value,hit) && !hit && value==7);
    assert(mod.read(owner,19,8,value,hit) && hit && value==8);
    auto row=data+24*modifier_index(19,7);row[4]=1;
    set<std::uint16_t>(row,8,19);set<I>(row,16,42);
    assert(mod.read(owner,19,8,value,hit) && !hit && value==42);
    set<I>(row,16,20);assert(mod.read(owner,19,8,value,hit) && hit && value==20);
    assert(cost(100000,-200000,500)==500);
    assert(cost(200000,50000,0)==300000);
    assert(cost(100000,INT64_MAX,123)==123);
    assert(enabled(7,4,0,12,12) && !enabled(7,4,1,12,12) && !enabled(7,4,0,12,13));
}
int main(){
    std::thread a(test),b(test);test();a.join();b.join();
    std::puts("PASS trade trial: empty overlay, both directions, slot invalidation, live modifiers and role");
}
