#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "need_runtime.hpp"
#include "phase_runtime.hpp"
#include "demand_delta.hpp"
#include <mutex>
#include <unordered_map>
#include "need_sites.hpp"
#include "weight_sum.hpp"
#include "../cuda/need_driver.hpp"
#include <MinHook.h>
#include <atomic>
#include <cstdio>

// Exclusive with dual-chain mode. Reuse the existing preserving Win64
// bridge: neither this cut nor its continuation consumes incoming flags.
extern "C" {
void dual_0();void dual_8();void dual_end_8();
extern void* v3_dual_finish[18];
extern void* v3_dual_original[18];
extern void* v3_dual_resume[18];
}
namespace v3::needs {
namespace {
using P=unsigned char*;
using A=std::atomic<U>;
using StateFn=U(WINAPI*)(P,unsigned char,unsigned);
using Resolve=P(WINAPI*)(const unsigned*);
using Size=P(WINAPI*)(P);
using Key=unsigned short(WINAPI*)(P,unsigned);
using Lookup=I*(WINAPI*)(P,I*,unsigned);
StateFn original{};
P image{};
Mode mode{};
unsigned ordinal{};
bool copy{};
U frequency{};
HANDLE wake{};
std::atomic<int> fault{};
std::atomic<bool> online{},mapped{};
A luid{};
bool streaming(){return mode==StreamCheck || mode==StreamGPU;}
StreamDriver* resident{};
struct Counts {
    A calls{},empty{},invalid{},busy{},stale{},timeouts{},mismatch{},checked{},applied{},fallback{},
      rows{},terms{},items{},columns{},launches{},combined{},submitted{},upload{},download{},
      pack_ns{},service_ns{},wait_ns{},peak_rows{},peak_terms{},peak_states{};
    A posted{},repeated{},peak_serial{},ready_at_return{},late_cpu{},flight_ns{};
} c;
template<class T> T get(P p,size_t off=0){return market_delta_fast::load_pod<T>(p+off);}
U now(){LARGE_INTEGER t;QueryPerformanceCounter(&t);return t.QuadPart;}
U ns(U t){return (now()-t)*1000000000/frequency;}
void maximum(A& counter,U n){
    U old=counter.load();
    while(old<n && !counter.compare_exchange_weak(old,n)){}
}
bool live(U gen){
    return online.load() && !fault.load() && session_reset::generation()==gen &&
        !__atomic_load_n(image+0x5c9d578,__ATOMIC_ACQUIRE) &&
        __atomic_load_n(reinterpret_cast<int*>(image+0x54658c8),__ATOMIC_ACQUIRE);
}

struct Slot;
struct Scope {
    P state,dest{};
    U generation;
    unsigned id,cols{};
    bool taken{},compare{};
    Slot* pending{};
    unsigned ticket{};
    U posted{};
    Answer expected;
    std::vector<I> reference;
    U began{},loop{};
    Production production;
    Scope(P st,U gen):state(st),generation(gen),id(get<unsigned>(st,8)){}
    bool owns()const{
        return session_reset::generation()==generation && id==get<unsigned>(state,8) &&
               dest==get<P>(state,0xaf8) && cols==get<unsigned>(state,0xb04);
    }
    bool fresh()const{return live(generation) && owns();}
    bool zero()const{
        for(unsigned k=0;k<cols;++k)if(get<I>(dest,8*k))return false;
        return true;
    }
};
thread_local Scope* current{};
using GroupFn=U(WINAPI*)(P,P,P,P,P,unsigned char,unsigned char);
using LevelFn=U(WINAPI*)(P,P,P,P,P,P);
GroupFn produce_group{};
LevelFn produce_level{};
struct GroupMeasure {
    Production& out;
    WeightIndex seen;
    bool disabled{};
};
thread_local GroupMeasure* producing{};

// Only the isolated weight modes install this pair. Outside the inner
// level the original manager access, defaults and callbacks are untouched.
struct Totals {
    U gen{},queries{},levels{},attempts{},edges{},visited{},present{},applied{},checked{},fallback{};
    P package{},source{};
    P* manager{};
    U pending{},expected{},shared{};
    weights::Dependencies dependencies;
    bool disabled{};
};
thread_local Totals* sums{};
struct SumCounters {
    A shared{},groups{},queries{},levels{},attempts{},edges{},visited{},present{},applied{},checked{},fallback{},ns{};
} sums_total;
U WINAPI sum_group(P a,P b,P st,P table,P e,unsigned char f,unsigned char g){
    const auto gen=session_reset::generation();
    if(sums || !st || !live(gen) || __builtin_return_address(0)!=image+0xdbc57e)
        return produce_group(a,b,st,table,e,f,g);
    Totals s{};s.gen=gen;sums=&s;
    const auto t=now();
    const auto value=produce_group(a,b,st,table,e,f,g);
    sums=nullptr;
    sums_total.ns+=ns(t);++sums_total.groups;
    sums_total.shared+=s.shared;sums_total.queries+=s.queries;sums_total.levels+=s.levels;
    sums_total.attempts+=s.attempts;sums_total.edges+=s.edges;
    sums_total.visited+=s.visited;sums_total.present+=s.present;
    sums_total.applied+=s.applied;sums_total.checked+=s.checked;sums_total.fallback+=s.fallback;
    return value;
}
U WINAPI sum_level(P a,P dst,P scratch,P package,P e,P f){
    auto* s=sums;
    if(!s || s->package || !f || !package || __builtin_return_address(0)!=image+0x1042cec)
        return produce_level(a,dst,scratch,package,e,f);
    ++s->levels;s->manager=nullptr;s->package=package;s->source=f;
    const auto result=produce_level(a,dst,scratch,package,e,f);
    if(s->pending){fault=-31;s->pending=0;}
    s->package=s->source=nullptr;s->manager=nullptr;
    return result;
}
bool probe_sum(Totals& s,dual::Registers& r){
    if(!r.rsi || r.r15<=r.rsi || r.rbx || !r.rax || r.rax>INT32_MAX ||
       r.r15-r.rsi!=40*r.rax || !r.rbp || get<P>(P(r.rbp),0x18)!=P(r.r13) ||
       // sum_level verifies the native caller before entering the
       // trampoline; the inner physical return now points to that wrapper.
       get<P>(P(r.rbp),0x128)!=s.package || get<P>(P(r.rbp),0x138)!=s.source ||
       get<P>(s.package,0x50)!=P(r.r13) || !live(s.gen))return false;
    if(!s.manager){
        using ResolveGoods=P*(WINAPI*)();
        s.manager=reinterpret_cast<ResolveGoods>(image+0x7d0400)();
        ++s.queries;
    }
    // Only the first loop has no intervening calls except the manager
    // bounds check. Read its live object and length again for every list.
    if(!s.manager || !*s.manager || get<unsigned>(*s.manager,0xf08))return false;
    const int limit=get<int>(*s.manager,0x8c);
    if(limit<=0)return false;
    U sum,visited,present,shared;
    if(s.disabled || (r.r12&15) || r.r12/16>=get<unsigned>(s.package,0x5c))return false;
    auto definition=get<P>(P(r.r13),r.r12);
    if(!definition || get<P>(definition,0x40)!=P(r.rsi) || get<unsigned>(definition,0x4c)!=r.rax)return false;
    const auto count=unsigned(r.rax);
    bool ok=s.dependencies.evaluate(definition,P(r.rsi),*s.manager,unsigned(limit),count,[&](unsigned i,int& k){
        auto def=get<P>(P(r.rsi),40*U(i)+0x20);
        if(!def)return false;
        k=get<int>(def,16);return true;
    },[&](unsigned i){return get<U>(s.source,32+8*U(i));},
    [&](unsigned i,U& v){
        auto values=get<P>(s.source,8);
        if(!values)return false;
        v=get<U>(values,8*U(i));return true;
    },sum,visited,present,shared);
    if(!ok)return false;
    s.shared+=shared;
    s.edges+=count;s.visited+=visited;s.present+=present;
    if(unsigned(mode)==weight_check){s.pending=r.sp;s.expected=sum;}
    else {r.rbx=sum;r.rsi=r.r15;++s.applied;}
    return true;
}
U WINAPI on_group(P a,P b,P st,P table,P e,unsigned char f,unsigned char g){
    if(!current || current->state!=st || producing || __builtin_return_address(0)!=image+0xdbc57e)
        return produce_group(a,b,st,table,e,f,g);
    auto& x=current->production;
    GroupMeasure group{x,{},false};
    producing=&group;
    const auto start=now();
    auto result=produce_group(a,b,st,table,e,f,g);
    x.group_ns+=ns(start);++x.groups;
    producing=nullptr;
    return result;
}
U WINAPI on_level(P a,P dst,P scratch,P package,P e,P f){
    if(!producing || !package || __builtin_return_address(0)!=image+0x1042cec)
        return produce_level(a,dst,scratch,package,e,f);
    auto& x=producing->out;
    ++x.levels;
    // Enumerate the same definition indices the native first loop visits.
    // Never cache market/price values across invocations.
    int n=get<int>(package,0x5c);
    auto list=get<P>(package,0x50);
    if(n>0 && list){
        x.source_terms+=n;
        for(int i=0;i<n;++i){
            auto def=get<P>(list,16*U(i));
            if(def){
                const auto count=get<int>(def,0x4c);
                if(count>0)x.alternatives+=count;
                if(!producing->disabled && count>=0){
                    // Repeated definition and list length are an opportunity,
                    // never authority to copy the earlier numeric result.
                    try {
                        auto& entries=producing->seen;
                        auto& item=entries.lookup(def,unsigned(count));
                        if(item.group){++x.repeat_terms;x.repeat_edges+=count;}
                        else entries.insert(item,def,unsigned(count),0,unsigned(count));
                    }catch(...){producing->disabled=true;++x.untracked;}
                }
            }
        }
    }
    const auto start=now();
    auto result=produce_level(a,dst,scratch,package,e,f);
    x.level_ns+=ns(start);
    return result;
}

// Per-state dictionary only. The original weight arrays cease to exist at
// 0xdbc8d3. No pointer or partial result is retained by the device service.
struct Dictionary {
    struct Entry {P data;unsigned size,first;};
    Entry cache[64]{};
    template<class T>
    bool weights(P table,P group,int level,T& in,unsigned& first,unsigned& count){
        const auto mask=get<unsigned>(table,0x14);
        const auto slots=get<P>(table,8);
        if(mask>=65536 || !slots || level<=0)return false;
        const unsigned end=mask+1+get<unsigned char>(table,0x18);
        unsigned j=get<unsigned>(group,0x14)&mask;
        for(unsigned probe=1;j<end && probe<=255;++j,++probe){
            const auto bucket=slots+40*j;
            if(get<unsigned char>(bucket,4)<probe)break;
            if(get<P>(bucket,8)!=group)continue;
            const auto levels=get<P>(bucket,16);
            if(!levels || level>get<int>(bucket,28))return false;
            auto header=levels+24*size_t(level-1);
            auto data=get<P>(header);
            count=get<unsigned>(header,12);
            if(!count){first=0;return true;}
            if(!data || count>0x7fffffffu)return false;
            if constexpr(std::is_same_v<T,Input>)if(count>max_items)return false;
            auto& e=cache[(std::uintptr_t(header)>>3)&63];
            if(e.data==data && e.size==count){first=e.first;return true;}
            first=in.items;
            for(unsigned i=0;i<count;++i){
                auto p=data+i*16;
                auto def=get<P>(p);
                if(!def || !in.add(get<I>(p,8),get<unsigned>(def,16)))return false;
            }
            e={data,count,first};
            return true;
        }
        // Preserve the native lazy default lookup, including its initializer.
        return false;
    }
};

template<class T>
bool gather(Scope& scope,const dual::Registers& r,T& in,unsigned* ids){
    constexpr bool dynamic=std::is_same_v<T,delta::Frame>;
    auto sp=P(r.sp);
    if(!r.rax || !r.rbp || P(r.r12)!=scope.state || get<P>(sp,0x78)!=scope.state ||
       get<P>(sp,0x70)!=P(r.rbp)+0x1d8)return false;
    auto table=get<P>(get<P>(sp,0x70));
    if(table!=P(r.rbp)-0x50)return false;
    scope.cols=get<unsigned>(scope.state,0xb04);
    scope.dest=get<P>(scope.state,0xaf8);
    if(!scope.cols || (!dynamic && scope.cols>width) || !scope.dest ||
       (dynamic && unsigned(mode)!=phase::Check && scope.cols>phase::cols) || !scope.zero())return false;
    auto heads=get<P>(P(r.rax));
    const auto groups=get<unsigned>(P(r.rax),12);
    if((!dynamic && groups>128) || (groups && !heads))return false;
    const int highest=get<int>(image,0x5c4583c);
    if(highest<1 || highest>65535)return false;
    in.reset({get<I>(image,0x5c44a90),get<I>(image,0x5c45350),get<I>(image,0x5c448d0)},scope.cols);
    Dictionary dict;
    WeightIndex index;
    for(unsigned g=0;g<groups;++g){
        auto h=heads+24*g;
        auto data=get<P*>(h);
        const unsigned n=get<unsigned>(h,12);
        if(n>(dynamic?UINT32_MAX:max_rows)-in.rows || (n && !data))return false;
        for(unsigned i=0;i<n;++i){
            P p=data[i];
            if(!p || get<unsigned>(p,0x40)!=scope.id)return false;
            if constexpr(dynamic)in.ids.push_back(get<unsigned>(p,8));
            else if(ids)ids[in.rows]=get<unsigned>(p,8);
            auto type=get<P>(p,0x10);
            if(!type)return false;
            int level=get<int>(p,0x50);
            level=level<1?1:(level>highest?highest:level);
            const auto base=get<I>(type,0x90);
            bool adjusted=false;
            if(get<unsigned char>(type,0x40)&2){
                auto id=get<unsigned>(p,0x44);
                P building=reinterpret_cast<Resolve>(image+0x98bb30)(&id);
                P def=building?get<P>(building,0xf0):nullptr;
                P owner=def?get<P>(def,0x168):nullptr;
                if(!owner)return false;
                adjusted=(get<unsigned char>(owner,0x40)&64)!=0;
            }
            // Keep the native validity, handle and modifier resolution.
            // No script or modifier recalculation is moved to the GPU.
            auto size=reinterpret_cast<Size>(image+0xe7a330)(p);
            if(!size)return false;
            const auto a=get<I>(size),b=get<I>(size,8);
            if(reinterpret_cast<Resolve>(image+0x735760)(reinterpret_cast<unsigned*>(p+0x40))!=scope.state)
                return false;
            auto key=reinterpret_cast<Key>(image+0x1716480)(type,0);
            auto mod=get<P>(scope.state,0x1928);
            I value{};
            if(!mod || reinterpret_cast<Lookup>(image+0x850830)(mod+0x10,&value,key)!=&value)return false;
            auto id=get<unsigned>(p,0x48);
            P resolved{};
            if constexpr(dynamic){
                // Preserve default-object handling and diagnostics on lookup
                // failure. Direct reads require the live full generation.
                auto manager=get<P>(image,0x5cabfc0);
                const auto key=id&0xffffffu;
                if(manager && key<get<unsigned>(manager,0x2c)){
                    auto entries=get<P>(manager,0x20);
                    if(entries && get<unsigned>(entries,16*U(key)+4)==(id&0xff000000u))
                        resolved=get<P>(entries,16*U(key)+8);
                }
                if(resolved)++scope.production.direct;
                else ++scope.production.fallback;
            }
            if(!resolved)resolved=reinterpret_cast<Resolve>(image+0x989840)(&id);
            auto group=resolved?get<P>(resolved,0x38):nullptr;
            if(!group)return false;
            unsigned first{},count{};
            if constexpr(dynamic){
                auto& entry=index.lookup(group,level);
                if(entry.group){
                    first=entry.first;count=entry.count;
                    ++scope.production.table_hits;
                }else{
                    ++scope.production.table_misses;
                    if(!dict.weights(table,group,level,in,first,count))return false;
                    index.insert(entry,group,level,first,count);
                }
            }else if(!dict.weights(table,group,level,in,first,count))return false;
            if(!in.append(a,b,base,value,adjusted,first,count))return false;
        }
    }
    return scope.fresh();
}

enum Status:unsigned { Free, Collecting, Ready, Running, Done, Abandoned };
struct Slot {
    std::atomic<unsigned> status{};
    HANDLE done{};
    Input in;
    Answer out;
    delta::Frame capture;
};
Slot slots[lanes];
Slot* claim(){
    for(unsigned i=0;i<(streaming()?channels:lanes);++i){
        auto& slot=slots[i];
        unsigned free=Free;
        if(!slot.status.compare_exchange_strong(free,Collecting))continue;
        if(streaming()){
            // A timed-out CPU caller may already have released its private
            // input. Its mapped channel is still owned by the GPU until ack.
            if(!online || sequence(resident->send->slot[i].ticket)!=sequence(resident->receive->slot[i].ack)){
                slot.status=Free;continue;
            }
        }
        return &slot;
    }
    return nullptr;
}
DWORD WINAPI stream_service(void*){
    StreamDriver driver;
    if(!driver.init(ordinal)){fault=driver.gpu.d.error?driver.gpu.d.error:-10;return 1;}
    resident=&driver;luid=driver.gpu.luid;mapped=true;online=true;
    while(!fault.load()){
        const auto t=now();
        if(!driver.run()){fault=driver.gpu.d.error?driver.gpu.d.error:-11;break;}
        c.service_ns+=ns(t);++c.launches;
    }
    online=false;
    // A previously admitted producer may still be reading an acknowledgement.
    for(auto& slot:slots)while(slot.status.load()!=Free)Sleep(1);
    return 1;
}
void submit_stream(Scope& x,Slot& s){
    auto& request=resident->send->slot[&s-slots];
    x.pending=&s;
    x.posted=now();
    x.ticket=post(request,s.in);
    ++c.posted;++c.submitted;
    c.upload+=offsetof(Input,row)+sizeof(Row)*s.in.rows+sizeof(Item)*s.in.items;
    c.rows+=s.in.rows;c.terms+=s.in.terms;c.items+=s.in.items;c.columns+=x.cols;
    maximum(c.peak_rows,s.in.rows);maximum(c.peak_terms,s.in.terms);
}
// Called after the native group destructor, still on the same state owner.
// Only the owned numeric snapshot survives. The GPU cannot target the game.
void finish_stream(Scope& x){
    auto& s=*x.pending;
    auto& reply=resident->receive->slot[&s-slots];
    const auto start=now();
    bool ready=sequence(reply.ack)==x.ticket;
    if(ready)++c.ready_at_return;
    while(!ready && live(x.generation) && ns(x.posted)<20000000){
        if(ns(start)<25000)YieldProcessor();else SwitchToThread();
        ready=sequence(reply.ack)==x.ticket;
    }
    c.wait_ns+=ns(start);
    c.flight_ns+=ns(x.posted);
    if(!x.owns()){++c.stale;fault=-12;return;}
    if(ready){
        c.download+=x.cols*sizeof(I);
        if(reply.serial>1)++c.repeated;
        maximum(c.peak_serial,reply.serial);
    }else ++c.timeouts;
    if(mode==StreamCheck){
        cpu(s.in,x.expected);
        if(std::memcmp(x.dest,x.expected.x,x.cols*sizeof(I)) ||
           (ready && std::memcmp(reply.answer.x,x.expected.x,x.cols*sizeof(I)))){
            ++c.mismatch;fault=-13;
        }else if(ready)++c.checked;
        else ++c.fallback;
        return;
    }
    if(!x.zero()){++c.stale;fault=-14;return;}
    // We have passed the original loop. Never re-enter it or run the group
    // destructor a second time. A late or unavailable device has no write right.
    if(!ready || !live(x.generation)){
        cpu(s.in,s.out);
        std::memcpy(x.dest,s.out.x,x.cols*sizeof(I));
        ++c.late_cpu;++c.fallback;
    }else{
        std::memcpy(x.dest,reply.answer.x,x.cols*sizeof(I));
        ++c.applied;
    }
}
DWORD WINAPI serve(void*){
    Driver driver;
    if(!driver.init(ordinal,copy)){fault=driver.gpu.d.error?driver.gpu.d.error:-1;return 1;}
    luid=driver.gpu.luid;mapped=driver.gpu.mapped;online=true;
    for(;;){
        WaitForSingleObject(wake,INFINITE);
        Batch batch;
        Slot* pending[lanes]{};
        for(auto& slot:slots){
            unsigned ready=Ready;
            if(!slot.status.compare_exchange_strong(ready,Running))continue;
            pending[batch.states]=&slot;
            if(!batch.append(driver.input(),slot.in)){fault=-2;return 1;}
        }
        if(!batch.states)continue;
        auto t=now();
        const bool ok=driver.run(batch);
        c.service_ns+=ns(t);
        if(!ok){fault=driver.gpu.d.error?driver.gpu.d.error:-3;return 1;}
        ++c.launches;c.submitted+=batch.states;c.combined+=batch.states>1;
        c.upload+=batch.upload();c.download+=batch.download();
        maximum(c.peak_rows,batch.rows);maximum(c.peak_terms,batch.terms);maximum(c.peak_states,batch.states);
        for(unsigned j=0;j<batch.states;++j){
            auto& slot=*pending[j];
            const auto& job=driver.input().jobs[j];
            std::memcpy(slot.out.x,driver.output().value+job.out,job.cols*sizeof(I));
            unsigned running=Running;
            if(slot.status.compare_exchange_strong(running,Done))SetEvent(slot.done);
            else slot.status=Free; // caller abandoned, no game write
        }
    }
}

// Timeout returns ownership only for a request not yet picked up. Once
// picked up, the service must finish before anyone can reuse the slot.
bool device(Slot& slot,U gen){
    ResetEvent(slot.done);
    const auto start=now();
    slot.status=Ready;
    SetEvent(wake);
    for(;;){
        unsigned state=slot.status.load();
        if(state==Done){c.wait_ns+=ns(start);return true;}
        if(!live(gen) || ns(start)>=20000000){
            if(state==Ready || state==Running){
                if(!slot.status.compare_exchange_strong(state,state==Ready?Free:Abandoned))continue;
                c.wait_ns+=ns(start);++c.timeouts;
                return false;
            }
        }
        WaitForSingleObject(slot.done,1);
    }
}
// Only phase-check retains history. The reference sees complete states before
// the bounded GPU queue is consulted. It never replaces the native loop.
struct History {
    std::mutex guard;
    U epoch{};
    std::unordered_map<unsigned,delta::State> states;
};
History past[32];
bool capture(Scope& scope,const dual::Registers& r,Slot& slot){
    auto& f=slot.capture;
    if(!gather(scope,r,f,nullptr) || !f.valid())return false;
    if(unsigned(mode)!=phase::Check)return phase::submit(scope.state,scope.dest,scope.id,f);
    auto& stripe=past[scope.id%std::size(past)];
    std::lock_guard lock(stripe.guard);
    if(stripe.epoch!=scope.generation){
        stripe.states.clear();stripe.epoch=scope.generation;
    }
    auto& prev=stripe.states[scope.id&0xffffff];
    delta::Counts counts{};
    const auto start=now();
    if(!prev.update(scope.generation,scope.id,f,counts))return false;
    scope.reference=prev.values;
    const auto& saved=prev.old;
    scope.production.copied=saved.items;
    const bool fits=saved.rows<=max_rows && saved.items<=max_items && saved.cols<=phase::cols;
    phase::observed(saved.rows,saved.items,saved.terms,counts,ns(start),fits);
    return phase::submit(scope.state,scope.dest,scope.id,saved);
}
U WINAPI on_state(P state,unsigned char flag,unsigned task){
    const auto gen=session_reset::generation();
    if(!state || flag!=1 || task!=1 || !live(gen) ||
       __builtin_return_address(0)!=image+0xe3146d || current)
        return original(state,flag,task);
    Scope scope(state,gen);
    struct Clear {
        Scope& scope;
        ~Clear(){current=nullptr;if(scope.pending)scope.pending->status=Free;}
    } clear{scope};
    current=&scope;
    if(unsigned(mode)==phase::Check)scope.began=now();
    const U result=original(state,flag,task);
    if(scope.began){
        const U elapsed=scope.loop?ns(scope.loop):0;
        const bool ok=!scope.reference.empty() && scope.fresh() &&
            !std::memcmp(scope.dest,scope.reference.data(),scope.reference.size()*sizeof(I));
        phase::verified(!scope.reference.empty(),ok,elapsed);
        phase::weights(scope.production);
    }
    if(scope.pending)finish_stream(scope);
    if(scope.compare){
        if(!scope.fresh() || std::memcmp(scope.dest,scope.expected.x,scope.cols*sizeof(I))){
            ++c.mismatch;fault=-4;
        }else ++c.checked;
    }
    return result;
}
} // namespace

int weight_boundary(dual::Registers& r,unsigned after) noexcept{
    auto* s=sums;
    if(!s || !s->package)return 0;
    if(after){
        if(s->pending && s->pending==r.sp){
            s->pending=0;
            if(r.rbx!=s->expected || r.rsi!=r.r15)fault=-32;
            else ++s->checked;
        }
        return 0;
    }
    ++s->attempts;
    try {
        if(!probe_sum(*s,r)){++s->fallback;return 0;}
    }catch(...){s->disabled=true;++s->fallback;return 0;}
    return unsigned(mode)==weight_cpu;
}
int boundary(dual::Registers& r) noexcept{
    auto* scope=current;
    if(!scope || scope->taken || !live(scope->generation) || P(r.r12)!=scope->state)return 0;
    if(unsigned(mode)>=phase::Check && !phase::active())return 0;
    scope->taken=true;
    ++c.calls;
    auto* s=claim();
    if(!s){++c.busy;++c.fallback;return 0;}
    auto t=now();
    bool ok=false;
    if(unsigned(mode)>=phase::Check){
        const bool audit=unsigned(mode)==phase::Check;
        if(audit)phase::began(ns(scope->began));
        try {ok=capture(*scope,r,*s);}
        catch(...){if(audit)phase::allocation_failed();}
        s->status=Free;
        if(audit){phase::collected(ns(t));scope->loop=now();}
        return ok && !audit;
    }
    ok=gather(*scope,r,s->in,nullptr);
    c.pack_ns+=ns(t);
    if(!ok || !s->in.terms || !s->in.valid()){
        if(ok && !s->in.terms)++c.empty;else ++c.invalid;
        ++c.fallback;s->status=Free;return 0;
    }
    if(streaming()){
        if(!scope->fresh() || !scope->zero()){++c.invalid;++c.fallback;s->status=Free;return 0;}
        submit_stream(*scope,*s);
        return mode==StreamGPU;
    }
    if(mode==Host){
        t=now();cpu(s->in,s->out);c.service_ns+=ns(t);
    }else if(!device(*s,scope->generation)){
        ++c.fallback;return 0;
    }
    struct Release{Slot* s;~Release(){s->status=Free;}} release{s};
    if(!scope->fresh() || !scope->zero()){++c.stale;++c.fallback;return 0;}
    c.rows+=s->in.rows;c.terms+=s->in.terms;c.items+=s->in.items;c.columns+=scope->cols;
    if(mode==Check){
        cpu(s->in,scope->expected);
        if(std::memcmp(s->out.x,scope->expected.x,scope->cols*sizeof(I))){++c.mismatch;fault=-5;}
        scope->compare=true;
        return 0;
    }
    std::memcpy(scope->dest,s->out.x,scope->cols*sizeof(I));
    ++c.applied;
    return 1;
}

bool prepare(P base,unsigned option,unsigned mask,unsigned device_id,bool force_copy) noexcept{
    if(option==weight_check || option==weight_cpu){
        LARGE_INTEGER hz{};
        if(mask!=1 || force_copy || !QueryPerformanceFrequency(&hz) || hz.QuadPart<=0)return false;
        for(const auto& site:producer_sites)if(std::memcmp(base+site.rva,site.bytes,24))return false;
        for(const auto& site:sum_sites)if(std::memcmp(base+site.rva,site.bytes,24))return false;
        image=base;ordinal=device_id;mode=Mode(option);frequency=hz.QuadPart;
        v3_dual_resume[8]=image+0x1045ea7;
        return MH_CreateHook(base+0x10427c0,reinterpret_cast<void*>(sum_group),reinterpret_cast<void**>(&produce_group))==MH_OK &&
            MH_CreateHook(base+0x1045d30,reinterpret_cast<void*>(sum_level),reinterpret_cast<void**>(&produce_level))==MH_OK &&
            MH_CreateHook(base+0x1045e51,reinterpret_cast<void*>(dual_8),&v3_dual_original[8])==MH_OK &&
            (option!=weight_check || MH_CreateHook(base+0x1045ea7,reinterpret_cast<void*>(dual_end_8),&v3_dual_finish[8])==MH_OK);
    }
    if(option<Check || option>phase::Gpu || mask!=(option>=phase::Check?5u:1u) ||
       (option!=Device && option!=Check && force_copy))return false;
    LARGE_INTEGER hz{};
    if(!QueryPerformanceFrequency(&hz) || hz.QuadPart<=0)return false;
    for(const auto& site:sites)if(std::memcmp(base+site.rva,site.bytes,24))return false;
    if(option>=StreamCheck)
        for(const auto& site:cleanup_sites)if(std::memcmp(base+site.rva,site.bytes,24))return false;
    if(option>=phase::Check){
        for(const auto& site:producer_sites)if(std::memcmp(base+site.rva,site.bytes,24))return false;
        if(!phase::prepare(base,option,device_id))return false;
    }
    if(option==phase::Check &&
       (MH_CreateHook(base+0x10427c0,reinterpret_cast<void*>(on_group),reinterpret_cast<void**>(&produce_group))!=MH_OK ||
        MH_CreateHook(base+0x1045d30,reinterpret_cast<void*>(on_level),reinterpret_cast<void**>(&produce_level))!=MH_OK))
        return false;
    image=base;ordinal=device_id;mode=Mode(option);copy=force_copy;frequency=hz.QuadPart;
    v3_dual_resume[0]=image+0xdbc8cf;
    return MH_CreateHook(image+0xdbbf70,reinterpret_cast<void*>(on_state),
                         reinterpret_cast<void**>(&original))==MH_OK &&
           MH_CreateHook(image+0xdbc883,reinterpret_cast<void*>(dual_0),&v3_dual_original[0])==MH_OK;
}
void start() noexcept{
    if(unsigned(mode)>=weight_check){online=true;return;}
    if(unsigned(mode)>=phase::Check){online=true;phase::start();return;}
    if(mode==Host){online=true;return;}
    if(streaming()){
        auto worker=CreateThread(nullptr,0,stream_service,nullptr,0,nullptr);
        if(!worker)fault=-9;else CloseHandle(worker);
        return;
    }
    wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!wake){fault=-6;return;}
    for(auto& s:slots){
        s.done=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!s.done){fault=-7;return;}
    }
    HANDLE worker=CreateThread(nullptr,0,serve,nullptr,0,nullptr);
    if(!worker)fault=-8;else CloseHandle(worker);
}
void report(void* handle) noexcept{
    if(unsigned(mode)>=weight_check){
        const auto& s=sums_total;
        char line[768];
        const int n=std::snprintf(line,sizeof(line),
            "ms=%llu pid=%lu mode=%u mask=1 ordinal=%u active=%u fail=%d groups=%llu levels=%llu queries=%llu"
            " attempts=%llu edges=%llu visited=%llu present=%llu checked=%llu applied=%llu fallback=%llu ns=%llu shared=%llu\n",
            GetTickCount64(),GetCurrentProcessId(),unsigned(mode),ordinal,unsigned(online.load()),fault.load(),
            s.groups.load(),s.levels.load(),s.queries.load(),s.attempts.load(),s.edges.load(),s.visited.load(),
            s.present.load(),s.checked.load(),s.applied.load(),s.fallback.load(),s.ns.load(),s.shared.load());
        DWORD written{};
        if(n<=0 || unsigned(n)>=sizeof(line) || !WriteFile(handle,line,n,&written,nullptr) || written!=unsigned(n))
            fault=-33;
        return;
    }
    if(unsigned(mode)>=phase::Check){phase::report(handle);return;}
    char buf[1536];
    int n=std::snprintf(buf,sizeof(buf),
        "ms=%llu pid=%lu mode=%u mask=1 ordinal=%u luid=%llu active=%u fail=%d mapped=%u"
        " calls=%llu empty=%llu invalid=%llu busy=%llu stale=%llu timeouts=%llu mismatch=%llu"
        " checked=%llu applied=%llu fallback=%llu rows=%llu terms=%llu items=%llu columns=%llu"
        " launches=%llu combined=%llu submitted=%llu upload=%llu download=%llu"
        " pack_ns=%llu service_ns=%llu wait_ns=%llu peak_rows=%llu peak_terms=%llu peak_states=%llu\n",
        GetTickCount64(),GetCurrentProcessId(),unsigned(mode),ordinal,luid.load(),unsigned(online.load()),
        fault.load(),unsigned(mapped.load()),c.calls.load(),c.empty.load(),c.invalid.load(),c.busy.load(),
        c.stale.load(),c.timeouts.load(),c.mismatch.load(),c.checked.load(),c.applied.load(),c.fallback.load(),
        c.rows.load(),c.terms.load(),c.items.load(),c.columns.load(),c.launches.load(),c.combined.load(),
        c.submitted.load(),c.upload.load(),c.download.load(),c.pack_ns.load(),c.service_ns.load(),c.wait_ns.load(),
        c.peak_rows.load(),c.peak_terms.load(),c.peak_states.load());
    if(streaming() && n>0 && unsigned(n)<sizeof(buf)){
        --n;
        const int extra=std::snprintf(buf+n,sizeof(buf)-n,
            " posted=%llu repeated=%llu peak_serial=%llu ready_at_return=%llu late_cpu=%llu flight_ns=%llu\n",
            c.posted.load(),c.repeated.load(),c.peak_serial.load(),c.ready_at_return.load(),
            c.late_cpu.load(),c.flight_ns.load());
        if(extra<=0 || unsigned(extra)>=sizeof(buf)-n){fault=-15;return;}
        n+=extra;
    }
    DWORD written{};
    if(n<=0 || unsigned(n)>=sizeof(buf) || !WriteFile(handle,buf,n,&written,nullptr) || written!=unsigned(n))
        fault=-9;
}
} // namespace v3::needs
