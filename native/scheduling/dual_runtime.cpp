#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "dual_runtime.hpp"
#include "census_runtime.hpp"
#include "resident_runtime.hpp"
#include "need_runtime.hpp"
#include "phase_runtime.hpp"
#include "dual_policy.hpp"
#include "dual_sites.hpp"
#include "../cuda/dual_driver.hpp"
#include <MinHook.h>
#include <algorithm>
#include <cstdio>

extern "C" {
void* v3_dual_original[18]{};
void* v3_dual_finish[18]{};
void* v3_dual_resume[18]{};
}
namespace v3::dual {
namespace {
using B=unsigned char;
using P=B*;
using A=std::atomic<U>;
static_assert(sizeof(Registers)==128 && offsetof(Registers,sp)==120);
P image{};
Mode mode{};
unsigned mask{},ordinal{};
bool copy{};
HANDLE wake{};
U frequency{};
std::atomic<bool> active{},available{},mapped{};
std::atomic<int> fault{},driver_error{};
A waves{},grouped{},large{},sent{},received{},luid{},inflight{},stale{};
constexpr U wait_bins[]={1000,2000,4000,8000,16000,32000,50000,64000,128000,256000,
                         512000,1000000,2000000,4000000,8000000};
struct Counters {
    A calls{},unknown{},total{},eligible{},checked{},submitted{},g0{},g1{},host{},late{},
        reused{},verified{},mismatch{},pack_ns{},wait_ns{},use_ns{},native_ns{},probe{},busy{};
    A wait_hist[std::size(wait_bins)+1]{},peak_ns{};
    void waiting(U elapsed){
        wait_ns+=elapsed;
        unsigned i=0;
        while(i<std::size(wait_bins) && elapsed>wait_bins[i])++i;
        ++wait_hist[i];
        auto old=peak_ns.load();
        while(old<elapsed && !peak_ns.compare_exchange_weak(old,elapsed)){}
    }
} ledger[Tasks];
A pieces[14]{};
Page pages[2][states];
thread_local Feedback controls[Tasks][5];
U now(){LARGE_INTEGER n;QueryPerformanceCounter(&n);return U(n.QuadPart);}
U ns(U t){return (now()-t)*1000000000/frequency;}
bool audit(){return mode==Trace || mode==Check;}
bool live(U gen){
    return active.load() && !fault.load() && gen==session_reset::generation() &&
        !__atomic_load_n(image+0x5c9d578,__ATOMIC_ACQUIRE);
}
template<class T> T get(P p,std::ptrdiff_t off=0){return market_delta_fast::load_pod<T>(p+off);}
template<class T> void put(P p,T v){market_delta_fast::store_pod<T>(p,v);}
Task kind(unsigned i){return i==0?StateNeeds:i==1?MarketNeeds:i==2?CountryStats:StateStats;}
Page& page(Task t,unsigned id){return pages[t>=StateStats][id%states];}

struct Scope;
thread_local Scope* current{};
struct Scope {
    Scope* parent=current;
    P object;
    Task task;
    U gen=session_reset::generation(),version{};
    unsigned id{};
    Page* owner{};
    bool allowed{};
    Scope(P p,Task t,bool expected):object(p),task(t){
        current=this;
        if(!p || !live(gen))return;
        allowed=expected;
        if(!producer(t))return;
        id=get<unsigned>(p,8);
        auto& a=page(t,id);
        if(!allowed || !available){++a.revision;return;}
        version=a.begin(gen,id);
        if(version)owner=&a;
    }
    ~Scope(){
        if(owner){
            bool valid=live(gen) && get<unsigned>(object,8)==id;
            if(valid && task==StateNeeds)owner->lengths[0]=get<unsigned>(object,0xb04);
            if(valid && task==StateStats)for(unsigned j=0;j<vector_count;j++)
                owner->lengths[j]=get<unsigned>(object,0x1238+vectors[j]+12);
            owner->finish(version,valid);
        }
        current=parent;
    }
};
using NeedFn=U(WINAPI*)(P,B,unsigned);
using Fn=U(WINAPI*)(P);
NeedFn state_need{};
Fn state_stats{},country_stats{};
U WINAPI needs_scope(P p,B a,unsigned b){
    Scope s(p,StateNeeds,__builtin_return_address(0)==image+0xe3146d);
    return state_need(p,a,b);
}
U WINAPI stats_scope(P p){
    Scope s(p,StateStats,__builtin_return_address(0)==image+0xe39f7c);
    return state_stats(p);
}
U WINAPI country_scope(P p){
    Scope s(p,CountryStats,__builtin_return_address(0)==image+0x9fd53c);
    return country_stats(p);
}

struct Pin {Page* p;U version;};
struct Slot {
    Ticket state;
    HANDLE done{};
    Request r;
    Answer reference,result;
    Pin pins[max_terms/needs];
    unsigned readers{};
    Page* writer{};
    bool success{};
    // Accessed only on the original simulation thread.
    P dest[max_columns];
    U sp{},start{},generation{};
    unsigned cut{};
    bool delivered{};
    Page* pin(Task t,unsigned id){
        if(!available || readers==std::size(pins))return nullptr;
        auto& p=page(t,id);U v;
        if(!p.acquire(generation,id,v))return nullptr;
        pins[readers++]={&p,v};
        return &p;
    }
    bool fresh()const{
        for(unsigned i=0;i<readers;i++)if(pins[i].p->revision!=pins[i].version)return false;
        return live(generation);
    }
    void retire(){
        while(readers)pins[--readers].p->release();
        if(writer){--writer->pending;writer=nullptr;}
        state.phase.store(Free);
    }
} pool[max_jobs];
thread_local Slot* pending{};
thread_local bool inside{};
Slot* reserve(){
    static thread_local unsigned hint=GetCurrentThreadId()%max_jobs;
    for(unsigned j=0;j<max_jobs;j++){
        auto& s=pool[hint];
        if(s.state.claim())return &s;
        hint=(hint+1)%max_jobs;
    }
    return nullptr;
}
DWORD WINAPI serve(void*){
    Device gpu;
    if(!gpu.init(ordinal,copy)){
        driver_error=gpu.d.error?gpu.d.error:-1;return 1;
    }
    luid=gpu.luid;mapped=gpu.mapped;available=true;
    auto& q=gpu.packet();
    unsigned next=0;
    for(;;){
        q.reset();
        Slot* batch[max_jobs]{};
        unsigned work=0;
        for(unsigned i=0;i<max_jobs;i++){
            auto& s=pool[(next+i)%max_jobs];
            if(q.used>wave_words-max_input)break;
            if(s.state.phase.load()!=Offered || !s.state.start())continue;
            batch[q.count]=&s;
            if(!q.append(s.r)){fault=-2;s.success=false;
                --inflight;
                if(!s.state.finish())s.retire();
                else SetEvent(s.done);
                break;
            }
            work+=s.r.h.rows*s.r.h.n;
        }
        next=(next+1)%max_jobs;
        if(!q.count){WaitForSingleObject(wake,INFINITE);continue;}
        const bool ok=gpu.run();
        if(!ok){available=false;driver_error=gpu.d.error?gpu.d.error:-3;}
        ++waves;
        if(q.count>1)++grouped;
        if(work>=4096)++large;
        sent+=gpu.upload();received+=gpu.download();
        for(unsigned i=0;i<q.count;i++){
            auto& s=*batch[i];
            if(ok)std::memcpy(s.result.x,gpu.result().x+q.part[i].output,s.r.h.n*sizeof(I));
            s.success=ok;
            --inflight;
            if(!s.state.finish())s.retire();
            else SetEvent(s.done);
        }
        if(!ok)return 1;
    }
}

bool demand(Slot& s,Registers& r){
    P st=current->object;
    if(get<P>(P(r.r14),8)!=st || r.rbx<=r.r11 || (r.rbx-r.r11)%16)return false;
    auto n=(r.rbx-r.r11)/16;
    auto len=get<unsigned>(st,0xb04);
    auto x=get<P>(st,0xaf8);
    if(n>needs || len>needs || !x)return false;
    auto& a=s.r;a.reset(StateNeeds,unsigned(n));a.h.coefficient=get<I>(P(r.sp),0x48);
    for(unsigned i=0;i<n;i++){
        auto p=P(r.r11)+i*16;
        auto def=get<P>(p);
        if(!def)return false;
        auto k=get<unsigned>(def,16);
        if(k>=len)return false;
        s.dest[i]=x+8*k;a.key[i]=k;a.base[i]=get<I>(s.dest[i]);a.value[i]=get<I>(p,8);
    }
    return true;
}
bool market(Slot& s,Registers& r){
    auto m=P(r.r15),db=P(r.rbx);
    if(!m || !db || get<int>(db,0xf08))return false;
    unsigned n=get<unsigned>(db,0x8c),rows=get<unsigned>(m,0x7bc);
    auto defs=get<P*>(db,0x80);auto ids=get<unsigned*>(m,0x7b0);auto dst=get<P>(m,0x850);
    auto& a=s.r;a.reset(MarketNeeds,n,rows);
    if(!a.shape() || !defs || !ids || !dst || get<unsigned>(m,0x85c)!=n || !get<P>(image,0x5c3fa90))return false;
    for(unsigned i=0;i<n;i++){
        if(!defs[i] || get<unsigned>(defs[i],16)!=i)return false;
        s.dest[i]=dst+8*i;a.base[i]=0;
    }
    using Resolve=P(WINAPI*)(const unsigned*);
    for(unsigned j=0;j<rows;j++){
        const unsigned id=ids[j];
        auto st=reinterpret_cast<Resolve>(image+0x735760)(&id);
        if(!st || st==get<P>(image,0x5ca9008) || get<unsigned>(st,8)!=id)return false;
        auto x=get<P>(st,0xaf8);auto len=get<unsigned>(st,0xb04);
        if(len>needs || (len && !x) || x==dst)return false;
        auto p=s.pin(MarketNeeds,id);
        for(unsigned i=0;i<n;i++){
            auto v=i<len?get<I>(x,8*i):0;
            bool hit=p && i<len && p->lengths[0]==len && p->matches(i,v);
            a.source(j*n+i,v,hit?page_start(MarketNeeds,id)+i:none);
        }
    }
    return true;
}
bool country(Slot& s,Registers& r){
    auto src=P(r.rdx),dst=P(r.rcx);
    if(dst!=current->object+0xdf0 || !src || src==dst || !r.rbx)return false;
    auto id=get<unsigned>(P(r.rbx));
    if(get<unsigned>(src-0x1238,8)!=id)return false;
    auto& a=s.r;a.reset(CountryStats,0);
    auto p=s.pin(CountryStats,id);
    auto append=[&](P d,P x,unsigned k){
        unsigned i=a.h.n++;
        s.dest[i]=d;a.base[i]=get<I>(d);
        I v=get<I>(x);
        a.source(i,v,p && p->matches(k,v)?page_start(CountryStats,id)+k:none);
    };
    for(auto off:scalar_offsets)append(dst+off,src+off,scalar(off));
    for(unsigned j=0;j<vector_count;j++){
        auto off=vectors[j];auto len=get<unsigned>(src,off+12);
        auto m=get<unsigned>(dst,off+12);
        auto n=std::min(m,len);
        if(len>max_columns || m>max_columns || n>max_columns-a.h.n)return false;
        auto d=get<P>(dst,off),x=get<P>(src,off);
        if(n && (!d || !x || d==x))return false;
        for(unsigned i=0;i<n;i++)append(d+i*8,x+i*8,p && len==p->lengths[j]?lane(j,i):none);
    }
    return true;
}
// These ranges exclude every lookup, map insertion, notification and
// callback. Keep the original stack locals and live registers at each join.
bool population(Slot& s,Registers& r){
    P d=P(r.r14),pop=P(r.r12),b=P(r.rbp);
    if(!pop || d!=current->object+0x1238 || r.rbp!=r.sp+0x49)return false;
    auto& a=s.r;a.reset(StateStats,0);
    auto add=[&](P dst,unsigned k,I v){
        if(k==none)return false;
        unsigned i=a.h.n++;
        s.dest[i]=dst;a.base[i]=get<I>(dst);a.value[i]=v;a.key[i]=k;
        return true;
    };
    auto field=[&](unsigned off,I v){return add(d+off,scalar(off),v);};
    auto vec=[&](unsigned j,U i,I v){
        auto off=vectors[j];P x=get<P>(d,off);
        return x && i<get<unsigned>(d,off+12) && i<96 && add(x+i*8,lane(j,unsigned(i)),v);
    };
    switch(s.cut){
    case 3:{
        if(r.rdx>2)return false;
        I x=get<I>(pop,0x38);
        return field(8+unsigned(r.rdx)*8,r.r13) &&
            field(32,std::max<I>(0,I(0-U(x)))) && field(40,std::max<I>(0,x)) &&
            vec(0,r.rdi,r.r13) && vec(1,r.rdx,r.r13);
    }
    case 4:return vec(2,get<U>(b,-1),r.r13);
    case 5:return field(0x70,r.rax);
    case 6:{
        P src=get<P>(b,7);
        return src && (I(r.rax)<=0 || field(0x78,r.rbx)) && vec(3,get<unsigned>(b,0x77),get<I>(src));
    }
    case 7:return field(0x30,r.r13) && field(0x58,r.rdi) && field(0xb0,get<I>(b,-0x19));
    case 8:return field(0xa0,r.rbx);
    case 9:return field(0x80,r.r13) && field(0xa8,r.rbx);
    case 10:return field(0x98,r.rax);
    case 11:return vec(4,r.r15,r.rdx);
    case 12:{
        if(!B(r.rax))return field(0x48,r.rdi);
        P row=get<P>(P(r.rbx),0xf0);
        if(!row || !get<P>(row,0x168) || !get<P>(pop,16))return false;
        auto flags=get<B>(get<P>(row,0x168),0x40);
        return (!(flags&16) || field(flags&32?0x68:0x60,r.rdi)) &&
            field(get<B>(get<P>(pop,16),0x40)&4?0x40:0x38,r.rdi);
    }
    case 13:return field(0x50,r.rdi);
    default:return false;
    }
}
void resume(const Slot& s,Registers& r){
    auto b=P(r.rbp);
    switch(s.cut){
    case 0:r.rax=U(current->object);break;
    case 1:r.rax=U(s.dest[0]);break;
    case 3:
        put(b+0x6f,get<unsigned>(P(r.r12),0x48));put(b-1,r.rdx);put(b-0x19,U(0));
        r.r9=r.rbp+0x6f;r.r15=0;break;
    case 5:r.rcx=r.r14+0x198;break;
    case 6:
        r.rdi=s.r.value[s.r.h.n-1];put(b+7,r.rdi);r.rdx=get<unsigned>(b,0x77);break;
    case 7:r.rbx=s.r.value[2];break;
    }
}
bool scope_matches(unsigned cut,Registers& r,U gen){
    auto t=kind(cut);
    if(t!=MarketNeeds && (!current || !current->allowed || current->task!=t || current->gen!=gen))
        return false;
    auto sp=P(r.sp);
    switch(t){
    case StateNeeds:return get<P>(sp,0x38)==image+0xdbc8bd;
    case MarketNeeds:return get<P>(sp,0x68)==image+0x10847cc;
    case CountryStats:return get<P>(sp,0x68)==image+0x919823;
    case StateStats:return get<P>(sp,0xa8)==image+0xdcde1f;
    default:return false;
    }
}
U terms(unsigned cut,Registers& r){
    switch(cut){
    case 0:return r.rbx>r.r11?(r.rbx-r.r11)/16:0;
    case 1:return U(get<unsigned>(P(r.rbx),0x8c))*get<unsigned>(P(r.r15),0x7bc);
    case 2:{
        U n=scalar_count;
        for(auto off:vectors)n+=std::min(get<unsigned>(P(r.rcx),off+12),get<unsigned>(P(r.rdx),off+12));
        return n;
    }
    case 3:return 4+(r.rdx<=2);
    case 6:return 1+(I(r.rax)>0);
    case 7:return 3;
    case 9:return 2;
    case 12:return 1+(B(r.rax) && (get<B>(get<P>(get<P>(P(r.rbx),0xf0),0x168),0x40)&16));
    case 13:return unsigned(r.rax)==get<unsigned>(P(r.rcx),16);
    default:return 1;
    }
}
void tag(Slot& s,const Answer& a){
    if(!s.writer)return;
    for(unsigned i=0;i<s.r.h.n;i++)s.writer->put(s.r.key[i],a.x[i]);
}
void compare_native(Slot& s){
    auto& a=s.r;auto t=a.h.kind;auto& c=ledger[t];
    c.native_ns+=ns(s.start);
    bool ok=true;
    for(unsigned i=0;i<a.h.n;i++){
        unsigned j=i+1;
        if(t==StateNeeds)while(j<a.h.n && a.key[j]!=a.key[i])++j;
        if(t!=StateNeeds || j==a.h.n)ok&=get<I>(s.dest[i])==s.reference.x[i];
        if(s.delivered)ok&=s.result.x[i]==s.reference.x[i];
    }
    if(!ok){++c.mismatch;fault=-100-int(s.cut);return;}
    c.checked+=a.h.n*a.h.rows;
    if(s.delivered){
        tag(s,s.result);c.verified+=a.h.n*a.h.rows;
    }
}
void publish(Slot& s,Registers& r,const Answer& a){
    for(unsigned i=0;i<s.r.h.n;i++)put(s.dest[i],a.x[i]);
    resume(s,r);
}
// A delayed wave owns its pins until the worker has completed it.
// Do not touch s after cancellation transfers ownership.
enum Delivery { Ready, Waited, Miss, Detached };
Delivery submit(Slot& s,Counters& c,unsigned count){
    auto& a=s.r;
    if(producer(a.h.kind) && current->owner && !current->owner->pending.load()){
        s.writer=current->owner;++s.writer->pending;
        a.h.write_page=page_start(a.h.kind,current->id);
    }
    auto begin=now();
    ++inflight;c.submitted+=count;
    s.state.phase.store(Offered);SetEvent(wake);
    const bool ready=s.state.phase.load()==Done;
    const U budget=mode==Immediate?0:mode==Short?50000:mode==Auto?200000:2000000;
    if(!ready && budget){
        while(s.state.phase.load()!=Done){
            auto spent=ns(begin);
            if(spent>=budget || !available)break;
            if(budget-spent>=1000000 && spent>=8000)WaitForSingleObject(s.done,1);
            else if(spent>=8000)SwitchToThread();
            else YieldProcessor();
        }
    }
    const auto elapsed=ns(begin);c.waiting(elapsed);
    if((ready || (budget && elapsed<=budget)) && s.state.phase.load()==Done && s.success)
        return ready?Ready:Waited;
    c.late+=count;
    bool withdrawn=false;
    if(s.state.cancel(&withdrawn))return Detached;
    if(withdrawn)--inflight;
    if(s.state.phase.load()==Owned && !s.success && !available)++c.busy;
    return Miss;
}

bool run(unsigned cut,Registers& r,U gen){
    auto t=kind(cut);auto& c=ledger[t];
    U start=now(),num=terms(cut,r);
    if(!num)return false;
    ++c.calls;c.total+=num;pieces[cut]+=num;
    auto invalidate=[&]{
        if(producer(t) && current->owner && current->owner->revision.load()==current->version)
            ++current->owner->revision;
    };
    if(num>max_terms){invalidate();++c.unknown;return false;}
    const auto count=unsigned(num);
    auto& f=controls[t][size_bin(count)];
    const auto route=mode==Auto?f.route(gen,!available || inflight.load()>=max_jobs/2):Feedback::Device;
    // After warm-up the local route uses the untouched native range. Keep
    // it out of E (not validated on this call), but always charge it to T.
    if(mode==Auto && route==Feedback::Local && (f.warm>=8 || !available)){
        invalidate();
        return false;
    }
    auto s=reserve();
    if(!s){invalidate();++c.busy;return false;}
    s->cut=cut;s->generation=gen;s->sp=r.sp;s->delivered=false;s->success=false;
    const bool packed=cut==0?demand(*s,r):cut==1?market(*s,r):cut==2?country(*s,r):population(*s,r);
    auto& a=s->r;
    if(!packed || !a.valid() || a.h.n*a.h.rows!=count || !s->fresh()){
        invalidate();++c.unknown;s->retire();return false;
    }
    c.eligible+=count;c.pack_ns+=ns(start);
    if(producer(t) && current->owner)
        for(unsigned i=0;i<a.h.n;i++)current->owner->valid[a.key[i]]=false;
    const bool attempt=available && mode>=Check && route!=Feedback::Local;
    if(audit())cpu(a,s->reference);
    Delivery result=Miss;
    if(attempt){
        result=submit(*s,c,count);
        if(mode==Auto){
            if(route==Feedback::Probe)c.probe+=count;
            f.sample(ns(start),result>=Miss);
        }
        if(result==Detached)return false;
        s->delivered=result<Miss;
    }
    if(!s->fresh()){++stale;s->retire();return false;}
    if(audit()){
        pending=s;s->start=now();return false;
    }
    if(s->delivered && route!=Feedback::Probe){
        publish(*s,r,s->result);tag(*s,s->result);
        (result==Ready?c.g0:c.g1)+=count;c.reused+=a.reused;
    }else if(mode==Cpu || mode==Auto){
        cpu(a,s->reference);
        if(!s->fresh()){++stale;s->retire();return false;}
        publish(*s,r,s->reference);c.host+=count;
        if(mode==Auto && !attempt)f.local(ns(start));
    }else{s->retire();return false;}
    c.use_ns+=ns(start);
    s->retire();return true;
}
} // namespace

extern "C" int v3_dual_boundary(unsigned cut,Registers* frame,unsigned after) noexcept{
    if(unsigned(mode)>=needs::weight_check)return cut==8 && needs::weight_boundary(*frame,after);
    if(unsigned(mode)>=phase::Check && cut)return phase::boundary(cut,*frame,after);
    if(unsigned(mode)>=needs::Check)return !cut && !after && needs::boundary(*frame);
    if(unsigned(mode)>=resident::Verify)return resident::boundary(cut,*frame,after);
    if(unsigned(mode)>=census::Check)return census::boundary(cut,*frame,after);
    if(inside)return 0;
    if(after){
        auto s=pending;
        if(s && s->cut==cut && s->sp==frame->sp){
            pending=nullptr;
            if(s->fresh())compare_native(*s);else ++stale;
            s->retire();
        }
        return 0;
    }
    U gen=session_reset::generation();
    if(!live(gen) || pending || !scope_matches(cut,*frame,gen))return 0;
    inside=true;
    bool ok=run(cut,*frame,gen);
    inside=false;
    return ok;
}

bool prepare(P base,unsigned option,unsigned selected,unsigned device,bool force_copy) noexcept{
    if(option>=needs::Check){
        mode=Mode(option);
        return needs::prepare(base,option,selected,device,force_copy);
    }
    if(option>=resident::Verify){
        mode=Mode(option);
        return resident::prepare(base,option,selected,device,force_copy);
    }
    if(option>=census::Check){
        mode=Mode(option);
        return census::prepare(base,option,selected,device,force_copy);
    }
    if(option<Trace || option>Short || !selected || selected&~5u)return false;
    LARGE_INTEGER hz{};
    if(!QueryPerformanceFrequency(&hz) || hz.QuadPart<=0)return false;
    frequency=U(hz.QuadPart);image=base;mode=Mode(option);mask=selected;ordinal=device;copy=force_copy;
    for(auto& site:sites)if(std::memcmp(base+site.rva,site.bytes,24))return false;
    for(unsigned i=0;i<entrances.size();i++){
        if(!(mask&(i<2?1:4)))continue;
        v3_dual_resume[i]=base+sites[i*2+1].rva;
        if(MH_CreateHook(base+sites[i*2].rva,reinterpret_cast<void*>(entrances[i]),&v3_dual_original[i])!=MH_OK)
            return false;
        if(audit() && MH_CreateHook(base+sites[i*2+1].rva,reinterpret_cast<void*>(exits[i]),&v3_dual_finish[i])!=MH_OK)
            return false;
    }
    auto install=[&](unsigned i,auto hook,auto& original){
        return MH_CreateHook(base+sites[i].rva,reinterpret_cast<void*>(hook),
                             reinterpret_cast<void**>(&original))==MH_OK;
    };
    return (!(mask&1) || install(28,needs_scope,state_need)) &&
        (!(mask&4) || (install(29,stats_scope,state_stats) && install(30,country_scope,country_stats)));
}
void start() noexcept{
    if(unsigned(mode)>=needs::Check){needs::start();return;}
    if(unsigned(mode)>=resident::Verify){resident::start();return;}
    if(unsigned(mode)>=census::Check){census::start();return;}
    if(mode>=Check){
        wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!wake){fault=-4;return;}
        for(auto& s:pool){
            s.done=CreateEventW(nullptr,FALSE,FALSE,nullptr);
            if(!s.done){fault=-5;return;}
        }
        auto h=CreateThread(nullptr,0,serve,nullptr,0,nullptr);
        if(!h){fault=-6;return;}
        CloseHandle(h);
    }
    active=true;
}
void report(void* file) noexcept{
    if(unsigned(mode)>=needs::Check){needs::report(file);return;}
    if(unsigned(mode)>=resident::Verify){resident::report(file);return;}
    if(unsigned(mode)>=census::Check){census::report(file);return;}
    char line[8192];
    int n=std::snprintf(line,sizeof(line),
        "ms=%llu pid=%lu mode=%u mask=%u ordinal=%u uses_mapping=%u active=%u fail=%d driver=%d "
        "luid=%llu stale=%llu waves=%llu grouped=%llu large=%llu input=%llu output=%llu",
        GetTickCount64(),GetCurrentProcessId(),unsigned(mode),mask,ordinal,unsigned(mapped.load()),
        unsigned(active.load()),fault.load(),driver_error.load(),luid.load(),stale.load(),
        waves.load(),grouped.load(),large.load(),sent.load(),received.load());
    const char* names[]={"t21","t22","t121","t122"};
    for(unsigned i=0;i<Tasks && n>0 && unsigned(n)<sizeof(line);i++){
        auto& c=ledger[i];
        n+=std::snprintf(line+n,sizeof(line)-n,
            " %s=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu",
            names[i],c.calls.load(),c.unknown.load(),c.total.load(),c.eligible.load(),c.checked.load(),
            c.submitted.load(),c.g0.load(),c.g1.load(),c.host.load(),c.late.load(),c.reused.load(),
            c.verified.load(),c.mismatch.load(),c.pack_ns.load(),c.wait_ns.load(),c.use_ns.load(),
            c.native_ns.load(),c.probe.load(),c.busy.load());
        if(n>0 && unsigned(n)<sizeof(line))
            n+=std::snprintf(line+n,sizeof(line)-n," w%u=%llu",i,c.peak_ns.load());
        for(auto& x:c.wait_hist)if(n>0 && unsigned(n)<sizeof(line))
            n+=std::snprintf(line+n,sizeof(line)-n,",%llu",x.load());
    }
    for(unsigned i=0;i<std::size(pieces) && n>0 && unsigned(n)<sizeof(line);i++)
        n+=std::snprintf(line+n,sizeof(line)-n,"%s%llu",i?",":" cuts=",pieces[i].load());
    if(n<=0 || unsigned(n)>=sizeof(line)-1)return;
    line[n++]='\n';
    DWORD done{};
    if(!WriteFile(file,line,n,&done,nullptr) || done!=unsigned(n))fault=-7;
}
} // namespace v3::dual
