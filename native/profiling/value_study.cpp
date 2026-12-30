#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <memory>
#include <cstring>
#include "value_study.hpp"
#include "../cuda/value_service.hpp"
#include "../cuda/producer_columns_driver.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::value_study {
namespace {
using Byte=unsigned char;
using P=const Byte*;
using A=std::atomic<unsigned long long>;
using Resolve=P(WINAPI*)(const unsigned*);
using Manager=P*(WINAPI*)();
Byte* image{};
unsigned mode{},ordinal{};
std::atomic<bool> active{};
thread_local Scope* scope{};
thread_local unsigned seed{};
unsigned random_bits() {
    if(!seed) seed=GetCurrentThreadId()|1u;
    seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
    return seed;
}
struct Metric { A ticks{},calls{}; };
Metric parts[Count],world[4];
Metric producer, nested_copies, queries[4];
A state_merges{},state_other{},state_terms{},state_rows{};
A estimates{},selected{},sizes[10]{},gaps[5]{},lead{},leads{},miss{},other_maps{},sources{},world_terms{};
A trade_queries[2]{},trade_hits[2]{},offered[Kinds]{},rejected[Kinds]{};
U hz{},generation{};
std::unique_ptr<Feed> feed;
// Controller is the sole device owner. No CUDA call from DLL detach.
Service* service{};
int failure{};
bool finalized{};
bool live(){
    return mode && active.load(std::memory_order_relaxed) &&
        !__atomic_load_n(image+0x5c9d578,__ATOMIC_ACQUIRE);
}
template<class T> T read(const void* p,unsigned offset) {
    T v; std::memcpy(&v,static_cast<P>(p)+offset,sizeof(v));return v;
}
bool definition(P g,Good& v) {
    if(!g) return false;
    v={read<I>(g,0x50),read<unsigned>(g,0x10),unsigned(read<Byte>(g,0x40)&1)};
    return v.id<goods;
}
bool push(Row& r){
    if(!live() || generation!=session_reset::generation())return false;
    ++offered[r.base.kind];
    feed->offer(r);
    return true;
}

bool prices(P state,P good,P num,P den,I value){
    if(!state || !good || !num || !den || !read<int>(image,0x54658c8))return false;
    Row r{};
    if(!definition(good,r.definition))return false;
    auto& b=r.base;
    b.kind=Investment;b.good=r.definition.id;b.owner=read<unsigned>(state,8);
    auto pair=[&](P a,P d,Pair& p){
        return market_delta_fast::map_lookup_checked(a,b.good,goods,p.num) &&
               market_delta_fast::map_lookup_checked(d,b.good,goods,p.den);
    };
    if(!pair(state+0xd0,state+0x80,b.state) || !pair(num,den,r.delta))return false;
    if(!r.definition.local){
        const auto tp=read<unsigned>(state,0xb50);
        if(read<Byte>(state,0x1230) && tp!=~0u){
            const auto treaty=reinterpret_cast<Resolve>(image+0xd2f040)(&tp);
            if(!treaty)return false;
            b.route=read<unsigned>(treaty,0x10);
        }else{
            const auto owner_id=read<unsigned>(state,0xeb0);
            const auto owner=reinterpret_cast<Resolve>(image+0x735ba0)(&owner_id);
            if(!owner)return false;
            b.route=read<unsigned>(owner,0xb1c);
        }
        const auto market=reinterpret_cast<Resolve>(image+0x98aa40)(&b.route);
        if(!market || !pair(market+0x228,market+0x1d8,b.market))return false;
        b.access=read<I>(state,0x58);
    }
    r.native=value;
    return push(r);
}

using Copy=void*(WINAPI*)(void*,P);
using ScaleFn=void*(WINAPI*)(void*,I);
using Value=I*(WINAPI*)(P,I*,P,P,P);
using Initial=void*(WINAPI*)(void*,P,P);
using Apply=void(WINAPI*)(void*,I,I);
using Final=I*(WINAPI*)(void*,I*);
using WorldFn=void(WINAPI*)(void*);
Copy clone{},merge{};
Copy assemble{};
ScaleFn scale{};
Value ratio_fn{};
Initial init{};
Apply orders{};
Final finish{};
WorldFn run[4]{};
thread_local unsigned collecting{};
#include "producer_study.inc"
void* WINAPI assemble_maps(void* dst,P src){
    if(!scope || __builtin_return_address(0)!=image+0xc8675b)return assemble(dst,src);
    const auto t=Service::now();
    auto r=assemble(dst,src);
    producer.ticks+=Service::now()-t;
    ++producer.calls;
    if(mode>=4) producers::assembled(dst,r);
    return r;
}
void* WINAPI copy_map(void* dst,P src) {
    const auto ret=__builtin_return_address(0);
    if(mode==6 && producers::routes::pending && ret>=image+0xda468e && ret<=image+0xda4717)
        return producers::routes::copy(dst,src);
    if(scope && mode>=4 && (ret==image+0xc8491e || ret==image+0xc8492b))
        return producers::inside_copy(dst,src);
    if(scope && mode>=3 && (ret==image+0xc86506 || ret==image+0xc8651a ||
                           ret==image+0xc86573 || ret==image+0xc86587)){
        const auto t=Service::now();
        auto r=clone(dst,src);
        nested_copies.ticks+=Service::now()-t;
        ++nested_copies.calls;
        return r;
    }
    if(!scope || (ret!=image+0xc87372 && ret!=image+0xc87386))return clone(dst,src);
    switch_stage(Clone);
    return clone(dst,src);
}
void* WINAPI scale_map(void* p,I k){
    const auto ret=__builtin_return_address(0);
    if(!scope || (ret!=image+0xc87396 && ret!=image+0xc873a5))return scale(p,k);
    switch_stage(Scale);
    if(mode==5)producers::scale_begin(p,k,ret==image+0xc873a5);
    auto result=scale(p,k);
    if(mode==5)producers::scale_end(result,ret==image+0xc873a5);
    if(ret==image+0xc873a5){
        switch_stage(MapReads);
        scope->ready=scope->mark;
    }
    return result;
}
I* WINAPI value(P state,I* out,P good,P num,P den){
    const auto ret=__builtin_return_address(0);
    const bool first=ret==image+0xc8774f;
    if(!scope || (!first && ret!=image+0xc87796))return ratio_fn(state,out,good,num,den);
    switch_stage(first?Before:After);
    if(first){
        if(!scope->width)scope->first=scope->mark;
        ++scope->width;
    }
    auto result=ratio_fn(state,out,good,num,den);
    switch_stage(MapReads);
    if(feed && (!result || result!=out || !prices(state,good,num,den,*out)))++rejected[Investment];
    return result;
}
void* WINAPI initial(void* dst,P state,P good){
    if(!scope || __builtin_return_address(0)!=image+0xc87804)return init(dst,state,good);
    switch_stage(Init);
    auto r=init(dst,state,good);
    switch_stage(MapReads);
    return r;
}
void WINAPI adjust(void* dst,I sell,I buy){
    const auto ret=__builtin_return_address(0);
    if(!scope || (ret!=image+0xc87abd && ret!=image+0xc87ae0))return orders(dst,sell,buy);
    switch_stage(Adjust);
    orders(dst,sell,buy);
}
I* WINAPI finalize(void* dst,I* p){
    const auto ret=__builtin_return_address(0);
    if(!scope || (ret!=image+0xc87acd && ret!=image+0xc87af0))return finish(dst,p);
    switch_stage(Finish);
    auto r=finish(dst,p);
    switch_stage(ret==image+0xc87af0?Tail:MapReads);
    return r;
}

template<unsigned N> void WINAPI world_stage(void* p){
    constexpr unsigned site[]={0x1050ee0,0x1050ee8,0x1050ef0,0x1050ef8};
    if(!live() || __builtin_return_address(0)!=image+site[N])return run[N](p);
    const auto begin=Service::now();
    const auto prior=collecting;
    collecting=N==1?1:(N==2 && mode>=3?2:0);
    if(N==2 && mode>=4)producers::world_begin();
    run[N](p);
    if(N==2 && mode>=4)producers::world_end();
    collecting=prior;
    world[N].ticks+=Service::now()-begin;
    ++world[N].calls;
}

void* WINAPI merge_map(void* target,P src){
    const auto ret=__builtin_return_address(0);
    const bool state=collecting==2 && (ret==image+0xd1859e || ret==image+0xd185a9);
    if((!state && !(collecting==1 && (ret==image+0xd179af || ret==image+0xd179be))) || !live())
        return merge(target,src);
    auto dst=static_cast<P>(target);
    if(state && mode>=4)return producers::state_merge(target,src,ret==image+0xd185a9);
    if(!dst || !src || read<int>(src,0x3c) || read<int>(dst,0x3c)){
        ++(state?state_other:other_maps);return merge(target,src);
    }
    U bits[2]={read<U>(src,32),read<U>(src,40)};
    ++(state?state_merges:sources);
    (state?state_terms:world_terms)+=std::popcount(bits[0])+std::popcount(bits[1]);
    if(!feed || !(bits[0]|bits[1]))return merge(target,src);
    if(state && (random_bits()&7))return merge(target,src);
    const unsigned route=state?2u+unsigned(ret==image+0xd185a9):unsigned(ret==image+0xd179be);
    constexpr unsigned fields[]={0x48,0xe8,0x4a0,0x450};
    auto owner=src-fields[route];
    const auto id_owner=read<unsigned>(owner,8);
    if(state && reinterpret_cast<Resolve>(image+0x735760)(&id_owner)!=owner){
        ++state_rows;return merge(target,src);
    }
    auto mgr=reinterpret_cast<Manager>(image+0x7d0400)();
    if(!mgr || !*mgr || read<int>(*mgr,0xf08)){
        ++rejected[World];return merge(target,src);
    }
    auto count=read<unsigned>(*mgr,0x8c);
    auto defs=read<P const*>(*mgr,0x80);
    if(!defs || count>goods || !count){
        ++rejected[World];return merge(target,src);
    }
    // Only observe existing non-negative scalar entries. Never delay a native merge.
    Row picked[goods];
    unsigned n=0;
    for(unsigned word=0;word<2;++word){
        for(U mask=bits[word];mask;mask&=mask-1){
            auto id=word*64+std::countr_zero(mask);
            Row r{};
            if(id>=count || !definition(defs[id],r.definition) || r.definition.id!=id ||
               !market_delta_fast::map_lookup_checked(src,id,count,r.base.state.num) ||
               !market_delta_fast::map_lookup_checked(dst,id,count,r.delta.num) ||
               r.base.state.num<0 || r.delta.num<0 || r.base.state.num>INT64_MAX-r.delta.num){
                ++rejected[World]; continue;
            }
            r.base.kind=World;r.base.good=id;r.base.route=route;
            r.base.owner=id_owner;
            picked[n++]=r;
        }
    }
    auto answer=merge(target,src);
    for(unsigned i=0;i<n;++i){
        auto& r=picked[i];
        if(!market_delta_fast::map_lookup_checked(dst,r.base.good,count,r.native) || !push(r))
            ++rejected[World];
    }
    return answer;
}
} // namespace
void potential_begin(const void* s,const void* g){
    if(mode>=4 && producers::worker) producers::potential_begin(static_cast<P>(s),static_cast<P>(g));
}
void potential_end(I* answer,I* dest){
    if(mode>=4 && producers::worker) producers::potential_end(answer,dest);
}
void potential_gate(bool allowed){
    if(mode>=4 && producers::worker) producers::gate(allowed);
}
void enter(bool window) {
    if(!mode || !window || __atomic_load_n(image+0x5c9d578,__ATOMIC_ACQUIRE))return;
    active.store(true,std::memory_order_release);
}
void leave(){ if(mode) active.store(false,std::memory_order_release); }

Scope::Scope(bool enabled) : previous(scope) {
    if(enabled && live()) {
        ++estimates;
        selected=(random_bits()&15)==0;
    }
    scope=selected?this:nullptr;
    if(selected){ ++hits[Prepare];mark=Service::now(); }
}
void switch_stage(Stage part) {
    if(!scope)return;
    auto& f=*scope;
    auto t=Service::now();
    f.times[f.current]+=t-f.mark;
    f.mark=t;
    f.current=part;
    ++f.hits[part];
}
Scope::~Scope(){
    if(selected){
        times[current]+=Service::now()-mark;
        if(mode==5)producers::end_order(this);
        ++v3::value_study::selected;
        ++sizes[width<9?width:9];
        for(unsigned i=0;i<Count;++i)if(hits[i]){
            parts[i].calls+=hits[i];parts[i].ticks+=times[i];
        }
        if(ready && first>=ready){
            lead+=first-ready;++leads;
            U ns=(first-ready)*1000000000ULL/hz;
            ++gaps[ns<1000?0:ns<5000?1:ns<20000?2:ns<100000?3:4];
        }else ++miss;
    }
    scope=previous;
}

U query_begin(){
    return mode==3 && live() && !(random_bits()&127) ? Service::now() : 0;
}
void treaty(bool hit,U start){
    if(start){queries[hit].ticks+=Service::now()-start;++queries[hit].calls;}
    if(!live())return;
    ++trade_queries[0];
    if(hit)++trade_hits[0];
}
void trade(const void* state,const void* good,I native,bool hit,U start){
    if(start){queries[2+hit].ticks+=Service::now()-start;++queries[2+hit].calls;}
    if(!live())return;
    ++trade_queries[1];
    if(hit)++trade_hits[1];
    if(!feed || (random_bits()&63))return;
    Row r{};
    r.base.kind=Trade;
    r.base.owner=read<unsigned>(state,8);
    r.native=native;
    using Lookup=I*(WINAPI*)(P,I*,unsigned);
    const auto p=read<P>(state,0x1928);
    const unsigned key=read<std::uint16_t>(image,0x543a3f4);
    r.base.route=key;
    if(!p || !definition(static_cast<P>(good),r.definition) ||
       reinterpret_cast<Lookup>(image+0x850830)(p+0x10,&r.base.access,key)!=&r.base.access){
        ++rejected[Trade];return;
    }
    r.base.good=r.definition.id;
    if(!push(r))++rejected[Trade];
}

bool prepare(unsigned char* base){
    wchar_t flag[2]{};
    if(GetEnvironmentVariableW(L"V3PERF_VALUE_STUDY",flag,2)!=1)return true;
    if(flag[0]<L'1' || flag[0]>L'6')return false;
    LARGE_INTEGER q;
    if(!QueryPerformanceFrequency(&q) || q.QuadPart<=0)return false;
    hz=U(q.QuadPart);
    image=base;
    generation=session_reset::generation();
    mode=unsigned(flag[0]-L'0');
    if(mode>=2){
        wchar_t device[4]{};
        if(GetEnvironmentVariableW(L"V3PERF_VALUE_DEVICE",device,4)!=1 ||
           device[0]<L'0' || device[0]>L'9')return false;
        ordinal=unsigned(device[0]-L'0');
        if(mode<=3){
            feed.reset(new(std::nothrow) Feed{});
            if(!feed)return false;
        }
    }
    static constexpr struct Signature { unsigned rva; const char* bytes; } signs[]={
        {0x91b640,"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x8d\x05\x62\x25\xd9\x03\x48\x8b"},
        {0x148b700,"\x48\x89\x54\x24\x10\x57\x48\x83\xec\x50\x83\x79\x48\x00\x48\x8b\xf9\x75\x1f\x48\x85\xd2\x75\x1a"},
        {0xdbbba0,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x20\x57\x41\x56\x41\x57\x48\x83\xec\x20"},
        {0xc8d450,"\x48\x89\x5c\x24\x20\x56\x57\x41\x56\x48\x81\xec\x90\x00\x00\x00\x48\x8b\x02\x48\x8b\xf9\x48\x8b"},
        {0xc8d8a0,"\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x41\x56\x33\xf6\x4c\x89\x7c\x24"},
        {0xc8cfa0,"\x40\x53\x56\x57\x48\x83\xec\x40\x48\x8d\x41\x20\x48\x8b\xfa\x48\x8b\x51\x08\x4c\x8d\x49\x10\x48"},
        {0xd15cd0,"\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x28\xfe\xff"},
        {0xd178f0,"\x48\x89\x5c\x24\x18\x48\x89\x74\x24\x20\x57\x48\x83\xec\x30\x33\xc0\x48\x8b\xf9\x89\x81\x04\x01"},
        {0xd183f0,"\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\xa8\xfc\xff"},
        {0xd1a0f0,"\x48\x89\x5c\x24\x18\x55\x56\x57\x48\x83\xec\x40\x48\x8b\xf1\xe8\xfc\x62\xab\xff\x48\x8b\x18\x48"},
        {0x148b030,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x83"},
        {0x1050edb,"\xe8\xf0\x4d\xcc\xff\x48\x8b\xcb\xe8\x08\x6a\xcc\xff\x48\x8b\xcb\xe8\x00\x75\xcc\xff\x48\x8b\xcb"},
        {0xd179a0,"\x48\x8b\x3b\x48\x8b\xcd\x48\x8d\x57\x48\xe8\x81\x36\x77\x00\x48\x8d\x97\xe8\x00\x00\x00\x49\x8b"},
        {0xc8736d,"\xe8\xce\x42\xc9\xff\x90\x48\x8d\x95\xf0\x01\x00\x00\x48\x8d\x8d\xf0\x00\x00\x00\xe8\xba\x42\xc9"},
        {0xc8774a,"\xe8\x51\x44\x13\x00\x49\x8d\x55\x60\x48\x8d\x4d\xf0\x48\x8b\x45\xf0\x48\x39\x02\x48\x0f\x4c\xca"},
        {0xc87791,"\xe8\x0a\x44\x13\x00\x48\x8b\x08\x49\x39\x4d\x68\x49\x0f\x4c\x4d\x68\x49\x89\x4d\x68\x45\x33\xe4"},
        {0xc87ab8,"\xe8\xe3\x5d\x00\x00\x48\x8d\x55\x80\x48\x8d\x8d\x60\x02\x00\x00\xe8\xd3\x54\x00\x00\x4d\x8d\x04"},
        {0xc87adb,"\xe8\xc0\x5d\x00\x00\x48\x8d\x55\x90\x48\x8d\x8d\x60\x02\x00\x00\xe8\xb0\x54\x00\x00\x4c\x8b\x5d"},
        {0x850830,"\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x4c\x8b\x59\x08\x4c\x8b\xd1\x48\x63\x59\x14\x48\x8b\xfa"},
        {0x7d0400,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x41\x54\x41\x55\x41\x56\x41\x57"},
        {0x735ba0,"\x48\x83\xec\x58\x48\x8b\x05\x75\x86\x50\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b"},
        {0x98aa40,"\x48\x83\xec\x58\x48\x8b\x05\x6d\x1d\x32\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b"},
        {0xd2f040,"\x48\x83\xec\x58\x48\x8b\x05\x5d\xed\xf7\x04\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b"},
    };
    static constexpr Signature deep[]={
        {0x735760,"\x48\x83\xec\x58\x48\x8b\x05\x25\xa3\x50\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b"},
        {0xd18581,"\x48\x8b\xf0\x4c\x8d\xae\x50\x04\x00\x00\x48\x8d\x96\xa0\x04\x00\x00\x48\x89\x55\x78\x49\x8b\xce"},
        {0xd18599,"\xe8\x92\x2a\x77\x00\x49\x8b\xd5\x48\x8b\xcf\xe8\x87\x2a\x77\x00\x8b\xbe\xb0\x0e\x00\x00\x89\xbd"},
        {0xc86470,"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x48\x8d\xac\x24\x00\xfd\xff\xff"},
        {0xc8674f,"\x48\x8d\x8d\xa0\x01\x00\x00\xe8\x15\xfd\xff\xff\x90\x49\x8b\x57\x08\x49\x8b\x0f\xe8\x18\x47\x15"},
        {0xc86501,"\xe8\x3a\x51\xc9\xff\x48\x8b\xd8\x48\x8d\x95\xf8\x00\x00\x00\x48\x8d\x4c\x24\x28\xe8\x26\x51\xc9"},
        {0xc8656e,"\xe8\xcd\x50\xc9\xff\x48\x8b\xd8\x48\x8d\x95\x28\x02\x00\x00\x48\x8d\x4c\x24\x28\xe8\xb9\x50\xc9"},
    };
    for(auto s:signs)if(std::memcmp(base+s.rva,s.bytes,24))return false;
    if(mode>=3){
        for(auto s:deep)if(std::memcmp(base+s.rva,s.bytes,24))return false;
        if(MH_CreateHook(base+0xc86470,reinterpret_cast<void*>(assemble_maps),
                         reinterpret_cast<void**>(&assemble))!=MH_OK)return false;
    }
    if(mode>=4 && !producers::prepare())return false;
    auto hook=[&](unsigned i,auto fn,auto& orig) {
        return MH_CreateHook(image+signs[i].rva,reinterpret_cast<void*>(fn),
                             reinterpret_cast<void**>(&orig))==MH_OK;
    };
    return hook(0,copy_map,clone) && hook(1,scale_map,scale) && hook(2,value,ratio_fn) &&
           hook(3,initial,init) && hook(4,adjust,orders) && hook(5,finalize,finish) &&
           hook(6,world_stage<0>,run[0]) && hook(7,world_stage<1>,run[1]) &&
           hook(8,world_stage<2>,run[2]) && hook(9,world_stage<3>,run[3]) &&
           hook(10,merge_map,merge);
}

void report(FILE* f,bool done) {
    if(!mode)return;
    auto ms=[](U dt){return 1000.*dt/hz;};
    static constexpr const char* names[]={"prepare","copy","scale","maps","before","after",
                                         "need","init_ex_quote","quote","adjust","finish","tail"};
    static_assert(std::size(names)==Count);
    std::fprintf(f,"\n[value.study]\nmode=%u done=%d estimates=%llu sampled=%llu gap_cases=%llu gap_ticks=%llu no_gap=%llu\n",
        mode,int(done),estimates.load(),selected.load(),leads.load(),lead.load(),miss.load());
    std::fprintf(f,"width");
    for(auto& n:sizes) std::fprintf(f,",%llu",n.load());
    std::fprintf(f,"\nfirst_read");
    for(auto& n:gaps) std::fprintf(f,",%llu",n.load());
    std::fprintf(f,"\nmarket=%llu market_hits=%llu cost=%llu cost_hits=%llu merges=%llu other_maps=%llu terms=%llu\n",
        trade_queries[0].load(),trade_hits[0].load(),trade_queries[1].load(),trade_hits[1].load(),
        sources.load(),other_maps.load(),world_terms.load());
    std::fprintf(f,"\n[value.segments]\nname,calls,ms\n");
    for(unsigned i=0;i<Count;++i)
        std::fprintf(f,"%s,%llu,%.6f\n",names[i],parts[i].calls.load(),ms(parts[i].ticks.load()));
    for(unsigned i=0;i<4;++i)
        std::fprintf(f,"world%u,%llu,%.6f\n",i+1,world[i].calls.load(),ms(world[i].ticks.load()));
    std::fprintf(f,"\n");
    if(mode>=4){producers::report(f,done);return;}
    if(!feed)return;
    static Audit saved{};
    static U across[Kinds]{},within[Kinds]{};
    static unsigned masks[8]{};
    static U pairs[8]{}, by_source[4]{};
    if(!finalized && !failure){
        if(!service && feed->head.load()){
            service=new(std::nothrow) Service{};
            if(service)service->track_pairs=mode==3;
            if(!service || !service->init(ordinal))failure=-1;
        }
        if(service && !failure){
            if(!service->drain(*feed))failure=-2;
            saved=service->stats;
            for(unsigned k=0;k<Kinds;++k){
                across[k]=service->bank.retained[k];
                within[k]=service->bank.repeated[k];
            }
            std::memset(masks,0,sizeof(masks));
            for(auto m:service->bank.used)++masks[m];
            std::memcpy(pairs,service->pairs,sizeof(pairs));
            std::memcpy(by_source,service->by_source,sizeof(by_source));
        }
        if(done && feed->head.load()==feed->tail.load())finalized=true;
        if(finalized || failure){ delete service; service=nullptr; }
    }
    auto& a=saved;
    std::fprintf(f,"[value.device]\nordinal=%u luid=%llu error=%d finalized=%d head=%llu tail=%llu drop=%llu waves=%llu peak=%llu mixed=%llu "
        "up=%llu full_up=%llu down=%llu pack_ms=%.6f resident_ms=%.6f full_ms=%.6f cpu_ms=%.6f\n",
        ordinal,(unsigned long long)a.luid,failure,int(finalized),feed->head.load(),feed->tail.load(),
        feed->dropped.load(),a.calls,a.largest,a.mixed,a.up,a.full_up,a.down,
        ms(a.pack_ticks),ms(a.gpu_ticks),ms(a.full_ticks),ms(a.cpu_ticks));
    std::fprintf(f,"goods_masks");
    for(auto m:masks)std::fprintf(f,",%u",m);
    std::fprintf(f,"\n\n[value.paths]\nkind,offered,rejected,checked,resident_errors,full_errors,cpu_errors,retained,within\n");
    for(unsigned i=0;i<Kinds;++i)
        std::fprintf(f,"%u,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",i,offered[i].load(),rejected[i].load(),
            a.compared[i],a.errors[i],a.full_errors[i],a.cpu_errors[i],across[i],within[i]);
    std::fprintf(f,"\n");
    if(mode==3){
        std::fprintf(f,"[value.shared]\nassembled=%llu assemble_ms=%.6f copies=%llu nested_ms=%.6f "
                     "maps=%llu auxiliary=%llu terms=%llu bad_state=%llu\n",
                     producer.calls.load(),ms(producer.ticks.load()),nested_copies.calls.load(),ms(nested_copies.ticks.load()),
                     state_merges.load(),state_other.load(),state_terms.load(),state_rows.load());
        std::fprintf(f,"state_good");
        for(auto n:pairs)std::fprintf(f,",%llu",n);
        std::fprintf(f,"\nsource");
        for(auto n:by_source)std::fprintf(f,",%llu",n);
        std::fprintf(f,"\n\n[value.lookups]\npath,samples,ms\n");
        for(unsigned i=0;i<4;++i)
            std::fprintf(f,"%u,%llu,%.6f\n",i,queries[i].calls.load(),ms(queries[i].ticks.load()));
        std::fprintf(f,"\n");
    }
}
} // namespace v3::value_study
