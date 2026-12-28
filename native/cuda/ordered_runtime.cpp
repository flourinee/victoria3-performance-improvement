#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "ordered_runtime.hpp"
#include "ordered_driver.hpp"
#include "../scheduling/session_reset.hpp"
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <cwchar>

namespace v3::cuda_market::ordered {
namespace {
using Byte=unsigned char;
using P=const Byte*;
using Manager=Byte** (WINAPI*)();
using Resolve=P (WINAPI*)(const unsigned*);
using Country=void* (WINAPI*)(P,P);
Country country{};
using Score=void* (WINAPI*)(void*,unsigned,P,P,P,P,P,P);
using Estimate=void* (WINAPI*)(void*,P,void*);
using Scale=Byte* (WINAPI*)(Byte*,I);
using Value=I* (WINAPI*)(P,I*,P,P,P);
using Market=I* (WINAPI*)(I*,P,P,P,P,P);
Score score{};
Estimate estimate{};
Scale scale{};
Value price_fn{};
Market market_fn{};
Byte* image{};
HANDLE wake{};
std::atomic<bool> enabled{},sleeping{};
std::atomic<int> error{};
enum class Mode : unsigned { off, cpu, verify, gpu, eager_verify, eager };
Mode mode{};
bool shadow() noexcept {return mode==Mode::verify || mode==Mode::eager_verify;}
bool predict() noexcept {return mode==Mode::gpu || mode==Mode::verify;}
using Count=std::atomic<U>;
Count scores{},frames{},vectors{},decoded{},invalid{},empty{},duplicates{},reentered{},
      forecasts{},predicted{},right{},wrong{},too_late{},trained{},skipped{},used_early{},
      enqueued{},squashed{},batches{},computed{},maximum{},peak{},ready{},busy{},
      value_checks{},value_hits{},demand_checks{},demand_hits{},nonzero{},mismatches{},
      stale{},order_errors{},capture_ticks{},device_ticks{},multi{},
      active_values{},active_demands{},out_of_order{},upload_bytes{},
      countries{},states{},prefetched{},prefetch_hits{};
LARGE_INTEGER frequency{};
template<class T> T get(P p,unsigned offset) noexcept {
    return market::load_pod<T>(p+offset);
}
bool current(U epoch) noexcept {
    return enabled.load(std::memory_order_acquire) && !error.load(std::memory_order_acquire) &&
           !__atomic_load_n(image+0x5c9d578,__ATOMIC_ACQUIRE) &&
           session_reset::generation()==epoch;
}
U now() noexcept { LARGE_INTEGER x{}; QueryPerformanceCounter(&x);return U(x.QuadPart); }
void max_count(Count& dst,U n) noexcept {
    auto x=dst.load(std::memory_order_relaxed);
    while(n>x && !dst.compare_exchange_weak(x,n,std::memory_order_relaxed)){}
}
void fail(int code) noexcept {
    error.store(code ? code : -1);
    enabled.store(false,std::memory_order_release);
    if(wake)SetEvent(wake);
}

struct Context {
    P state{},goods{},market_ptr{},need_mgr{};
    unsigned count{};
    I divisor{};
    bool load(P s,bool demand) noexcept {
        state=s;
        if(!s || !get<int>(image,0x54658c8))return false;
        auto mgr=reinterpret_cast<Manager>(image+0x7d0400)();
        if(!mgr || !(goods=*mgr) || get<int>(goods,0xf08))return false;
        count=get<unsigned>(goods,0x8c);
        if(!count || count>market::kMaxGoodsBitsetBits)return false;
        const auto tp=get<unsigned>(s,0xb50);
        unsigned m;
        if(get<Byte>(s,0x1230) && tp!=~0u){
            const auto treaty=reinterpret_cast<Resolve>(image+0xd2f040)(&tp);
            if(!treaty)return false;
            m=get<unsigned>(treaty,0x10);
        }else{
            const auto owner_id=get<unsigned>(s,0xeb0);
            const auto owner=reinterpret_cast<Resolve>(image+0x735ba0)(&owner_id);
            if(!owner)return false;
            m=get<unsigned>(owner,0xb1c);
        }
        market_ptr=reinterpret_cast<Resolve>(image+0x98aa40)(&m);
        if(!market_ptr)return false;
        if(demand){
            auto pp=reinterpret_cast<Manager>(image+0x7d0880)();
            if(!pp || !(need_mgr=*pp))return false;
            divisor=__atomic_load_n(reinterpret_cast<const I*>(image+0x5c40408),__ATOMIC_RELAXED);
        }
        return true;
    }
    bool extra(unsigned id,P num,P den,Pair& dst)const noexcept {
        return num && den && market::map_lookup_checked(num,int(id),int(count),dst.num) &&
               market::map_lookup_checked(den,int(id),int(count),dst.den);
    }
    bool prices(P good,P num,P den,Price& dst)const noexcept {
        const auto id=get<unsigned>(good,0x10);
        const auto standard=get<P>(image,0x5ca8288);
        const bool local=get<Byte>(good,0x40)&1;
        dst={};
        dst.access=local?0:get<I>(state,0x58);
        return id<count && extra(id,state+0xd0,state+0x80,dst.local) &&
               (local || extra(id,market_ptr+0x228,market_ptr+0x1d8,dst.world)) &&
               extra(id,standard,standard,dst.extra[0]) && extra(id,num,den,dst.extra[1]);
    }
    bool demand(P good,P delta,Demand& dst)const noexcept {
        const auto id=get<unsigned>(good,0x10);
        if(!need_mgr || id>=count || id>=get<unsigned>(need_mgr,0xf7c))return false;
        auto list=get<P>(need_mgr,0xf70);
        if(!list)return false;
        list+=24*id;
        const auto entries=get<P const*>(list,0);
        const unsigned n=get<unsigned>(list,12);
        if(n>needs || (n && !entries))return false;
        dst={};
        dst.count=n;
        dst.local=get<Byte>(good,0x40)&1;
        const auto unit=get<std::int16_t>(good,0x44);
        dst.price=I(unit>0 ? unit : 1)*market::kFixedScale;
        if(dst.local && !market::map_lookup_checked(delta,int(id),int(count),dst.limit))return false;
        if(!dst.local)dst.access=market::fixed_mul_100k(get<I>(state,0x58),get<I>(state,0x60));
        for(unsigned j=0;j<n;++j){
            auto need=entries[j];
            auto& r=dst.rows[j];
            if(!need || !snapshot(r.input,good,need,delta,state+0xce8,state+0xd88,goods,divisor))return false;
            auto k=get<unsigned>(need,0x10);
            if(I(U(market::kFixedScale)-U(dst.access))>0 && k<get<unsigned>(state,0xb04)){
                const auto data=get<const I*>(state,0xaf8);
                if(!data)return false;
                r.local=data[k];
            }
            if(dst.access>0 && k<get<unsigned>(market_ptr,0x85c)){
                const auto data=get<const I*>(market_ptr,0x850);
                if(!data)return false;
                r.world=data[k];
            }
        }
        return true;
    }
};

// A stamp identifies one numerical input, not a game object. An unfinished
// entry is never overwritten in its session. The worker can retire streams in
// any order. Only the caller's Order cursor may write a value back to the game.
constexpr unsigned slots=8192;
struct alignas(64) Cell {
    SRWLOCK lock{};
    enum State { vacant, pending, issued, complete } state{};
    U epoch{},stamp{};
    bool from_list{};
    Item input{};
    Answer answer{};
};
Cell cache[slots]{};
std::atomic<U> pending[slots/64]{};
struct Ticket { unsigned slot; U stamp; };
struct Route {
    Ticket ticket{};
    Answer answer{};
    bool valid{},available{},predicted{},from_list{};
};

void notify() noexcept {
    if(sleeping.exchange(false,std::memory_order_acq_rel))SetEvent(wake);
}
bool reserve(const Item& item,U epoch,Route& dst,bool& send,bool from_list=false) noexcept {
    if(mode==Mode::cpu) {
        dst.answer=compute(item);
        dst.valid=dst.available=true;
        return true;
    }
    const unsigned index=unsigned(fingerprint(item))&(slots-1);
    auto& cell=cache[index];
    if(!TryAcquireSRWLockExclusive(&cell.lock)){++busy;return false;}
    bool accepted=true;
    if(cell.epoch==epoch && cell.state!=Cell::vacant &&
       !std::memcmp(&cell.input,&item,sizeof(item))) {
        if(cell.state==Cell::complete){
            dst.answer=cell.answer;
            dst.available=true;
            ++ready;
        }
    } else if(cell.epoch==epoch && (cell.state==Cell::pending || cell.state==Cell::issued)) {
        ++busy;
        accepted=false;
    } else {
        cell.input=item;
        cell.epoch=epoch;
        cell.from_list=from_list;
        if(from_list)++prefetched;
        ++cell.stamp;
        cell.state=Cell::pending;
        pending[index/64].fetch_or(U(1)<<(index%64),std::memory_order_release);
        send=true;
        ++enqueued;
    }
    dst.ticket={index,cell.stamp};
    dst.valid=accepted;
    dst.from_list=accepted && cell.from_list;
    ReleaseSRWLockExclusive(&cell.lock);
    return accepted;
}

bool read_ready(Route& route,const Item& item,U epoch) noexcept {
    if(!route.valid)return false;
    if(route.available)return true;
    auto& cell=cache[route.ticket.slot];
    if(!TryAcquireSRWLockShared(&cell.lock))return false;
    if(cell.state==Cell::complete && cell.stamp==route.ticket.stamp &&
       cell.epoch==epoch && !std::memcmp(&cell.input,&item,sizeof(item))){
        route.answer=cell.answer;
        route.available=true;
    }
    ReleaseSRWLockShared(&cell.lock);
    return route.available;
}

struct Flight {
    struct Tag { Ticket ticket; U generation; };
    Tag jobs[batch_size]{};
    U start{},sequence{};
};
unsigned collect(Stream& lane,Flight& flight,unsigned& cursor) noexcept {
    unsigned n=0;
    for(unsigned k=0;k<slots/64 && n<batch_size;++k){
        const auto wi=cursor;
        cursor=(cursor+1)%(slots/64);
        if(!pending[wi].load(std::memory_order_acquire))continue;
        auto bits=pending[wi].exchange(0,std::memory_order_acq_rel);
        while(bits && n<batch_size) {
            const auto index=wi*64+std::countr_zero(bits);
            bits&=bits-1;
            auto& cell=cache[index];
            AcquireSRWLockExclusive(&cell.lock);
            if(cell.state==Cell::pending && current(cell.epoch)){
                lane.keys[n]=cell.input;
                flight.jobs[n++]={{index,cell.stamp},cell.epoch};
                cell.state=Cell::issued;
            }
            ReleaseSRWLockExclusive(&cell.lock);
        }
        if(bits)pending[wi].fetch_or(bits,std::memory_order_release);
    }
    return n;
}
bool publish(Stream& lane,const Flight& flight,unsigned n) noexcept {
    device_ticks+=now()-flight.start;
    for(unsigned i=0;i<n;++i)if(!i || shadow()){
        const auto oracle=compute(lane.keys[i]);
        if(std::memcmp(&oracle,&lane.results[i],sizeof(oracle))){
            ++mismatches;
            fail(-32);return false;
        }
    }
    computed+=n;
    for(unsigned i=0;i<n;++i){
        const auto& tag=flight.jobs[i];
        auto& cell=cache[tag.ticket.slot];
        AcquireSRWLockExclusive(&cell.lock);
        if(cell.state==Cell::issued && cell.stamp==tag.ticket.stamp &&
           cell.epoch==tag.generation && current(tag.generation)){
            cell.answer=lane.results[i];
            cell.state=Cell::complete;
        } else ++squashed;
        ReleaseSRWLockExclusive(&cell.lock);
    }
    return true;
}

DWORD WINAPI worker(void*){
    live::Driver driver;
    live::pipe::Api api;
    if(!driver.init(0) || !api.init(driver,false)){fail(driver.error);return 0;}
    Stream lanes[]={Stream(driver,api),Stream(driver,api),Stream(driver,api)};
    Flight flights[3]{};
    for(auto& s:lanes)if(!s.init()){fail(driver.error);return 0;}
    enabled=true;
    unsigned cursor=0;
    U sequence=0,last=0;
    while(enabled.load(std::memory_order_acquire)){
        unsigned depth=0;
        bool progress=false;
        for(unsigned k=0;k<3;++k){
            auto& lane=lanes[k];
            auto& flight=flights[k];
            if(lane.size){
                const int n=lane.poll(false);
                if(n<0){fail(driver.error);return 0;}
                if(!n){++depth;continue;}
                if(!publish(lane,flight,unsigned(n)))return 0;
                if(flight.sequence<last)++out_of_order;
                else last=flight.sequence;
                progress=true;
            }
            const auto n=collect(lane,flight,cursor);
            if(n){
                flight.sequence=++sequence;
                flight.start=now();
                if(!lane.submit(n)){fail(driver.error);return 0;}
                upload_bytes+=lane.upload;
                ++batches;max_count(maximum,n);
                ++depth;
                progress=true;
            }
        }
        max_count(peak,depth);
        if(progress)continue;
        if(depth){SwitchToThread();continue;}
        sleeping.exchange(true,std::memory_order_acq_rel);
        bool ok=true;
        for(auto& bits:pending)if(bits.load(std::memory_order_acquire)){ok=false;break;}
        if(ok && enabled.load() && WaitForSingleObject(wake,INFINITE)!=WAIT_OBJECT_0){fail(-30);break;}
        sleeping=false;
    }
    return 0;
}

// One bounded predictor per hashed scoring context. Its tag is just a hint.
// The learned trace contains only numerical values from a prior scoring call.
struct Prediction {
    U tag{},epoch{};
    unsigned n{};
    unsigned ids[width]{};
    Item items[width];
    Route routes[width]{};

};
struct History {
    SRWLOCK lock{};
    U tag{},epoch{};
    Confidence confidence{};
    unsigned n{},observations{};
    unsigned ids[width]{};
    Item items[width]{};
};
History history[2048];
thread_local Prediction* prediction{};
struct Frame {
    P args{},state{},delta{};
    unsigned ids[width]{},count{};
    P goods[width]{};
    Item items[width];
    Route routes[width]{};
    U epoch{};
    Order order{};
    bool market{},inside{},valid{};
};
thread_local Frame* frame{};
thread_local bool in_score{},in_estimate{};

U make_tag(unsigned id,P type) noexcept {
    // Do not retain an engine pointer. A collision can cause wasted work but
    // cannot authorize a hit. All inputs are witnessed again before use.
    U key=U(reinterpret_cast<std::uintptr_t>(type)>>4)^(U(id)<<32);
    key=(key^(key>>30))*0xbf58476d1ce4e5b9ULL;
    return key^(key>>29);
}
bool eligible(const History& h,U tag,U epoch) noexcept {
    return h.tag==tag && h.epoch==epoch && h.n &&
           (h.confidence.predict() || (h.observations&15)==0);
}

// Both country callers traverse a list of state handles. Only look up old
// numerical traces here. Resolving an unvisited state or calling eligibility
// checks early could change engine state. The list never authorizes retirement.
void* WINAPI on_country(P context,P owner) {
    const auto site=__builtin_return_address(0);
    const auto epoch=session_reset::generation();
    if(context && owner && predict() && current(epoch) &&
       (site==image+0x166b20a || site==image+0x166b244)){
        const auto record=get<P>(context,0);
        const auto type=record?get<P>(record,16):nullptr;
        const auto ids=get<P>(owner,0xd90);
        const auto n=get<unsigned>(owner,0xd9c);
        if(type && ids && n && n<=4096){
            ++countries;
            states+=n;
            bool send=false;
            for(unsigned i=0;i<n;++i){
                const auto tag=make_tag(get<unsigned>(ids,i*4),type);
                auto& h=history[tag&2047];
                if(!TryAcquireSRWLockShared(&h.lock))continue;
                if(eligible(h,tag,epoch)){
                    for(unsigned j=0;j<h.n;++j){
                        Route discard{};
                        reserve(h.items[j],epoch,discard,send,true);
                    }
                }
                ReleaseSRWLockShared(&h.lock);
            }
            if(send)notify();
        }
    }
    return country(context,owner);
}

void speculate(Prediction& p) noexcept {
    auto& h=history[p.tag&2047];
    if(!TryAcquireSRWLockShared(&h.lock))return;
    if(eligible(h,p.tag,p.epoch)){
        p.n=h.n;
        std::memcpy(p.items,h.items,p.n*sizeof(Item));
        std::memcpy(p.ids,h.ids,p.n*sizeof(unsigned));
    }
    ReleaseSRWLockShared(&h.lock);
    if(!p.n){++skipped;return;}
    ++forecasts;
    bool send=false;
    for(unsigned j=0;j<p.n;++j) {
        reserve(p.items[j],p.epoch,p.routes[j],send);
        ++predicted;
    }
    if(send)notify();
}

void train(const Frame& f,bool matched) noexcept {
    if(!prediction || !predict())return;
    auto& p=*prediction;
    auto& h=history[p.tag&2047];
    if(!TryAcquireSRWLockExclusive(&h.lock))return;
    if(h.tag!=p.tag || h.epoch!=f.epoch){
        h.tag=p.tag;h.epoch=f.epoch;h.confidence={};h.observations=0;
    } else if(p.n)h.confidence.train(matched);
    ++h.observations;h.n=f.count;
    std::memcpy(h.items,f.items,f.count*sizeof(Item));
    std::memcpy(h.ids,f.ids,f.count*sizeof(unsigned));
    ReleaseSRWLockExclusive(&h.lock);
    ++trained;
}

// 0x166b7c9: preserve all eight Win64 arguments, including the four
// stack arguments. The original loop still selects the score kind.
void* WINAPI on_score(void* out,unsigned kind,P a,P b,P c,P d,P e,P f) {
    if(in_score || kind>2 || !a || !c || !predict() ||
       __builtin_return_address(0)!=image+0x166b7ce || !current(session_reset::generation()))
        return score(out,kind,a,b,c,d,e,f);
    Prediction p;
    in_score=true;
    struct Leave{~Leave(){prediction=nullptr;in_score=false;}} leave;
    p.tag=make_tag(get<unsigned>(c,8),a);
    p.epoch=session_reset::generation();
    prediction=&p;
    ++scores;
    speculate(p);
    return score(out,kind,a,b,c,d,e,f);
}

void* WINAPI on_estimate(void* out,P args,void* breakdown) {
    auto* outer=frame;
    frame=nullptr;
    struct Exit { Frame* prior; ~Exit(){frame=prior;} } exit{outer};
    if(in_estimate){++reentered;return estimate(out,args,breakdown);}
    const auto epoch=session_reset::generation();
    if(!out || !args || breakdown || __builtin_return_address(0)!=image+0x164de5b ||
       !current(epoch) || get<I>(args,0x20)==get<I>(args,0x30))return estimate(out,args,breakdown);
    Frame f;
    f.state=get<P>(args,0);
    if(!f.state)return estimate(out,args,breakdown);
    f.epoch=epoch;f.args=args;
    f.market=get<int>(args,0x18)==0;
    in_estimate=true;
    struct Guard { ~Guard(){in_estimate=false;} } guard;
    ++frames;
    frame=&f;
    void* result=estimate(out,args,breakdown);
    if(f.valid && f.order.stage!=Order::Stage::first)++order_errors;
    return result;
}

bool prepare_vector(Frame& f, P map) noexcept {
    // 0xc873a0 uses rbp+0xf0. The list is at rbp+0x240, with count at
    // +0x24c. The other extra order map starts at +0x140.
    auto n=get<unsigned>(map,0x24c-0xf0);
    if(!n){++empty;return false;}
    if(n>width || get<unsigned>(map,0x248-0xf0)<n)return false;
    auto list=get<P const*>(map,0x240-0xf0);
    if(!list || f.state!=get<P>(f.args,0) || (get<int>(f.args,0x18)==0)!=f.market)return false;
    f.delta=map;f.count=n;
    Context ctx;
    if(!ctx.load(f.state,f.market))return false;
    for(unsigned i=0;i<n;++i){
        auto g=f.goods[i]=list[i];
        if(!g)return false;
        f.ids[i]=get<unsigned>(g,0x10);
        for(unsigned j=0;j<i;++j)if(f.ids[i]==f.ids[j]){++duplicates;return false;}
        auto& item=f.items[i];
        item={};
        if(!ctx.prices(g,map,map+0x50,item.price))return false;
        if(f.market && !ctx.demand(g,map,item.demand))return false;
    }
    if(!current(f.epoch))return false;
    const auto* p=prediction;
    bool same=p && p->n==n && p->epoch==f.epoch && p->tag==make_tag(get<unsigned>(f.state,8),get<P>(f.args,8));
    bool send=false;
    for(unsigned i=0;i<n;++i) {
        auto& route=f.routes[i];
        route={};
        if(p && p->n && p->epoch==f.epoch && i<p->n && f.ids[i]==p->ids[i] &&
           !std::memcmp(&f.items[i],&p->items[i],sizeof(Item))){
            ++right;
            route=p->routes[i];route.predicted=route.valid;
        }else{
            if(p && p->n)++wrong;
            same=false;
        }
        if(!route.valid)reserve(f.items[i],f.epoch,route,send);
    }
    if(send)notify();
    train(f,same);
    decoded+=n;
    if(n>1)++multi;
    return true;
}

Byte* WINAPI on_scale(Byte* map,I factor) {
    auto result=scale(map,factor);
    auto* f=frame;
    if(!f || f->inside || __builtin_return_address(0)!=image+0xc873a5)return result;
    if(!map || map!=result || !current(f->epoch)){f->valid=false;return result;}
    ++vectors;
    f->inside=true;
    f->order={};
    auto t=now();
    f->valid=prepare_vector(*f,map);
    if(!f->valid && get<unsigned>(map,0x24c-0xf0))++invalid;
    capture_ticks+=now()-t;
    f->inside=false;
    return result;
}

// These are the only retirement points. No queued job owns a game pointer.
// A rejected suffix resumes at its current native call, never at the start.
bool retire_price(Frame& f,bool first,P state,P good,P num,P den,I& v) noexcept {
    if(!good || !num || !den || state!=f.state || !current(f.epoch))return false;
    const auto id=get<unsigned>(good,0x10);
    if(first){
        if(!f.order.first(f.ids,f.count,id) || num!=get<P>(image,0x5ca8288) || num!=den)
            return f.order.stop();
    }else if(!f.order.consume(Order::Stage::second,f.ids[f.order.index],id,f.market) ||
             num!=f.delta || den!=num+0x50)return f.order.stop();
    const auto i=f.order.index;
    if(good!=f.goods[i])return f.order.stop();
    ++active_values;
    auto& route=f.routes[i];
    if(!read_ready(route,f.items[i],f.epoch)){++too_late;return false;}
    Context current_ctx;
    Price value{};
    if(!current_ctx.load(state,false) || !current_ctx.prices(good,f.delta,f.delta+0x50,value) ||
       std::memcmp(&value,&f.items[i].price,sizeof(value)) || !current(f.epoch)){
        ++stale;return f.order.stop();
    }
    if(route.predicted)++used_early;
    if(route.from_list)++prefetch_hits;
    v=first?route.answer.before:route.answer.after;
    return true;
}
I* WINAPI on_value(P state,I* out,P good,P num,P den) {
    auto* f=frame;
    const auto site=__builtin_return_address(0);
    if(!f || !f->valid || f->inside || !out ||
       (site!=image+0xc8774f && site!=image+0xc87796))
        return price_fn(state,out,good,num,den);
    f->inside=true;
    struct Guard {Frame* f;~Guard(){f->inside=false;}} guard{f};
    I v{};
    const bool ok=retire_price(*f,site==image+0xc8774f,state,good,num,den,v);
    if(f->order.stage==Order::Stage::invalid){f->valid=false;++order_errors;}
    if(!ok)return price_fn(state,out,good,num,den);
    if(shadow()){
        I* result=price_fn(state,out,good,num,den);
        ++value_checks;
        if(result!=out || *out!=v){++mismatches;fail(-33);}
        return result;
    }
    if(!current(f->epoch))return price_fn(state,out,good,num,den);
    *out=v;
    ++value_hits;
    return out;
}

bool retire_market(Frame& f,P good,P state,P map,P orig,P state_map,I& value) noexcept {
    if(!good || state!=f.state || !f.market || map!=f.delta ||
       orig!=state+0xce8 || state_map!=state+0xd88 || !current(f.epoch))return f.order.stop();
    const auto i=f.order.index;
    if(good!=f.goods[i] || !f.order.consume(Order::Stage::demand,f.ids[i],get<unsigned>(good,0x10),true))
        return f.order.stop();
    ++active_demands;
    auto& route=f.routes[i];
    if(!read_ready(route,f.items[i],f.epoch)){++too_late;return false;}
    Context ctx;
    Demand current_input{};
    if(!ctx.load(state,true) || !ctx.demand(good,map,current_input) ||
        std::memcmp(&current_input,&f.items[i].demand,sizeof(Demand)) || !current(f.epoch)){
        ++stale;return f.order.stop();
    }
    if(route.predicted)++used_early;
    if(route.from_list)++prefetch_hits;
    value=route.answer.delta;
    if(value)++nonzero;
    return true;
}

I* WINAPI on_market(I* out,P good,P state,P map,P orig,P state_map) {
    auto* f=frame;
    if(!f || !f->valid || f->inside || !out || __builtin_return_address(0)!=image+0xc877e6)
        return market_fn(out,good,state,map,orig,state_map);
    f->inside=true;
    struct Guard {Frame* f;~Guard(){f->inside=false;}} guard{f};
    I v{};
    const bool ok=retire_market(*f,good,state,map,orig,state_map,v);
    if(f->order.stage==Order::Stage::invalid){f->valid=false;++order_errors;}
    if(!ok)return market_fn(out,good,state,map,orig,state_map);
    if(shadow()){
        I* result=market_fn(out,good,state,map,orig,state_map);
        ++demand_checks;
        if(result!=out || *out!=v){++mismatches;fail(-34);}
        return result;
    }
    if(!current(f->epoch))return market_fn(out,good,state,map,orig,state_map);
    *out=v;
    ++demand_hits;
    return out;
}
template<class Fn>
bool hook(unsigned rva,Fn replacement,Fn& original) noexcept {
    return MH_CreateHook(image+rva,reinterpret_cast<void*>(replacement),
                         reinterpret_cast<void**>(&original))==MH_OK;
}
} // namespace

bool prepare(Byte* base,bool selected) noexcept {
    wchar_t flag[4]{};
    if(!selected || GetEnvironmentVariableW(L"V3PERF_ORDERED_BATCH",flag,4)!=1)return true;
    if(flag[0]<L'1' || flag[0]>L'5')return false;
    mode=Mode(flag[0]-L'0');
    if(!QueryPerformanceFrequency(&frequency) || frequency.QuadPart<=0)return false;
    image=base;
    if(std::memcmp(base+0x166b2d0,"\x48\x8b\xc4\x48\x89\x58\x08\x48\x89\x50\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d",24) ||
       std::memcmp(base+0x166b1fd,"\x48\x8b\xd6\x48\x8d\x4c\x24\x20\xe8\xc6\x00\x00\x00\x48\x8b\x9e\x18\x03\x00\x00\x48\x63\x86\x24",24) ||
       std::memcmp(base+0x166b230,"\x00\x00\xe8\x69\xa9\x0c\xff\x48\x8b\xd0\x48\x8d\x4c\x24\x20\xe8\x8c\x00\x00\x00\x48\x83\xc3\x04",24) ||
       std::memcmp(base+0x166b315,"\x48\x8b\xb2\x90\x0d\x00\x00\x48\x63\x82\x9c\x0d\x00\x00\x48\x8d\x04\x86\x48\x89\x45\xc8\x48\x3b",24) ||
       std::memcmp(base+0x164d390,"\x48\x89\x5c\x24\x08\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x89\x54\x24\x10\x55\x56\x57\x41\x54",24) ||
       std::memcmp(base+0x166b7b6,"\x4d\x8b\x4e\x08\x4d\x8b\x40\x10\x8b\x5c\x24\x44\x8b\xd3\x48\x8d\x4c\x24\x50\xe8\xc2\x1b\xfe\xff",24) ||
       std::memcmp(base+0x164de45,"\x45\x33\xc0\x48\x8d\x95\x30\x12\x00\x00\x48\x8d\x8d\x50\x10\x00\x00\xe8\xb5\x88\x63\xff\x48\x8d",24) ||
       std::memcmp(base+0xa38090,"\x8b\x44\x24\x48\x89\x41\x18\x8b\x44\x24\x40\x89\x41\x1c\x48\x8b\x44\x24\x28\x48\x89\x41\x20\x48",24) ||
       std::memcmp(base+0xc86710,"\x48\x89\x5c\x24\x08\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56",24) ||
       std::memcmp(base+0xc8738a,"\x48\x8d\x8d\x40\x01\x00\x00\xe8\x6a\x43\x80\x00\x48\x8b\xd3\x48\x8d\x8d\xf0\x00\x00\x00\xe8\x5b",24) ||
       std::memcmp(base+0xc873c0,"\x48\x8b\x8d\x40\x02\x00\x00\x48\x89\x4d\xc8\x48\x63\x85\x4c\x02\x00\x00\x48\x8d\x04\xc1\x48\x89",24) ||
       std::memcmp(base+0x148b700,"\x48\x89\x54\x24\x10\x57\x48\x83\xec\x50\x83\x79\x48\x00\x48\x8b\xf9\x75\x1f\x48\x85\xd2\x75\x1a",24) ||
       std::memcmp(base+0xc8772b,"\x4c\x8b\x0d\x56\x0b\x02\x05\x4c\x89\x4c\x24\x20\x4c\x8b\x44\x24\x70\x48\x8d\x55\xf0\x48\x8b\x85",24) ||
       std::memcmp(base+0xc87740,"\x48\x8b\x85\x48\x04\x00\x00\x48\x8b\x08\xe8\x51\x44\x13\x00\x49\x8d\x55\x60\x48\x8d\x4d\xf0\x48",24) ||
       std::memcmp(base+0xc87780,"\x48\x8d\x95\x98\x01\x00\x00\x48\x8b\x85\x48\x04\x00\x00\x48\x8b\x08\xe8\x0a\x44\x13\x00\x48\x8b",24) ||
       std::memcmp(base+0xc877cd,"\x8d\xf0\x00\x00\x00\x4c\x8b\x00\x48\x8b\x54\x24\x70\x48\x8d\x8d\x90\x01\x00\x00\xe8\xfa\xc4\x3b",24) ||
       std::memcmp(base+0xdbbba0,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x20\x57\x41\x56\x41\x57\x48\x83\xec\x20",24) ||
       std::memcmp(base+0xdb8350,"\x44\x89\x4c\x24\x20\x55\x41\x55\x41\x56\x48\x83\xec\x40\x41\xf6\x40\x40\x01\x4c\x8d\xa9\x80\x00",24) ||
       std::memcmp(base+0xdb8090,"\x44\x89\x4c\x24\x20\x55\x41\x55\x41\x56\x48\x83\xec\x40\x41\xf6\x40\x40\x01\x4c\x8d\xa9\xd0\x00",24) ||
       std::memcmp(base+0x1043ce0,"\x4c\x8b\xdc\x4d\x89\x4b\x20\x49\x89\x4b\x08\x53\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48",24) ||
       std::memcmp(base+0x1043dad,"\x49\x8b\xd6\x48\x8b\xcb\xe8\xb8\x15\x6d\x00\x4c\x8b\x20\x48\x63\x40\x0c\x49\x8d\x04\xc4\x48\x89",24) ||
       std::memcmp(base+0x1043de5,"\x48\x89\x44\x24\x28\x4c\x8b\xc3\x48\x8b\x84\x24\xe0\x00\x00\x00\x49\x8b\xd6\x48\x89\x44\x24\x20",24) ||
       std::memcmp(base+0x1043e38,"\x48\x8d\x94\x24\xc8\x00\x00\x00\x49\x8d\x4d\x18\xe8\xb7\x85\xd5\xff\x48\x8b\x8c\x24\xc8\x00\x00",24) ||
       std::memcmp(base+0x1044474,"\x48\x8b\xbc\x24\xd8\x00\x00\x00\x48\x2b\xc5\x48\x8b\xac\x24\xd0\x00\x00\x00\x4c\x03\xf8\x49\x83",24) ||
       std::memcmp(base+0x1044499,"\x41\xf6\x46\x40\x01\x0f\x84\x8f\x00\x00\x00\x49\x63\x5e\x10\x8b\xcb\xe8\xd1\x54\x44\x00\x84\xc0",24) ||
       std::memcmp(base+0xd9c400,"\x4c\x8b\x51\x40\x4c\x8b\xda\x4c\x8b\x49\x48\x48\xba\x66\xe6\x09\x6a\x01\x00\x00\x00\xb9\x33\xf3",24) ||
       std::memcmp(base+0x1715370,"\x48\x83\xec\x28\x48\x63\x42\x10\x85\xc0\x78\x1c\x3b\x81\x7c\x0f\x00\x00\x7d\x14\x48\x8d\x14\x40",24) ||
       std::memcmp(base+0x7d0400,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x41\x54\x41\x55\x41\x56\x41\x57",24) ||
       std::memcmp(base+0x7d0880,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x41\x54\x41\x55\x41\x56\x41\x57",24) ||
       std::memcmp(base+0x735ba0,"\x48\x83\xec\x58\x48\x8b\x05\x75\x86\x50\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b",24) ||
       std::memcmp(base+0x98aa40,"\x48\x83\xec\x58\x48\x8b\x05\x6d\x1d\x32\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b",24) ||
       std::memcmp(base+0xd2f040,"\x48\x83\xec\x58\x48\x8b\x05\x5d\xed\xf7\x04\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b",24) ||
       std::memcmp(base+0x1489980,"\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x40\x8b\xf9\x85\xc9\x0f\x88\x96\x00\x00",24))return false;
    return (!predict() || (hook(0x166b2d0,on_country,country) && hook(0x164d390,on_score,score))) && hook(0xc86710,on_estimate,estimate) &&
        hook(0x148b700,on_scale,scale) && hook(0xdbbba0,on_value,price_fn) &&
        hook(0x1043ce0,on_market,market_fn);
}

void start() noexcept {
    if(!image)return;
    if(mode==Mode::cpu){enabled=true;return;}
    wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!wake){fail(-35);return;}
    auto thread=CreateThread(nullptr,0,worker,nullptr,0,nullptr);
    if(!thread)fail(-36);
    else CloseHandle(thread);
}

std::size_t summary(char* buf,std::size_t cap) noexcept {
    if(!image || !buf || !cap)return 0;
    const int n=std::snprintf(buf,cap,
        "[ordered] mode=%u error=%d scores=%llu frames=%llu vectors=%llu decoded=%llu multi=%llu "
        "invalid=%llu empty=%llu duplicate=%llu nested=%llu forecasts=%llu predicted=%llu "
        "right=%llu wrong=%llu early=%llu trained=%llu skipped=%llu queued=%llu computed=%llu "
        "discarded=%llu batches=%llu max=%llu peak=%llu reordered=%llu ready=%llu busy=%llu "
        "late=%llu price=%llu market=%llu prices_checked=%llu markets_checked=%llu "
        "prices_used=%llu markets_used=%llu nonzero=%llu stale=%llu bad_order=%llu "
        "mismatch=%llu gather_us=%llu device_us=%llu "
        "countries=%llu states=%llu prefetch_sent=%llu prefetch_used=%llu h2d=%llu\n",
        unsigned(mode),error.load(),scores.load(),frames.load(),vectors.load(),decoded.load(),multi.load(),
        invalid.load(),empty.load(),duplicates.load(),reentered.load(),forecasts.load(),predicted.load(),
        right.load(),wrong.load(),used_early.load(),trained.load(),skipped.load(),enqueued.load(),computed.load(),
        squashed.load(),batches.load(),maximum.load(),peak.load(),out_of_order.load(),ready.load(),busy.load(),
        too_late.load(),active_values.load(),active_demands.load(),value_checks.load(),demand_checks.load(),
        value_hits.load(),demand_hits.load(),nonzero.load(),stale.load(),order_errors.load(),
        mismatches.load(),capture_ticks.load()*1000000/U(frequency.QuadPart),
        device_ticks.load()*1000000/U(frequency.QuadPart),countries.load(),states.load(),
        prefetched.load(),prefetch_hits.load(),upload_bytes.load());
    return n>0 && size_t(n)<cap ? size_t(n):0;
}
} // namespace v3::cuda_market::ordered
