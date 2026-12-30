#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "resident_runtime.hpp"
#include "resident_dirty.hpp"
#include "resident_sites.hpp"
#include "../cuda/resident_driver.hpp"
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <memory>

extern "C" {
void dual_1();void dual_end_1();
void dual_15();void dual_end_15();
void dual_16();void dual_end_16();
void dual_17();void dual_end_17();
extern void* v3_dual_original[18];
extern void* v3_dual_finish[18];
extern void* v3_dual_resume[18];
}

namespace v3::resident {
namespace {
using P=unsigned char*;
using A=std::atomic<U>;
using dual::Registers;
using Invoke=U(WINAPI*)(P,P,P,P);
using Estimate=void*(WINAPI*)(void*,P,void*);
using Resolve=P(WINAPI*)(const unsigned*);
using Manager=P*(WINAPI*)();
using MutableSize=P(WINAPI*)(P);
using StateNeed=U(WINAPI*)(P,unsigned char,unsigned);
MutableSize size_fn{};
StateNeed state_fn{};
Invoke issue_fn[2]{},range_fn[3]{};
Estimate estimate{};
P image{};
Mode mode{};
unsigned ordinal{};
bool full(){return mode==Full;}
bool audit(){return mode==Verify || mode==ChangeCheck;}
bool journal(){return mode>=ChangeCheck;}
bool cpu_mode(){return mode==Host || mode==ChangeHost;}
template<class T> T get(P p,size_t off=0){return market_delta_fast::load_pod<T>(p+off);}
template<class T> void put(P p,T x){market_delta_fast::store_pod(p,x);}
U frequency{};
U now(){LARGE_INTEGER n;QueryPerformanceCounter(&n);return n.QuadPart;}
U ns(U t){return (now()-t)*1000000000/frequency;}
std::atomic<int> fault{};
std::atomic<bool> online{};
A luid{};
bool live(U gen){
    return online.load() && !fault.load() && session_reset::generation()==gen &&
        !__atomic_load_n(image+0x5c9d578,__ATOMIC_ACQUIRE);
}

struct Counts {
    A population{},markets_seen{},members_seen{},words_seen{},patches{},pop_jobs{},sum_jobs{},blend_jobs{},
      unchanged{},batches{},launches{},upload{},download{},pack_ns{},service_ns{},wait_ns{},timeouts{},
      contention{},invalid{},stale{},mismatch{},estimates{},subscribed{},ai_reused{},market_reads{};
    A calls[4]{},checks[4]{},applied[4]{},misses[4]{};
    A intents{},merged{},repairs{},seeds{},delta_rows{},delta_jobs{},delta_bytes{},delta_batches{},
      state_marks{},state_rows{},state_skip{},deferred{},blocked{},peak_wait_ns{},publish_ns{};
} c;
// Marks are hints, never permission to trust a value. Only numeric keys
// survive until the next drain. A full handle and both source words are
// required again at the original read site, even for a clean slot.
WriteSet<pops> pop_writes;
WriteSet<states> state_writes;
std::atomic<unsigned> last_handle[pops]{};
bool refresh_state[states]{};
void request_pop(unsigned id,bool repair){
    const unsigned p=id&0xffffff;
    if(p>=pops)return;
    last_handle[p].store(id,std::memory_order_relaxed);
    const bool first=pop_writes.mark(p);
    if(repair){++c.repairs;return;}
    ++c.intents;
    if(!first)++c.merged;
}
P WINAPI writing_size(P pop){
    if(pop && live(session_reset::generation()))request_pop(get<unsigned>(pop,8),false);
    return size_fn(pop);
}
U WINAPI writing_state(P state,unsigned char flag,unsigned task){
    if(state && live(session_reset::generation())){
        state_writes.mark(get<unsigned>(state,8)%states);
        ++c.state_marks;
    }
    return state_fn(state,flag,task);
}
struct Pop {
    unsigned id;
    bool valid;
    I a,b,q,total;
};
struct State {
    unsigned id,round,market,length,dirt,valid;
    P ptr;
    I demand[width],weight,answer[width];
};
struct Market {
    P ptr;
    unsigned first,count,n,dirt;
    bool valid;
    I answer[width];
};
struct Book {
    Mirror mirror;
    DirtyPeople pending;
    Pop pop[pops];
    State state[states];
    Market market[markets];
    unsigned member[members],popTag[pops],round;
    std::atomic<unsigned> watched[states];
    std::atomic<unsigned> published[markets];
    I scale,div;
    unsigned number;
    bool rules;
    void clear(){
        mirror.reset();rules=false;number=0;
        for(auto& a:pop)a.valid=false;
        for(auto& a:state){a.round=0;a.valid=0;a.ptr=nullptr;}
        for(auto& a:market)a.valid=false;
        for(auto& a:watched)a=0;
        for(auto& a:published)a=0;
    }
} book;

// One serialization point for both producers. The writer token covers
// packing, device use, return and host publication, even on late delivery.
struct Batch {
    std::atomic<unsigned> refs{},issued[2]{},started[2]{},completed[2]{};
    std::atomic<unsigned> accepted[2]{};
    U epoch{};
    unsigned token{};
    Packet* in{};
    Result* out{};
    HANDLE wake{},done{};
    bool acquire(){
        unsigned n=refs.load();
        do{if(n>=none-1)return false;}while(!refs.compare_exchange_weak(n,n+1));
        return true;
    }
    void release(){--refs;}
    bool lock(){unsigned zero=0;return refs.compare_exchange_strong(zero,none);}
} b;

bool changed(unsigned key,I value,bool& dirty){
    auto& m=book.mirror;
    dirty|=full() || !m.present[key] || m.value[key]!=value;
    ++c.words_seen;
    return m.put(*b.in,key,value,full());
}

// The first pass (also after reset or rule change) builds a full baseline.
// Later passes touch the pages for written or previously missed slots only.
bool deltas(P db,unsigned* active,P* pages,I scale,I div){
    auto& in=*b.in;
    auto& pending=book.pending;
    pending.count=0;
    const auto limit=get<U>(db,0x18);
    const unsigned visited=pop_writes.drain([&](unsigned p){
        auto& old=book.pop[p];
        const auto id=last_handle[p].load(std::memory_order_acquire);
        if(p>=limit || !(active[p>>5]&(1u<<(p&31))) || !pages[p>>10] || (id&0xffffff)!=p){
            old.valid=false;
            return;
        }
        const auto addr=pages[p>>10]+16*(p&1023);
        const auto a=get<I>(addr),d=get<I>(addr,8);
        if(old.valid && old.id==id && old.a==a && old.b==d)return;
        old.id=id;old.a=a;old.b=d;old.valid=false;
        pending.add(p); // One entry per distinct bit, at most pops.
    });
    if(!in.delta(pending.count,scale,div))return false;
    for(unsigned i=0;i<pending.count;++i){
        const auto k=pending.index[i];
        const auto& row=book.pop[k];
        if(!in.row(i,k,row.a,row.b))return false;
    }
    c.delta_rows+=visited;c.population+=visited;c.unchanged+=visited-in.main;
    c.words_seen+=2*visited;c.pop_jobs+=in.main;
    if(in.main){++c.delta_batches;c.delta_jobs+=in.main;c.delta_bytes+=in.bytes();}
    return true;
}

// Task 21 and statistics read the same two population columns. One job
// computes the two final scalars consumed in the original population loops.
bool people(P world){
    P db=get<P>(image,0x5cacfa0);
    if(!db || !world)return false;
    auto list=get<P*>(world,0x1c78);auto count=get<unsigned>(world,0x1c84);
    auto store=world+0x1580;
    auto lookup=get<P>(store,0xa8),entries=get<P>(store,0xc0);
    auto active=get<unsigned*>(db);auto pages=get<P*>(db,0x80);
    if(!list || !count || count>states || !lookup || !entries || !active || !pages)return false;
    I scale=get<I>(image,0x5c44a90),div=get<I>(image,0x5c45350);
    if(journal()){
        if(book.rules && book.scale==scale && book.div==div)
            return deltas(db,active,pages,scale,div);
        // Delta rows bypass the generic word mirror. A new baseline must
        // resend all rows, including values that changed back to seed data.
        pop_writes.drain([](unsigned){});
        book.mirror.reset();
        for(auto& p:book.pop)p.valid=false;
        ++c.seeds;
    }
    bool rule=!book.rules;
    if(!changed(factor,scale,rule) || !changed(divisor,div,rule))return false;
    book.rules=true;book.scale=scale;book.div=div;
    auto& in=*b.in;
    unsigned total=0;
    book.pending.count=0;
    for(unsigned i=0;i<count;i++){
        P st=list[i];if(!st)continue;
        unsigned sid=get<unsigned>(st,8),key=sid&0xffffff;
        if(key>=get<unsigned>(store,0xb4))continue;
        P slot=lookup+8*key;
        auto index=get<unsigned>(slot,4);
        if(get<unsigned>(slot)!=sid || index>=get<unsigned>(store,0xcc))continue;
        auto entry=entries+U(index)*32;
        auto groups=get<unsigned>(entry,12);auto heads=get<P>(entry);
        if(!get<unsigned char>(entry,24) || !heads || groups>128)continue;
        for(unsigned j=0;j<groups;j++){
            auto h=heads+24*j;
            auto n=get<unsigned>(h,12);auto rows=get<P*>(h);
            if(!rows || n>pops)continue;
            for(unsigned k=0;k<n;k++){
                auto row=rows[k];if(!row || get<unsigned>(row,0x40)!=sid)continue;
                auto id=get<unsigned>(row,8),p=id&0xffffff;
                if(p>=pops || p>=get<U>(db,0x18) || !(active[p>>5]&(1u<<(p&31))) ||
                   !pages[p>>10] || book.popTag[p]==book.round)continue;
                book.popTag[p]=book.round;
                P size=pages[p>>10]+16*(p&1023);
                I x=get<I>(size),y=get<I>(size,8);
                auto& old=book.pop[p];
                bool dirty=rule || !old.valid || old.id!=id;
                if(!changed(2*p,x,dirty) || !changed(2*p+1,y,dirty))return false;
                if(dirty){
                    if(!book.pending.add(p))return false;
                    old.id=id;old.a=x;old.b=y;old.valid=false;
                }
                ++total;
            }
        }
    }
    if(!book.pending.append(in))return false;
    c.population+=total;c.unchanged+=total-in.main;c.pop_jobs+=in.main;
    return total!=0;
}
unsigned pop_round{},market_round{};
unsigned slot_for(unsigned id){return id%states;}
P resolve(const unsigned* id){
    return reinterpret_cast<Resolve>(image+0x735760)(id);
}
bool economy(P* list,unsigned n){
    if(!list || !n || n>markets || !get<P>(image,0x5c3fa90))return false;
    auto mgr=reinterpret_cast<Manager>(image+0x7d0880)();
    if(!mgr || !*mgr || get<int>(*mgr,0xf08))return false;
    auto cols=get<unsigned>(*mgr,0x8c);auto defs=get<P*>(*mgr,0x80);
    if(!cols || cols>width || !defs)return false;
    for(unsigned k=0;k<cols;k++)if(!defs[k] || get<unsigned>(defs[k],16)!=k)return false;
    auto& in=*b.in;
    unsigned used=0;
    auto all=cols==32?~0u:(1u<<cols)-1;
    if(journal()){
        std::memset(refresh_state,0,sizeof(refresh_state));
        c.state_rows+=state_writes.drain([](unsigned s){refresh_state[s]=true;});
    }
    for(unsigned i=0;i<n;i++){
        auto market=list[i];if(!market)return false;
        auto& m=book.market[i];
        auto rows=get<unsigned>(market,0x7bc);auto ids=get<unsigned*>(market,0x7b0);
        if(rows>members-used || (rows && !ids))return false;
        bool reorder=full() || !m.valid || m.ptr!=market || m.first!=used || m.count!=rows || m.n!=cols;
        m.ptr=market;m.first=used;m.count=rows;m.n=cols;m.dirt=0;
        for(unsigned j=0;j<rows;j++){
            unsigned id=ids[j],s=slot_for(id);
            P st=resolve(ids+j);
            if(!st || st==get<P>(image,0x5ca9008) || get<unsigned>(st,8)!=id)return false;
            if(book.member[used]!=id)reorder=true;
            book.member[used]=id;
            if(!changed(membership+used,I(s),reorder))return false;
            ++used;
            auto& r=book.state[s];
            if(r.round==book.round){
                if(r.id!=id || r.ptr!=st || r.market!=i)return false;
                m.dirt|=r.dirt;continue; // Preserve duplicate contributions in the index.
            }
            auto len=get<unsigned>(st,0xb04);auto x=get<P>(st,0xaf8);
            if(len>width || (len && !x))return false;
            I weight=market_delta_fast::fixed_mul_100k(get<I>(st,0x58),get<I>(st,0x60));
            bool identity=r.id!=id || r.ptr!=st || r.market!=i || r.length!=len;
            const bool refresh=!journal() || refresh_state[s] || identity || reorder ||
                r.round!=market_round || !market_round;
            bool access_dirty=identity;
            if(!changed(access+s,weight,access_dirty))return false;
            r.round=book.round;r.id=id;r.ptr=st;r.market=i;r.length=len;r.weight=weight;
            if(access_dirty)r.valid=0;
            r.dirt=identity?all:0;
            if(!refresh){c.state_skip+=cols;continue;}
            for(unsigned k=0;k<cols;k++){
                auto value=k<len?get<I>(x,8*k):0;
                bool dirty=false;
                if(!changed(local+s*width+k,value,dirty))return false;
                r.demand[k]=value;
                if(dirty)r.dirt|=1u<<k;
            }
            m.dirt|=r.dirt;
        }
        if(reorder)m.dirt=all;
        m.valid=true;
    }
    for(unsigned i=n;i<book.number;i++)book.market[i].valid=false;
    book.number=n;
    for(unsigned i=0;i<n;i++){
        auto& m=book.market[i];
        for(unsigned k=0;k<cols;k++)if(m.dirt&(1u<<k)){
            if(!in.job(i*width+k,(U(m.first)<<32)|m.count))return false;
            c.market_reads+=m.count;
        }
    }
    for(unsigned s=0;s<states;s++){
        auto& r=book.state[s];if(r.round!=book.round)continue;
        auto& m=book.market[r.market];
        r.valid&=all&~(m.dirt|r.dirt);
        unsigned wanted=book.watched[s].load()&all;
        for(unsigned k=0;k<cols;k++)if((wanted&~r.valid)&(1u<<k)){
            if(!in.job(s*width+k,r.market*width+k,true))return false;
            if(!(m.dirt&(1u<<k)))++c.ai_reused;
        }
    }
    c.markets_seen+=n;c.members_seen+=used;
    c.sum_jobs+=in.main;c.blend_jobs+=in.ai;c.unchanged+=U(n)*cols-in.main;
    return true;
}
void complete(bool ok){
    const auto started=journal()?now():0;
    auto& in=*b.in;auto& out=*b.out;
    const unsigned phase=in.phase==PopDelta?unsigned(People):in.phase,id=b.token;
    if(!live(b.epoch) || b.issued[phase]!=id){ok=false;++c.stale;}
    if(ok){
        for(unsigned i=0;i<in.main;i++){
            const auto k=in.phase==PopDelta?in.slot(i):unsigned(in.list[in.changes+i].a);
            if(phase==People){
                auto& p=book.pop[k];
                p.q=out.value[2*i];p.total=out.value[2*i+1];p.valid=true;
            }else book.market[k/width].answer[k%width]=out.value[i];
        }
        for(unsigned j=0;j<in.ai;j++){
            const auto k=unsigned(in.list[in.changes+in.main+j].a);
            auto& r=book.state[k/width];
            r.answer[k%width]=out.value[in.main+j];
            r.valid|=1u<<(k%width);
        }
        (phase==People?pop_round:market_round)=book.round;
        b.accepted[phase]=id;
    }else{
        // A cancelled upload must not advance the mirror. Refresh every
        // dependent column next time even if the device finished late.
        book.clear();pop_round=market_round=0;
    }
    if(journal())c.publish_ns+=ns(started);
    b.refs.store(0,std::memory_order_release);
    b.completed[phase]=id;
    SetEvent(b.done);
}
std::unique_ptr<Store> host;
DWORD WINAPI service(void*){
    Driver d;
    if(!d.init(ordinal)){fault=d.gpu.d.error?d.gpu.d.error:-1;return 1;}
    std::unique_ptr<Result> check;
    if(audit()){
        host.reset(new(std::nothrow) Store);check.reset(new(std::nothrow) Result);
        if(!check || !host){fault=-2;return 1;}
    }
    luid=d.gpu.luid;b.in=&d.packet();b.out=&d.result();online=true;
    for(;;){
        WaitForSingleObject(b.wake,INFINITE);
        U t=now();bool ok=d.run();c.service_ns+=ns(t);
        auto& in=*b.in;
        if(!ok)fault=d.gpu.d.error?d.gpu.d.error:-3;
        else{
            ++c.batches;c.launches+=(in.changes!=0)+(in.main!=0)+(in.ai!=0);
            c.upload+=in.bytes();c.download+=in.result_bytes();
            if(check){
                cpu(in,*host,*check);
                if(std::memcmp(check.get(),b.out,in.result_bytes())){++c.mismatch;fault=-4;ok=false;}
            }
        }
        complete(ok);
        if(!ok)return 1;
    }
}
void begin(unsigned phase,unsigned token,U gen,P a,P ctx){
    auto old=b.started[phase].load();
    if(old>=token || !b.started[phase].compare_exchange_strong(old,token))return;
    if(!b.lock()){++c.contention;b.completed[phase]=token;return;}
    ResetEvent(b.done);
    if(b.epoch!=gen){book.clear();b.epoch=gen;pop_round=market_round=0;}
    b.token=token;b.in->reset(Phase(phase));book.mirror.next();
    if(!++book.round){
        book.clear();std::memset(book.popTag,0,sizeof(book.popTag));
        for(auto& s:book.state)s.round=0;
        pop_round=market_round=0;++book.round;
    }
    U t=now();bool ok=false;
    if(phase==People){
        auto root=get<P>(ctx,8);
        ok=root && people(get<P>(root,0x120));
    }else{
        U first=get<U>(a,16),last=get<U>(a,24);
        ok=first && last>first && !((last-first)%8) && (last-first)/8<=markets &&
            economy(reinterpret_cast<P*>(first),unsigned((last-first)/8));
    }
    c.pack_ns+=ns(t);
    if(!ok || !b.in->valid()){++c.invalid;complete(false);return;}
    c.patches+=b.in->changes;
    if(!b.in->changes && !b.in->main && !b.in->ai){complete(true);return;}
    if(cpu_mode()){
        t=now();cpu(*b.in,*host,*b.out);c.service_ns+=ns(t);complete(true);
    }else SetEvent(b.wake);
}

struct Context {
    unsigned kind,index,last;
    U gen;
    P focus;
    U pending{},expected{};
    P dest{};
    unsigned market{};
    U calls{},checks{},used{},miss{};
    unsigned token{};
    bool attached{},fallback{};
};
thread_local Context* active{};
void flush(const Context& x){
    c.calls[x.kind]+=x.calls;c.checks[x.kind]+=x.checks;
    c.applied[x.kind]+=x.used;c.misses[x.kind]+=x.miss;
}
template<unsigned K> U WINAPI issue(P a,P ctx,P range,P extra){
    const unsigned token=++b.issued[K];
    if constexpr(K==People){
        const auto gen=session_reset::generation();
        if(journal() && a && ctx && token && !active && live(gen))
            begin(People,token,gen,a,ctx);
    }
    return issue_fn[K](a,ctx,range,extra);
}
// The original code may prepare its local structures before touching a
// computed value. Only that first read needs the published snapshot.
bool attach(Context& x){
    if(x.attached)return true;
    if(x.fallback)return false;
    x.fallback=true;
    const unsigned phase=x.kind==1?Economy:People;
    ++c.deferred;
    if(b.completed[phase]!=x.token && x.kind!=2){
        ++c.blocked;
        const auto t=now();
        while(live(x.gen) && b.issued[phase]==x.token && b.completed[phase]!=x.token){
            if(ns(t)>=20000000){++c.timeouts;return false;}
            if(WaitForSingleObject(b.done,1)==WAIT_OBJECT_0)SwitchToThread();
        }
        const auto dt=ns(t);
        c.wait_ns+=dt;
        auto peak=c.peak_wait_ns.load();
        while(peak<dt && !c.peak_wait_ns.compare_exchange_weak(peak,dt)){}
    }
    if(b.completed[phase]!=x.token || !b.acquire())return false;
    if(b.epoch!=x.gen || !live(x.gen) || b.issued[phase]!=x.token ||
       b.accepted[phase]!=x.token || !(phase==People?pop_round:market_round)){
        b.release();
        return false;
    }
    x.attached=true;
    return true;
}
template<unsigned K> U WINAPI invoke(P a,P ctx,P range,P extra){
    auto original=range_fn[K];const auto gen=session_reset::generation();
    if(!live(gen) || !a || !ctx || !range || active)return original(a,ctx,range,extra);
    const unsigned phase=K==1?Economy:People;
    const unsigned token=b.issued[phase].load();
    if(!token)return original(a,ctx,range,extra);
    if(journal()){
        if constexpr(K!=2)begin(phase,token,gen,a,ctx);
        Context x{K,get<unsigned>(range),get<unsigned>(range,4),gen,nullptr};
        x.token=token;
        struct Release {
            Context& x;
            ~Release(){active=nullptr;if(x.attached)b.release();}
        } guard{x};
        active=&x;
        auto result=original(a,ctx,range,extra);
        flush(x);
        return result;
    }
    if constexpr(K!=2){
        begin(phase,token,gen,a,ctx);
        if(b.completed[phase]!=token){
            U t=now();
            while(live(gen) && b.issued[phase]==token && b.completed[phase]!=token){
                if(ns(t)>=20000000){++c.timeouts;break;}
                if(WaitForSingleObject(b.done,1)==WAIT_OBJECT_0)SwitchToThread();
            }
            c.wait_ns+=ns(t);
        }
    }
    if(b.completed[phase]!=token || !b.acquire())return original(a,ctx,range,extra);
    struct Guard{~Guard(){active=nullptr;b.release();}} guard;
    if(b.epoch!=gen || !(phase==People?pop_round:market_round) || b.issued[phase]!=token)
        return original(a,ctx,range,extra);
    Context x{K,get<unsigned>(range),get<unsigned>(range,4),gen,nullptr};
    active=&x;
    auto r=original(a,ctx,range,extra);
    flush(x);return r;
}
void* WINAPI on_estimate(void* out,P args,void* detail){
    auto gen=session_reset::generation();
    if(active || !live(gen) || !args || detail || __builtin_return_address(0)!=image+0x164de5b ||
       !b.acquire())return estimate(out,args,detail);
    struct Guard{~Guard(){active=nullptr;b.release();}} guard;
    if(b.epoch!=gen || !market_round)return estimate(out,args,detail);
    Context x{3,0,0,gen,get<P>(args)};
    active=&x;++c.estimates;
    auto r=estimate(out,args,detail);
    flush(x);return r;
}
bool matches(Context& x,Registers& r,bool stats){
    P pop=P(stats?r.r12:r.rsi),src=P(r.rax);
    if(!pop || !src || (stats?get<P>(P(r.sp),0xa8)!=image+0xdcde1f:
        get<P>(P(r.sp),0x28)!=image+0xe70d03))return false;
    unsigned id=get<unsigned>(pop,8),p=id&0xffffff;
    if(p>=pops || (!journal() && book.popTag[p]!=pop_round))return false;
    auto& a=book.pop[p];
    if(!a.valid || a.id!=id || get<I>(src)!=a.a || get<I>(src,8)!=a.b){
        if(journal())request_pop(id,true);
        return false;
    }
    if(!stats && (get<I>(image,0x5c44a90)!=book.scale || get<I>(image,0x5c45350)!=book.div))return false;
    x.expected=U(stats?a.total:a.q);
    if(audit()){x.pending=stats?r.sp:r.sp+0x30;return true;}
    if(stats){
        r.r13=x.expected;r.rdi=U(I(get<int>(P(r.rcx),16)));r.rcx=r.r12;
    }else put(P(r.rbx),I(x.expected));
    return true;
}
bool market(Context& x,Registers& r){
    auto index=x.index++;
    if(index>=x.last || index>=book.number || get<P>(P(r.sp),0x68)!=image+0x10847cc)return false;
    auto& m=book.market[index];
    P obj=P(r.r15),db=P(r.rbx);
    if(!m.valid || m.ptr!=obj || !obj || !db || get<int>(db,0xf08) ||
       get<unsigned>(obj,0x7bc)!=m.count || get<unsigned>(db,0x8c)!=m.n ||
       get<unsigned>(obj,0x85c)!=m.n || !get<P>(image,0x5c3fa90))return false;
    auto defs=get<P*>(db,0x80);auto ids=get<unsigned*>(obj,0x7b0);auto dst=get<P>(obj,0x850);
    if(!defs || (m.count && !ids) || !dst)return false;
    for(unsigned i=0;i<m.n;i++)if(!defs[i] || get<unsigned>(defs[i],16)!=i)return false;
    for(unsigned i=0;i<m.count;i++){
        if(ids[i]!=book.member[m.first+i])return false;
        auto& s=book.state[slot_for(ids[i])];auto st=resolve(ids+i);
        if(!st || s.ptr!=st || s.id!=get<unsigned>(st,8) || s.round!=market_round ||
           s.length!=get<unsigned>(st,0xb04))return false;
        auto data=get<P>(st,0xaf8);
        auto n=s.length<m.n?s.length:m.n;
        if(n && (!data || data==dst || std::memcmp(data,s.demand,n*sizeof(I)))){
            if(journal())state_writes.mark(slot_for(ids[i]));
            return false;
        }
    }
    if(audit()){x.dest=dst;x.pending=r.sp;x.market=index;return true;}
    if(!live(x.gen))return false;
    std::memcpy(dst,m.answer,m.n*sizeof(I));r.rax=U(dst);
    book.published[index]=market_round;
    return true;
}
bool ai(Context& x,Registers& r){
    if(get<P>(P(r.sp),0xb8)!=image+0xc877e6 || P(r.r13)!=x.focus || !r.rbx)return false;
    unsigned id=get<unsigned>(x.focus,8),slot=slot_for(id),k=get<unsigned>(P(r.rbx),16);
    if(k>=width)return false;
    unsigned bit=1u<<k;
    if(!(book.watched[slot].fetch_or(bit)&bit))++c.subscribed;
    auto& s=book.state[slot];
    if(s.round!=market_round || s.id!=id || s.ptr!=x.focus || s.market>=book.number ||
       book.published[s.market]!=market_round || !(s.valid&bit))return false;
    auto& m=book.market[s.market];
    if(m.ptr!=P(r.rbp) || k>=m.n || s.weight!=I(r.rcx) || r.r8!=100000-r.rcx ||
       I(r.r9)!=(I(r.r8)>0?s.demand[k]:0) || I(r.r11)!=(s.weight>0?m.answer[k]:0))return false;
    x.expected=U(s.answer[k]);
    if(audit()){x.pending=r.sp;return true;}
    r.rcx=x.expected;r.r9=get<U>(P(r.sp),0x50);
    r.rbp=0x29f16b11c6d1e109ULL;r.rbx=0xb504f333;r.rdi=0x16a09e666ULL;
    return true;
}
} // namespace

int boundary(unsigned cut,Registers& r,unsigned after) noexcept{
    auto x=active;
    unsigned kind=cut==15?0:cut==1?1:cut==16?2:3;
    if(!x || kind!=x->kind || !live(x->gen))return 0;
    if(after){
        if(x->pending!=r.sp)return 0;
        x->pending=0;
        bool ok=false;
        if(cut==1){
            auto& m=book.market[x->market];
            ok=!std::memcmp(x->dest,m.answer,m.n*sizeof(I));
            if(ok)book.published[x->market]=market_round;
        }else if(cut==15)ok=r.rax && get<U>(P(r.rax))==x->expected;
        else ok=(cut==16?r.r13:r.rcx)==x->expected;
        if(!ok){++c.mismatch;fault=-100-int(cut);}
        else ++x->checks;
        return 0;
    }
    ++x->calls;
    if(journal() && kind!=3 && !attach(*x)){++x->miss;return 0;}
    bool ok=cut==1?market(*x,r):cut==17?ai(*x,r):matches(*x,r,cut==16);
    if(!ok){++x->miss;return 0;}
    if(audit())return 0;
    ++x->used;return 1;
}
bool prepare(P base,unsigned selection,unsigned mask,unsigned device,bool force_copy) noexcept{
    if(selection<Verify || selection>ChangeDevice || force_copy || mask!=5)return false;
    LARGE_INTEGER hz{};
    if(!QueryPerformanceFrequency(&hz) || hz.QuadPart<=0)return false;
    image=base;mode=Mode(selection);ordinal=device;frequency=U(hz.QuadPart);
    for(auto& s:sites)if(std::memcmp(base+s.rva,s.bytes,24))return false;
    auto hook=[&](unsigned off,auto replacement,auto& original){
        return MH_CreateHook(image+off,reinterpret_cast<void*>(replacement),
                             reinterpret_cast<void**>(&original))==MH_OK;
    };
    auto pair=[&](unsigned i,unsigned start,unsigned join,unsigned end,auto entry,auto exit){
        v3_dual_resume[i]=base+join;
        return hook(start,entry,v3_dual_original[i]) && (!audit() || hook(end,exit,v3_dual_finish[i]));
    };
    if(journal()){
        for(auto& s:write_sites)if(std::memcmp(base+s.rva,s.bytes,24))return false;
        if(!hook(0xe9efa0,writing_size,size_fn) || !hook(0xdbbf70,writing_state,state_fn))return false;
    }
    return hook(0xdde440,issue<People>,issue_fn[People]) &&
        hook(0x1060c00,issue<Economy>,issue_fn[Economy]) &&
        hook(0xe31420,invoke<0>,range_fn[0]) && hook(0x1084790,invoke<1>,range_fn[1]) &&
        hook(0xe39f40,invoke<2>,range_fn[2]) && hook(0xc86710,on_estimate,estimate) &&
        pair(15,0xe709f2,0xe70afb,0xe70d03,dual_15,dual_end_15) &&
        pair(16,0xe958c7,0xe958d5,0xe958d5,dual_16,dual_end_16) &&
        pair(1,0x1050e07,0x1050e93,0x1050e93,dual_1,dual_end_1) &&
        pair(17,0x1043eab,0x1043fce,0x1043fce,dual_17,dual_end_17);
}
void start() noexcept{
    b.done=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(!b.done){fault=-6;return;}
    if(cpu_mode()){
        host.reset(new(std::nothrow) Store);
        b.in=new(std::nothrow) Packet;b.out=new(std::nothrow) Result;
        if(!host || !b.in || !b.out){fault=-7;return;}
        online=true;return;
    }
    b.wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!b.wake){fault=-8;return;}
    auto thread=CreateThread(nullptr,0,service,nullptr,0,nullptr);
    if(!thread)fault=-9;else CloseHandle(thread);
}
void report(void* handle) noexcept{
    char line[3072];
    int n=std::snprintf(line,sizeof(line),
        "ms=%llu pid=%lu mode=%u mask=5 ordinal=%u luid=%llu active=%u fail=%d"
        " population=%llu markets_seen=%llu members_seen=%llu words_seen=%llu patches=%llu"
        " pop_jobs=%llu sum_jobs=%llu blend_jobs=%llu unchanged=%llu batches=%llu"
        " launches=%llu upload=%llu download=%llu pack_ns=%llu service_ns=%llu"
        " wait_ns=%llu timeouts=%llu contention=%llu invalid=%llu stale=%llu"
        " mismatch=%llu estimates=%llu subscribed=%llu ai_reused=%llu market_reads=%llu",
        GetTickCount64(),GetCurrentProcessId(),unsigned(mode),ordinal,luid.load(),
        unsigned(online.load()),fault.load(),
        c.population.load(),c.markets_seen.load(),c.members_seen.load(),c.words_seen.load(),c.patches.load(),
        c.pop_jobs.load(),c.sum_jobs.load(),c.blend_jobs.load(),c.unchanged.load(),c.batches.load(),
        c.launches.load(),c.upload.load(),c.download.load(),c.pack_ns.load(),c.service_ns.load(),
        c.wait_ns.load(),c.timeouts.load(),c.contention.load(),c.invalid.load(),c.stale.load(),
        c.mismatch.load(),c.estimates.load(),c.subscribed.load(),c.ai_reused.load(),c.market_reads.load());
    if(journal() && n>0 && unsigned(n)<sizeof(line))
        n+=std::snprintf(line+n,sizeof(line)-n,
            " intents=%llu merged=%llu repairs=%llu seeds=%llu delta_rows=%llu delta_jobs=%llu"
            " delta_bytes=%llu delta_batches=%llu state_marks=%llu state_rows=%llu state_skip=%llu"
            " deferred=%llu blocked=%llu peak_wait_ns=%llu publish_ns=%llu",
            c.intents.load(),c.merged.load(),c.repairs.load(),c.seeds.load(),c.delta_rows.load(),
            c.delta_jobs.load(),c.delta_bytes.load(),c.delta_batches.load(),c.state_marks.load(),
            c.state_rows.load(),c.state_skip.load(),c.deferred.load(),c.blocked.load(),
            c.peak_wait_ns.load(),c.publish_ns.load());
    const char* names[]={"need","market","statistics","investment"};
    for(unsigned j=0;j<4 && n>0 && unsigned(n)<sizeof(line);j++)
        n+=std::snprintf(line+n,sizeof(line)-n," %s=%llu,%llu,%llu,%llu",names[j],
            c.calls[j].load(),c.checks[j].load(),c.applied[j].load(),c.misses[j].load());
    if(n<=0 || unsigned(n)>=sizeof(line)-1)return;
    line[n++]='\n';DWORD written{};
    if(!WriteFile(handle,line,n,&written,nullptr) || written!=unsigned(n))fault=-10;
}
} // namespace v3::resident
