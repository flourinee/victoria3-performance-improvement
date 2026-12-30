#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "phase_runtime.hpp"
#include "phase_sites.hpp"
#include "phase_reservation.hpp"
#include "resident_dirty.hpp"
#include "dual_sites.hpp"
#include "../cuda/phase_driver.hpp"
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <memory>

extern "C" {
void dual_16();void dual_end_16();void dual_17();void dual_end_17();
extern void* v3_dual_original[18];
extern void* v3_dual_finish[18];
extern void* v3_dual_resume[18];
}

namespace v3::phase {
namespace {
using P=unsigned char*;
using A=std::atomic<U>;
using dual::Registers;
using Execute=void(WINAPI*)(P,P);
using Range=U(WINAPI*)(P,P,P,P);
using Single=U(WINAPI*)(P);
using Estimate=void*(WINAPI*)(void*,P,void*);
using Resolve=P(WINAPI*)(const unsigned*);
Execute execute{};
Range market_range{};
Single state_stats{},country_stats{};
Estimate estimate{};
P image{};
unsigned ordinal{};
Mode mode{};
U frequency{};
A luid{};
std::atomic<int> fault{};
std::atomic<bool> online{};
bool audit(){return mode==Check;}
template<class T> T get(P p,size_t off=0){return market_delta_fast::load_pod<T>(p+off);}
template<class T> void put(P p,T v){market_delta_fast::store_pod<T>(p,v);}
U now(){LARGE_INTEGER v;QueryPerformanceCounter(&v);return v.QuadPart;}
U ns(U t){return (now()-t)*1000000000/frequency;}
bool single(){return !__atomic_load_n(image+0x5c9d578,__ATOMIC_ACQUIRE);}
bool live(U gen){return online && !fault && single() && session_reset::generation()==gen;}
void peak(A& x,U n){
    auto old=x.load();while(n>old && !x.compare_exchange_weak(old,n)){}
}
struct Metrics {
    A w_repeat_terms{},w_repeat_edges{},w_untracked{};
    A w_groups{},w_levels{},w_source_terms{},w_alternatives{},w_group_ns{},w_level_ns{},w_table_hits{},w_table_misses{},w_copied{},w_direct{},w_fallback{};
    A row_pairs{},reordered{},resized{},reweighted{},rebuilt_terms{};
    A captured{},captured_rows{},captured_terms{},captured_items{},kept_terms{},added_terms{},removed_terms{},changed_rows{},same_rows{},oversized{},oversized_rows{},validated{},uncaptured{},collect_ns{},reference_ns{},original_ns{},lead_ns{},complete_writes{},intent_writes{},marked{},scanned{},missed_writes{},refresh_candidates{},ww21{},ww22{},ww121{},ww122{};
    A launch{},run_ns{},jobs{},repeat{},timeouts{},mismatch{},stale{},early{},missing_join{},
      state_join{},market_join{},stats_join{},country_join{},state_count{},state_rows{},
      terms{},market_count{},links{},pop{},pop_miss{},refresh{},stats{},country{},country_miss{},
      ai{},ai_miss{},weighted{},tables{},already{},max_batch{},wait_ns{},publish_ns{},rejected{},
      state_applied{},market_applied{},stats_applied{},country_applied{},ai_applied{},peak_seq{};
} c;
// Buffers live for the entire experimental game process. A driver fault
// disarms all future posts; outstanding jobs never write to game objects.
In* in{};
Out* out{};
std::unique_ptr<Bank> mirror;
std::unique_ptr<Out> shadow;
std::unique_ptr<In> local_in;
std::atomic<unsigned> tail{};
PagePool pool;
A row_capacity{rows},item_capacity{items},allocation_misses{};
DWORD WINAPI serve(void*){
    Driver driver;
    if(!driver.init(ordinal)){fault=driver.gpu.d.error?driver.gpu.d.error:-1;return 1;}
    in=driver.src;out=driver.dst;luid=driver.gpu.luid;online=true;
    U retry_after{};
    while(!fault){
        auto t=now();
        if((pool.nrows<pool.requested_rows || pool.nitems<pool.requested_items) && t>=retry_after){
            if(!driver.grow(pool,*shadow)){
                ++allocation_misses;retry_after=t+frequency;
            }
            peak(row_capacity,pool.nrows.load());peak(item_capacity,pool.nitems.load());
        }
        if(!driver.run()){fault=driver.gpu.d.error?driver.gpu.d.error:-2;break;}
        c.run_ns+=ns(t);++c.launch;
    }
    // Hold the pinned buffers even on a driver failure. An already admitted
    // owner can still finish a skipped numeric loop from its host snapshot.
    online=false;
    Sleep(INFINITE);
    return 0;
}
unsigned post(Kind kind,unsigned key){
    Job job{kind,key};
    if(mode==Host || audit())cpu(*in,*mirror,*shadow,job);
    if(mode==Host)return 0;
    if(fault)return none;
    auto n=tail.load();
    do {
        if(n>=none-1){fault=-3;return none;}
    }while(!tail.compare_exchange_weak(n,n+1));
    // Validate only after winning the reservation. A losing producer can
    // be descheduled long enough for the new owner to change the same ack.
    // Never overwrite a still outstanding ticket from the previous lap.
    if(n>=ring && !ready(*out,n+1-ring)){fault=-4;return none;}
    issue(*in,n+1,job);
    ++c.jobs;
    return n+1;
}
bool await(unsigned ticket){
    if(mode==Host)return true;
    if(!ticket || ticket==none)return false;
    auto t=now();
    if(ready(*out,ticket))++c.already;
    else {
        while(!ready(*out,ticket)){
            if(fault || ns(t)>20000000){++c.timeouts;fault=-5;return false;}
            SwitchToThread();
        }
        c.wait_ns+=ns(t);
    }
    unsigned serial=out->done[index_of(ticket)].serial;
    if(serial>1)++c.repeat;
    peak(c.peak_seq,serial);
    return true;
}
struct State {
    std::atomic<unsigned> round{};
    P object{},dest{};
    unsigned id{},cols{},ticket{},market_key{},blend{},stat_round{},stat_ticket{};
    bool published{},stat_valid{};
};
struct MarketPlan {
    P object{},dest{};
    unsigned cols{},ticket{},round{};
    bool published{};
};
struct CountryPlan {
    P object{};
    unsigned round{},ticket{};
    std::atomic<bool> confirmed{};
};
constexpr unsigned handle_space=1u<<24;
struct Person {unsigned id,row,round,dirty,revision;};
struct PopulationIndex {
    static constexpr unsigned count=1024;
    std::unique_ptr<Person[]> pages[handle_space/count];
    void set(unsigned id,unsigned row,unsigned round){
        auto slot=id&0xffffff;
        auto& page=pages[slot/count];
        if(!page)page.reset(new(std::nothrow) Person[count]{});
        if(page)page[slot%count]={id,row,round,0,0};
        else ++allocation_misses;
    }
    Person* find(unsigned slot){
        auto& page=pages[slot/count];
        return page?page.get()+slot%count:nullptr;
    }
};
struct Group {
    State state[states];
    MarketPlan market[markets];
    CountryPlan country[countries];
    PopulationIndex pop;
    unsigned ids[members]{},owned[members]{},dirty_jobs[states]{};
    unsigned row_limit{},item_limit{};
    Reservation arena;
    std::atomic<unsigned> used_members{},running{};
    unsigned epoch{},demand{},economy{},statistics{},nation{},population_count{},changed{},prepared{};
    U opened{};
    U generation{};
    std::atomic<unsigned> stage{};
    P task{},world{};
} group;
thread_local P controller{};
thread_local unsigned market_index{},market_end{};
thread_local P focus{},country_owner{};
thread_local bool updating{};
struct Probe {U sp{},expected{};P dest{};Figures values{};};
thread_local Probe people_probe{},ai_probe{},country_probe{};
constexpr unsigned slot(unsigned id){return id%states;}
constexpr unsigned country_slot(unsigned id){return id%countries;}
bool equal(P p,const I* values,unsigned n){return p && !std::memcmp(p,values,n*sizeof(I));}
bool zeros(P p,unsigned n){
    if(!p)return false;
    for(unsigned k=0;k<n;++k)if(get<I>(p,k*8))return false;
    return true;
}
bool same(const State& s){
    return s.object && get<unsigned>(s.object,8)==s.id && get<P>(s.object,0xaf8)==s.dest &&
           get<unsigned>(s.object,0xb04)==s.cols;
}
bool publish(P dest,const I* result,const I* check,unsigned n){
    if(session_reset::generation()!=group.generation || !dest){++c.stale;fault=-6;return false;}
    if(audit()){
        if(!equal(dest,result,n) || std::memcmp(result,check,n*sizeof(I))){
            ++c.mismatch;fault=-7;return false;
        }
    }else{
        if(!zeros(dest,n)){++c.stale;fault=-8;return false;}
        std::memcpy(dest,result,n*sizeof(I));
    }
    return true;
}
void finish_demand(){
    // Publish in the engine's original state list order, independent of
    // worker completion order. Include even a single late CPU recovery.
    auto list=get<P*>(group.world,0x1c78);
    const unsigned count=get<unsigned>(group.world,0x1c84);
    unsigned finished=0;
    for(unsigned j=0;list && j<count && count<=states;++j){
        auto state=list[j];if(!state)continue;
        const unsigned id=get<unsigned>(state,8),k=slot(id);
        auto& s=group.state[k];
        if(s.round!=group.demand || s.object!=state || s.published)continue;
        if(!same(s)){++c.stale;fault=-9;continue;}
        const bool device=await(s.ticket);
        if(!device)cpu(*in,*mirror,*shadow,{Demand,k});
        auto& result=(device?out:shadow.get())->state[k];
        if(!publish(s.dest,result.x,shadow->state[k].x,s.cols))continue;
        s.published=true; ++finished;
        if(!audit())++c.state_applied;
        const auto& job=in->state[k];
        for(unsigned i=job.row;i<job.row+job.count;++i){
            group.pop.set(pool.handles[i],i,group.demand);
        }
    }
    if(finished!=group.running){++c.stale;fault=-10;}
    peak(c.max_batch,finished);
    group.population_count=group.arena.used();
    if(group.population_count>group.row_limit)group.population_count=0;
    ++c.state_join;
}
bool market(Registers& r){
    auto m=P(r.r15),db=P(r.rbx);
    if(group.stage==21){++c.early;fault=-11;return false;}
    if(group.stage!=22 || !live(group.generation) || market_index>=market_end ||
       get<P>(P(r.sp),0x68)!=image+0x10847cc)return false;
    const unsigned i=market_index++;
    if(i>=markets || !m || !db || get<int>(db,0xf08) || !group.demand)return false;
    auto defs=get<P*>(db,0x80);
    const auto n=get<unsigned>(db,0x8c),count=get<unsigned>(m,0x7bc);
    auto ids=get<unsigned*>(m,0x7b0);
    auto dest=get<P>(m,0x850);
    if(!n || n>cols || n!=get<unsigned>(m,0x85c) || !defs || !zeros(dest,n) ||
       count>members || (count && !ids))return false;
    for(unsigned k=0;k<n;++k)if(!defs[k] || get<unsigned>(defs[k],16)!=k)return false;
    auto first=group.used_members.fetch_add(count);
    if(first>members-count)return false;
    for(unsigned j=0;j<count;++j){
        unsigned id=ids[j],idx=slot(id);
        auto& s=group.state[idx];
        if(s.round!=group.demand || !s.published || s.id!=id || s.object!=reinterpret_cast<Resolve>(image+0x735760)(ids+j) ||
           !same(s) || !equal(s.dest,out->state[idx].x,s.cols))return false;
        I access=market_delta_fast::fixed_mul_100k(get<I>(s.object,0x58),get<I>(s.object,0x60));
        group.ids[first+j]=id;
        in->member[first+j]={idx,0,access};
    }
    in->market[i]={first,count};
    group.market[i]={m,dest,n,post(Market,i),group.economy,false};
    c.links+=count;c.weighted+=U(count)*n;++c.market_count;++group.running;
    r.rax=U(dest);
    return !audit();
}
void finish_market(){
    const auto list=get<P*>(group.world,0x448);
    const unsigned count=get<unsigned>(group.world,0x454);
    unsigned finished=0;
    for(unsigned i=0;list && i<count && count<=markets;++i){
        auto& m=group.market[i];
        if(m.round!=group.economy)continue;
        if(list[i]!=m.object || get<P>(m.object,0x850)!=m.dest || get<unsigned>(m.object,0x85c)!=m.cols){
            ++c.stale;fault=-12;continue;
        }
        const auto span=in->market[i];
        const bool ok=await(m.ticket);
        if(!ok){
            for(unsigned j=span.first;j<span.first+span.count;++j){
                auto k=in->member[j].slot;
                mirror->state[k]=out->state[k];
            }
            cpu(*in,*mirror,*shadow,{Market,i});
        }
        auto& result=(ok?out:shadow.get())->market[i];
        if(!publish(m.dest,result.x,shadow->market[i].x,m.cols))continue;
        m.published=true;++finished;
        if(!audit())++c.market_applied;
        for(unsigned j=span.first;j<span.first+span.count;++j){
            auto& s=group.state[in->member[j].slot];
            s.market_key=i;s.blend=j;
            if(audit() && std::memcmp(out->blend[j].x,shadow->blend[j].x,m.cols*sizeof(I))){
                ++c.mismatch;fault=-13;
            }
        }
    }
    if(finished!=group.running){++c.stale;fault=-14;}
    ++c.market_join;
}
U WINAPI market_scope(P a,P ctx,P range,P extra){
    if(group.stage!=22 || !a || !range || market_end)return market_range(a,ctx,range,extra);
    market_index=get<unsigned>(range);market_end=get<unsigned>(range,4);
    struct Reset{~Reset(){market_index=market_end=0;}} reset;
    return market_range(a,ctx,range,extra);
}
void* WINAPI estimate_scope(void* dest,P args,void* detail){
    if(focus || !args || detail || !live(group.generation) || !group.economy ||
       __builtin_return_address(0)!=image+0x164de5b)return estimate(dest,args,detail);
    struct Reset{~Reset(){focus=nullptr;}} reset;
    focus=get<P>(args);
    return estimate(dest,args,detail);
}
bool blend(Registers& r){
    if(!focus || !live(group.generation) || P(r.r13)!=focus || !r.rbx ||
       get<P>(P(r.sp),0xb8)!=image+0xc877e6)return false;
    auto id=get<unsigned>(focus,8),idx=slot(id),k=get<unsigned>(P(r.rbx),16);
    const auto& s=group.state[idx];
    if(k>=cols || !s.published || s.id!=id || s.object!=focus || s.round!=group.demand ||
       s.market_key>=markets || s.blend>=members){++c.ai_miss;return false;}
    const auto& m=group.market[s.market_key];
    if(!m.published || m.round!=group.economy || m.object!=P(r.rbp) || k>=m.cols ||
       group.ids[s.blend]!=id || I(r.rcx)!=in->member[s.blend].weight || r.r8!=100000-r.rcx ||
       I(r.r9)!=(I(r.r8)>0?out->state[idx].x[k]:0) || I(r.r11)!=(I(r.rcx)>0?out->market[s.market_key].x[k]:0)){
        ++c.ai_miss;return false;
    }
    ++c.ai;
    U answer=U(out->blend[s.blend].x[k]);
    if(audit()){ai_probe.sp=r.sp;ai_probe.expected=answer;return false;}
    r.rcx=answer;r.r9=get<U>(P(r.sp),0x50);
    r.rbp=0x29f16b11c6d1e109ULL;r.rbx=0xB504F333;r.rdi=0x16A09E666ULL;
    ++c.ai_applied;
    return true;
}

// The writer hooks never retain a game pointer. The accessor alone is
// only a hint. Any missed edit remains guarded by the exact native pair.
resident::WriteSet<handle_space> writes;
using Writable=P(WINAPI*)(P);
using AddPair=U(WINAPI*)(P,P,I);
using ReplacePair=U(WINAPI*)(P,I);
Writable writable{};
AddPair add_pair{};
ReplacePair replace_pair{};
Single adjust_pair{};
P WINAPI on_writable(P p){
    if(p && online && single()){
        writes.mark(get<unsigned>(p,8)&0xffffff);
        ++c.intent_writes;
    }
    return writable(p);
}
template<auto* Original,class... Args>
U after_write(P p,Args... args){
    auto gen=session_reset::generation();
    const auto index=p && live(gen)?get<unsigned>(p,8)&0xffffff:none;
    const U result=(*Original)(p,args...);
    if(index!=none && live(gen)){writes.mark(index);++c.complete_writes;}
    return result;
}
U WINAPI on_add(P p,P pair,I amount){return after_write<&add_pair>(p,pair,amount);}
U WINAPI on_replace(P p,I amount){return after_write<&replace_pair>(p,amount);}
U WINAPI on_adjust(P p){return after_write<&adjust_pair>(p);}
constexpr session_reset::Signature writers[]={
    {0xe7da80,"\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x49\x8b\xd8\x48\x8b\xfa\x48\x8b\xf1"},
    {0xe7a3d0,"\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x57\x48\x83\xec\x30\x48\x8b\xea\x48\x8b\xd9"},
    {0xe7a130,"\x48\x89\x5c\x24\x08\x56\x57\x41\x56\x48\x83\xec\x30\x48\x8b\xd9\xe8\x5b\x4e\x02\x00\x48\x8b\xf8"},
    {0xe9efa0,"\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x8b\x59\x08\x48\x8b\x3d\xec\xdf\xe0\x04\x81\xe3\xff\xff"}
};
// A population may move, die, or change size between 21 and 121. Reuse
// totals only for the exact ID and pair; a slot number alone is insufficient.
void refresh_people(){
    group.changed=0;
    if(!group.demand || !group.population_count)return;
    const auto db=get<P>(image,0x5cacfa0);
    if(!db)return;
    auto active=get<unsigned*>(db);
    auto pages=get<P*>(db,0x80);
    if(!active || !pages)return;
    unsigned dirty=0;
    auto visit=[&](unsigned p,bool checking){
        auto* slot=group.pop.find(p);if(!slot)return;
        auto& person=*slot;
        const unsigned i=person.row;
        if(person.round!=group.demand || i>=group.population_count ||
           p>=get<U>(db,0x18) || !(active[p/32]&(1u<<(p%32))) || !pages[p>>10])return;
        if(checking)++c.scanned;else ++c.refresh_candidates;
        auto ptr=pages[p>>10]+16*(p&1023);
        auto a=get<I>(ptr),b=get<I>(ptr,8);
        auto& row=in->row[i];
        if(row.a==a && row.b==b)return;
        if(checking){++c.missed_writes;writes.mark(p);return;}
        if(dirty>=states*256){writes.mark(p);return;}
        row.a=a;row.b=b;
        in->delta[dirty]={a,b,i,0};
        person.dirty=1+dirty/256;
        person.revision=group.statistics;
        ++dirty;
    };
    c.marked+=writes.drain([&](unsigned p){visit(p,false);});
    if(audit())for(unsigned i=0;i<group.population_count;++i){
        unsigned p=pool.handles[i]&0xffffff;
        auto* person=group.pop.find(p);
        if(person && person->row==i)visit(p,true);
    }
    c.refresh+=dirty;
    for(unsigned i=0;i<dirty;i+=256){
        auto k=group.changed++;
        in->changed[k]={i,(dirty-i)<256?(dirty-i):256};
        group.dirty_jobs[k]=post(Refresh,k);
    }
}
bool population(Registers& r){
    if(!updating || group.stage!=121 || !live(group.generation) || !r.rax || !r.r12 ||
       get<P>(P(r.sp),0xa8)!=image+0xdcde1f)return false;
    const unsigned id=get<unsigned>(P(r.r12),8),p=id&0xffffff;
    const auto* person=group.pop.find(p);
    if(!person || !group.demand || person->round!=group.demand ||
       person->id!=id){++c.pop_miss;return false;}
    const unsigned i=person->row;
    const auto& row=in->row[i];
    if(get<I>(P(r.rax))!=row.a || get<I>(P(r.rax),8)!=row.b){
        writes.mark(p);++c.pop_miss;return false;
    }
    unsigned d=person->revision==group.statistics?person->dirty:0;
    if(d && mode!=Host && !ready(*out,group.dirty_jobs[d-1])){++c.pop_miss;return false;}
    ++c.pop;
    const auto value=U(out->total[i]);
    if(audit()){people_probe.sp=r.sp;people_probe.expected=value;return false;}
    r.r13=value;r.rdi=U(I(get<int>(P(r.rcx),16)));r.rcx=r.r12;
    ++c.stats_applied;
    return true;
}
U WINAPI finish_state(P st){
    if(group.stage!=121 || !st || updating || !live(group.generation) ||
       __builtin_return_address(0)!=image+0xe39f7c)return state_stats(st);
    struct Clear{~Clear(){updating=false;}} clear;
    updating=true;
    auto value=state_stats(st);
    auto id=get<unsigned>(st,8),idx=slot(id);
    auto& s=group.state[idx];
    if(s.published && s.id==id && s.object==st && s.round==group.demand){
        for(unsigned k=0;k<scalars;++k)
            in->stats[idx].x[k]=get<I>(st+0x1238,dual::scalar_offsets[k]);
        s.stat_round=group.statistics;s.stat_valid=false;
        s.stat_ticket=post(Census,idx);
        ++c.stats;
    }
    return value;
}

// The original per-state merge has observable work following the scalar
// loop. Keep it in place and offer ordered prefixes, not a late total.
void prepare_countries(){
    if(!group.statistics)return;
    auto list=get<P*>(group.world,0x68);
    const auto n=get<unsigned>(group.world,0x74);
    if(!list || n>countries)return;
    unsigned first=0;
    for(unsigned i=0;i<n;++i){
        auto obj=list[i];if(!obj)continue;
        unsigned idx=country_slot(get<unsigned>(obj,0x18));
        auto& plan=group.country[idx];
        const unsigned count=get<unsigned>(obj,0xd9c);
        const auto ids=get<unsigned*>(obj,0xd90);
        if(plan.round==group.nation || !count || count>members-first || !ids)continue;
        bool valid=true;
        for(unsigned j=0;j<count;++j){
            unsigned id=ids[j],k=slot(id);
            auto& s=group.state[k];
            if(!s.stat_valid || s.stat_round!=group.statistics || s.id!=id){valid=false;break;}
            group.owned[first+j]=id;in->province[first+j]=k;
        }
        if(!valid)continue;
        plan.object=obj;plan.round=group.nation;plan.confirmed=false;
        in->country[idx]={first,count};
        plan.ticket=post(Country,idx);
        first+=count;
    }
}
U WINAPI on_country(P obj){
    if(group.stage!=122 || !obj || country_owner || !live(group.generation) ||
       __builtin_return_address(0)!=image+0x9fd53c)return country_stats(obj);
    struct Clear{~Clear(){country_owner=nullptr;}} clear;
    country_owner=obj;
    return country_stats(obj);
}
bool prefix(Registers& r){
    if(!country_owner || group.stage!=122 || !live(group.generation) ||
       get<P>(P(r.sp),0x68)!=image+0x919823 || P(r.rcx)!=country_owner+0xdf0 || !r.rdx)return false;
    const unsigned idx=country_slot(get<unsigned>(country_owner,0x18));
    auto& plan=group.country[idx];
    if(plan.round!=group.nation || plan.object!=country_owner){++c.country_miss;return false;}
    auto list=get<U>(country_owner,0xd90);
    const auto span=in->country[idx];
    if(r.rbx<list || (r.rbx-list)%4 || (r.rbx-list)/4>=span.count ||
       get<unsigned>(country_owner,0xd9c)!=span.count){++c.country_miss;return false;}
    const auto j=unsigned((r.rbx-list)/4),pos=span.first+j;
    const unsigned k=in->province[pos];
    const auto& st=group.state[k];
    if(group.owned[pos]!=get<unsigned>(P(r.rbx)) || st.object+0x1238!=P(r.rdx) ||
       st.stat_round!=group.statistics){++c.country_miss;return false;}
    if(!plan.confirmed){
        if(!await(plan.ticket)){++c.country_miss;return false;}
        plan.confirmed=true;
    }
    for(unsigned q=0;q<scalars;++q){
        const auto offset=dual::scalar_offsets[q];
        const auto prior=j?out->prefix[pos-1].x[q]:0;
        if(get<I>(P(r.rcx),offset)!=prior || get<I>(P(r.rdx),offset)!=in->stats[k].x[q]){
            ++c.country_miss;return false;
        }
    }
    ++c.country;
    if(audit()){
        country_probe.sp=r.sp;country_probe.dest=P(r.rcx);country_probe.values=out->prefix[pos];
        return false;
    }
    for(unsigned q=0;q<scalars;++q)put(P(r.rcx)+dual::scalar_offsets[q],out->prefix[pos].x[q]);
    ++c.country_applied;
    return true;
}

unsigned identify(P task){
    auto vt=get<P>(task);
    if(vt==image+0x470b740)return 21;
    if(vt==image+0x47247f0)return 22;
    if(vt==image+0x470a6c8)return 121;
    if(vt==image+0x46e01f8)return 122;
    return 0;
}
void open(P task,unsigned stage){
    auto app=get<P>(image,0x5c70d70);
    auto logic=app?get<P>(app,0x608):nullptr;
    auto world=logic?get<P>(logic,0x120):nullptr;
    if(!world || !get<P*>(world,0x1c78) || get<unsigned>(world,0x1c84)>states)return;
    auto gen=session_reset::generation();
    if(group.generation!=gen || group.world!=world){
        group.demand=group.economy=group.statistics=group.nation=group.population_count=0;
        group.generation=gen;group.world=world;
    }
    if(!++group.epoch){fault=-16;return;}
    const auto e=group.epoch;
    group.running=0;
    group.opened=now();
    if(stage==21){
        // Each round takes a single capacity snapshot. Newly provisioned
        // pages are only available to the following producer round.
        if(mode==Host && !pool.grow_host(*in,*out))++allocation_misses;
        group.row_limit=pool.nrows.load(std::memory_order_acquire);
        group.item_limit=pool.nitems.load(std::memory_order_acquire);
        peak(row_capacity,group.row_limit);peak(item_capacity,group.item_limit);
        pool.reset();group.arena.reset();
        group.demand=e;group.economy=0;group.statistics=0;
    }else if(stage==22){
        group.used_members=0;group.economy=e;
    }else if(stage==121){
        group.statistics=e;refresh_people();
    }else{
        group.nation=e;prepare_countries();
    }
    controller=task;group.task=task;group.stage=stage;
}
void join(){
    auto stage=group.stage.load();
    if(!stage)return;
    auto begin=now();
    if(stage==21)finish_demand();
    else if(stage==22)finish_market();
    else if(stage==121){
        for(unsigned i=0;i<group.changed;++i)await(group.dirty_jobs[i]);
        for(auto& s:group.state)if(s.stat_round==group.statistics)
            s.stat_valid=await(s.stat_ticket);
        ++c.stats_join;
    }else{
        for(auto& m:group.country)if(m.round==group.nation && !m.confirmed)await(m.ticket);
        ++c.country_join;
    }
    c.publish_ns+=ns(begin);
    (stage==21?c.ww21:stage==22?c.ww22:stage==121?c.ww121:c.ww122)+=ns(group.opened);
    group.stage=0;controller=nullptr;
}
void WINAPI run_task(P logic,P task){
    if(!task || !online || fault || !single())return execute(logic,task);
    const auto stage=identify(task);
    if(!stage)return execute(logic,task);
    if(controller || group.stage){++c.early;fault=-17;return execute(logic,task);}
    if(__builtin_return_address(0)!=image+0x1486d6d){
        // Named rebuilds neither consume nor validate cached results.
        group.demand=group.economy=group.statistics=group.nation=0;
        return execute(logic,task);
    }
    open(task,stage);
    execute(logic,task);
    if(controller==task){++c.missing_join;join();fault=-18;}
}
} // namespace

bool active() noexcept{return group.stage==21 && live(group.generation);}
void observed(unsigned n,unsigned m,U terms,const needs::delta::Counts& d,U elapsed,bool fits) noexcept{
    ++c.captured;c.captured_rows+=n;c.captured_items+=m;c.captured_terms+=terms;
    c.row_pairs+=d.paired;c.reordered+=d.moved;c.resized+=d.resized;
    c.reweighted+=d.reweighted;c.rebuilt_terms+=d.rebuilt;
    c.kept_terms+=d.kept;c.added_terms+=d.inserted;c.removed_terms+=d.removed;
    c.changed_rows+=d.changed;c.same_rows+=d.unchanged;c.reference_ns+=elapsed;
    if(!fits){++c.oversized;c.oversized_rows+=n;}
}
void verified(bool present,bool ok,U elapsed) noexcept{
    c.original_ns+=elapsed;
    if(!present)++c.uncaptured;
    else if(ok)++c.validated;
    else {++c.mismatch;fault=-36;}
}
void weights(const needs::Production& w) noexcept{
    c.w_repeat_terms+=w.repeat_terms;c.w_repeat_edges+=w.repeat_edges;c.w_untracked+=w.untracked;
    c.w_groups+=w.groups;
    c.w_levels+=w.levels;
    c.w_source_terms+=w.source_terms;
    c.w_alternatives+=w.alternatives;
    c.w_group_ns+=w.group_ns;
    c.w_level_ns+=w.level_ns;
    c.w_table_hits+=w.table_hits;
    c.w_table_misses+=w.table_misses;
    c.w_copied+=w.copied;
    c.w_direct+=w.direct;
    c.w_fallback+=w.fallback;
}
void began(U t) noexcept{c.lead_ns+=t;}
void collected(U t) noexcept{c.collect_ns+=t;}
void allocation_failed() noexcept{fault=-37;}
bool submit(P st,P dest,unsigned id,const needs::delta::Frame& data) noexcept{
    if(!active() || data.cols>cols || !data.rows || !data.terms)return false;
    pool.request(data.rows,data.items);
    unsigned k=slot(id);
    auto& s=group.state[k];
    auto old=s.round.load();
    if(old==group.demand || !s.round.compare_exchange_strong(old,group.demand)){
        ++c.rejected;return false;
    }
    s.published=false;s.stat_valid=false;s.market_key=none;
    unsigned first{},term{};
    if(!group.arena.take(data.rows,data.items,group.row_limit,group.item_limit,first,term)){
        s.object=nullptr;++c.rejected;return false;
    }
    s.object=st;s.dest=dest;s.id=id;s.cols=data.cols;
    in->row.copy(first,data.row.data(),data.rows);
    in->item.copy(term,data.item.data(),data.items);
    pool.handles.copy(first,data.ids.data(),data.rows);
    in->state[k]={data.rules,first,data.rows,term,data.cols};
    s.ticket=post(Demand,k);
    ++group.running;++c.state_count;c.state_rows+=data.rows;c.terms+=data.terms;
    return true;
}

bool action(unsigned key,const void* source,void* result) noexcept{
    if(!online || mode==Host || fault || key>=actions || !single())return false;
    const auto gen=session_reset::generation();
    std::memcpy(&in->period[key],source,sizeof(Periods));
    if(!await(post(Action,key)) || !live(gen))return false;
    const auto n=sizeof(out->table[key]);
    if(audit() && std::memcmp(out->table[key],shadow->table[key],n)){
        ++c.mismatch;fault=-19;return false;
    }
    std::memcpy(result,out->table[key],n);++c.tables;
    return true;
}

int boundary(unsigned cut,Registers& r,unsigned after) noexcept{
    if(cut==4){
        if(controller && controller==P(r.r14) && group.task==controller){
            // 21 first runs an empty range plus the generic forwarder.
            // That callback installs the real state range for iteration two.
            auto range=get<P>(P(r.rbp)-0x28);
            if(group.stage==21 && !range && r.r8 && !group.running)return 0;
            const auto stage=group.stage.load();
            auto expected=stage==21?0x470b2f0:stage==22?0x47266b8:stage==121?0x470d570:0x46ddde0;
            if(!range || get<P>(range)!=image+expected){++c.missing_join;fault=-25;}
            join();
        }
        return 0;
    }
    if(cut==5 || cut==6 || cut==7){
        const auto stage=group.stage.load();
        if(stage==21 || (stage==22 && cut!=6)){++c.early;fault=-20;}
        return 0;
    }
    if(after){
        Probe& q=cut==16?people_probe:cut==17?ai_probe:country_probe;
        if(!q.sp || q.sp!=r.sp)return 0;
        q.sp=0;
        bool ok=true;
        if(cut==2){
            for(unsigned k=0;k<scalars;++k)
                if(get<I>(q.dest,dual::scalar_offsets[k])!=q.values.x[k])ok=false;
        }else ok=(cut==16?r.r13:r.rcx)==q.expected;
        if(!ok){++c.mismatch;fault=-30-int(cut);}
        return 0;
    }
    if(cut==1)return market(r);
    if(cut==16)return population(r);
    if(cut==17)return blend(r);
    return cut==2 && prefix(r);
}

bool prepare(P base,unsigned option,unsigned device) noexcept{
    LARGE_INTEGER hz{};
    if(!QueryPerformanceFrequency(&hz) || hz.QuadPart<=0)return false;
    for(auto& s:sites)if(std::memcmp(base+s.rva,s.bytes,24))return false;
    image=base;mode=Mode(option);ordinal=device;frequency=hz.QuadPart;
    auto hook=[&](unsigned off,auto fn,auto& orig){
        return MH_CreateHook(image+off,reinterpret_cast<void*>(fn),reinterpret_cast<void**>(&orig))==MH_OK;
    };
    auto pair=[&](unsigned id,unsigned first,unsigned last,auto begin,auto end){
        v3_dual_resume[id]=image+last;
        return hook(first,begin,v3_dual_original[id]) &&
               (!audit() || hook(last,end,v3_dual_finish[id]));
    };
    for(auto& site:writers)if(std::memcmp(base+site.rva,site.bytes,24))return false;
    if(!hook(0xe9efa0,on_writable,writable) || !hook(0xe7da80,on_add,add_pair) ||
       !hook(0xe7a3d0,on_replace,replace_pair) || !hook(0xe7a130,on_adjust,adjust_pair))return false;
    // The empty-range edge at 0x148039c lands at 0x1480471, four bytes
    // into the preceding join. Intercept the common test, never its load.
    return hook(0x1480100,run_task,execute) && hook(0x1480471,dual_4,v3_dual_original[4]) &&
        hook(0x1043e49,dual_5,v3_dual_original[5]) && hook(0xdc1989,dual_6,v3_dual_original[6]) &&
        hook(0x1044645,dual_7,v3_dual_original[7]) &&
        hook(0x1084790,market_scope,market_range) && hook(0xdcdd60,finish_state,state_stats) &&
        hook(0x9197c0,on_country,country_stats) && hook(0xc86710,estimate_scope,estimate) &&
        (v3_dual_resume[1]=image+0x1050e93,hook(0x1050e07,dual_1,v3_dual_original[1])) &&
        pair(2,0xe9609a,0xe9616c,dual_2,dual_end_2) &&
        pair(16,0xe958c7,0xe958d5,dual_16,dual_end_16) &&
        pair(17,0x1043eab,0x1043fce,dual_17,dual_end_17);
}
void start() noexcept{
    mirror.reset(new(std::nothrow) Bank{});
    shadow.reset(new(std::nothrow) Out{});
    if(!mirror || !shadow){fault=-21;return;}
    if(mode==Host){
        local_in.reset(new(std::nothrow) In{});
        if(!local_in){fault=-22;return;}
        in=local_in.get();out=shadow.get();online=true;return;
    }
    auto h=CreateThread(nullptr,0,serve,nullptr,0,nullptr);
    if(h)CloseHandle(h);else fault=-23;
}
void report(void* handle) noexcept{
    char line[4096];
    int n=std::snprintf(line,sizeof(line),
        "ms=%llu pid=%lu mode=%u mask=5 ordinal=%u luid=%llu active=%u fail=%d",
        GetTickCount64(),GetCurrentProcessId(),unsigned(mode),ordinal,luid.load(),unsigned(online.load()),fault.load());
#define FIELD(x) do{ if(n>0 && unsigned(n)<sizeof(line))n+=std::snprintf(line+n,sizeof(line)-n," " #x "=%llu",c.x.load()); }while(0)
    FIELD(launch);FIELD(run_ns);FIELD(jobs);FIELD(repeat);FIELD(timeouts);FIELD(mismatch);FIELD(stale);
    FIELD(early);FIELD(missing_join);FIELD(state_join);FIELD(market_join);FIELD(stats_join);FIELD(country_join);
    FIELD(state_count);FIELD(state_rows);FIELD(terms);FIELD(market_count);FIELD(links);FIELD(pop);FIELD(pop_miss);
    FIELD(refresh);FIELD(stats);FIELD(country);FIELD(country_miss);FIELD(ai);FIELD(ai_miss);FIELD(weighted);
    FIELD(tables);FIELD(already);FIELD(max_batch);FIELD(wait_ns);FIELD(publish_ns);FIELD(rejected);
    FIELD(state_applied);FIELD(market_applied);FIELD(stats_applied);FIELD(country_applied);FIELD(ai_applied);FIELD(peak_seq);
    FIELD(w_repeat_terms);FIELD(w_repeat_edges);FIELD(w_untracked);
    FIELD(w_groups);
    FIELD(w_levels);
    FIELD(w_source_terms);
    FIELD(w_alternatives);
    FIELD(w_group_ns);
    FIELD(w_level_ns);
    FIELD(w_table_hits);
    FIELD(w_table_misses);
    FIELD(w_copied);
    FIELD(w_direct);
    FIELD(w_fallback);
    FIELD(row_pairs);FIELD(reordered);FIELD(resized);FIELD(reweighted);FIELD(rebuilt_terms);
    FIELD(captured);
    FIELD(captured_rows);
    FIELD(captured_terms);
    FIELD(captured_items);
    FIELD(kept_terms);
    FIELD(added_terms);
    FIELD(removed_terms);
    FIELD(changed_rows);
    FIELD(same_rows);
    FIELD(oversized);
    FIELD(oversized_rows);
    FIELD(validated);
    FIELD(uncaptured);
    FIELD(collect_ns);
    FIELD(reference_ns);
    FIELD(original_ns);
    FIELD(lead_ns);
    FIELD(complete_writes);
    FIELD(intent_writes);
    FIELD(marked);
    FIELD(scanned);
    FIELD(missed_writes);
    FIELD(refresh_candidates);
    FIELD(ww21);
    FIELD(ww22);
    FIELD(ww121);
    FIELD(ww122);
#undef FIELD
    if(n>0 && unsigned(n)<sizeof(line))
        n+=std::snprintf(line+n,sizeof(line)-n," row_capacity=%llu item_capacity=%llu allocation_misses=%llu",
                         row_capacity.load(),item_capacity.load(),allocation_misses.load());
    if(n<=0 || unsigned(n)>=sizeof(line)-1)return;
    line[n++]='\n';DWORD written{};
    if(!WriteFile(handle,line,n,&written,nullptr) || written!=unsigned(n))fault=-24;
}
} // namespace v3::phase
