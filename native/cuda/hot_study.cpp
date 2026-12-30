#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "hot_study.hpp"
#include "hot_index.hpp"
#include "hot_driver.hpp"
#include "../scheduling/session_reset.hpp"
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <algorithm>
#include <bit>
#include <iterator>

extern "C" {
    void v3_stance_range();
    void *v3_stance_original{},*v3_stance_resume{};
}

namespace v3::hot {
thread_local Range* scope{};
namespace {
using B=unsigned char;
using P=B*;
using A=std::atomic<U>;
using Key=Index::Key;
P image{};
unsigned option{},device_id{};
bool copy_only{};
U freq{};
std::atomic<int> fault{};
std::atomic<bool> active{};
U now(){LARGE_INTEGER v;QueryPerformanceCounter(&v);return U(v.QuadPart);}
U us(U dt){return dt/freq*1000000+(dt%freq)*1000000/freq;}
bool valid_epoch(U gen){
    return active.load(std::memory_order_acquire) && !fault.load() &&
           !__atomic_load_n(image+0x5c9d578,__ATOMIC_ACQUIRE) && session_reset::generation()==gen;
}
template<class T>T load(const B* p,unsigned offset){return market_delta_fast::load_pod<T>(p+offset);}
void high(A& a,U x){
    U old=a.load(std::memory_order_relaxed);
    while(x>old && !a.compare_exchange_weak(old,x,std::memory_order_relaxed)){}
}
struct Span {A end{},without{};};
Span epochs[2048]{};
A ranges{},outside{},overflow{},max_overlap{},inflight{};
struct Counts { A calls{},rows{},eligible{},elapsed{},peak{},hist[5]{}; };
Counts scores[2]{};
A compared{},cpu_used{},gpu_used{},late{},invalid{},split_calls{};
A definitions{},matches{},lookups{},rebuilds{},index_checked{},index_used{},index_skips{};
A merges{},sampled{},items{},passing{},same_source{},same_target{},new_target{},mod_skips{},mod_ticks{},empty_masks{};
A packets{},large{},mixed{},large_mixed{},total_rows{},largest{},dropped{},families{},mapped{},verified[5]{};
A action_count{},action39{},action39_ticks{},action39_peak{};
A node_calls{},node_merges{},node_samples{},node_source_reuse{},node_passing{},node_empty{};
A empty_seen{},empty_used{},empty_checked{};
A pending_rows{},peak_pending{};
bool diagnostic(){return option==HotProfile || option==WideVerify;}

// Numerical copies only. Audit packets already have original results and
// never acquire a right to write to the game, even if more rows arrive.
enum State:unsigned {Free,Filling,Offered,Running,Done,Abandoned};
struct Slot {
    std::atomic<unsigned> state{};
    U generation{};
    Input data;
    Results expected,result;
};
Slot audit[3]{},sync_slot{};
std::atomic_flag packing=ATOMIC_FLAG_INIT;
HANDLE wake{};
Slot* filling{};
void seal(){
    if(!filling || !filling->data.count)return;
    filling->state.store(Offered,std::memory_order_release);
    filling=nullptr;SetEvent(wake);
}
void submit(Family k,unsigned n,unsigned cols,const I* data,const I* expected,U gen,
            const Query* q=nullptr){
    if(option!=WideVerify || !valid_epoch(gen))return;
    if(packing.test_and_set(std::memory_order_acquire)){dropped+=n;return;}
    struct Unlock{~Unlock(){packing.clear(std::memory_order_release);}} unlock;
    if(filling && filling->generation!=gen){
        dropped+=filling->data.rows;filling->state.store(Free);filling=nullptr;
    }
    for(int pass=0;pass<2;pass++){
        if(!filling){
            for(auto& s:audit){
                unsigned a=Free;
                if(!s.state.compare_exchange_strong(a,Filling))continue;
                filling=&s;clear(s.data);s.generation=gen;break;
            }
        }
        if(!filling)break;
        auto& p=filling->data;
        const auto offset=p.outputs;
        if(append(p,k,n,cols,data,q)){
            if(expected)std::memcpy(filling->expected.y+offset,expected,(p.outputs-offset)*sizeof(I));
            if(p.rows==limit || p.count==descriptors)seal();
            return;
        }
        if(!p.count)break;
        seal();
    }
    dropped+=n;
}
bool compare(Slot& s){
    const auto& p=s.data;
    unsigned counts[5]{};
    for(unsigned j=0;j<p.count;j++){
        const auto d=p.parts[j];
        const auto family=std::countr_zero(d.mask);
        if(!single(d.mask) || family>=5)return false;
        if(!d.first)counts[family]+=d.rows;
        if(d.mask==Score){
            Best b=none();
            for(unsigned i=d.first;i<d.rows && i<d.first+tile;i++)b=best(b,value(p,d,i));
            auto a=s.expected.y+d.out+2*(d.first/tile);
            a[0]=b.score;a[1]=b.index;
        }
    }
    if(std::memcmp(s.expected.y,s.result.y,sizeof(I)*p.outputs))return false;
    for(unsigned i=0;i<5;i++)verified[i]+=counts[i];
    ++packets;total_rows+=p.rows;high(largest,p.rows);
    families.fetch_or(p.mask);
    if(p.rows>threshold)++large;
    if(std::popcount(p.mask)>1){
        ++mixed;
        if(p.rows>threshold)++large_mixed;
    }
    return true;
}
DWORD WINAPI worker(void*){
    cuda_market::live::Driver d;
    DeviceBatch gpu;
    if(!d.init(device_id) || !gpu.init(d,copy_only)){fault=-101;return 1;}
    mapped=gpu.mapped;active=true;
    for(;;){
        if(WaitForSingleObject(wake,INFINITE)!=WAIT_OBJECT_0){fault=-102;return 1;}
        for(unsigned i=0;i<4;i++){
            Slot& s=i==0?sync_slot:audit[i-1];
            unsigned a=Offered;
            if(!s.state.compare_exchange_strong(a,Running))continue;
            const bool live=valid_epoch(s.generation);
            if(live && !gpu.run(s.data,s.result)){fault=-103;return 1;}
            if(i){
                if(live && valid_epoch(s.generation) && !compare(s))fault=-104;
                s.state.store(Free);
            }else{
                a=Running;
                if(!s.state.compare_exchange_strong(a,Done))s.state.store(Free);
            }
        }
    }
}

struct Scratch{std::atomic_flag busy{}; Row rows[limit];};
Scratch scratch[8]{};
using ScoreFn=int(WINAPI*)(P,P);
ScoreFn original_score{};
bool pack_score(P src,P list,unsigned n,Query& q,Row* rows,unsigned& accepted,bool check=false){
    auto r=load<P>(list,0);
    if(!src || !r || load<unsigned>(list,8)<n || load<unsigned>(list,12)!=n)return false;
    const auto radius=load<I>(image,0x5c42428);
    Query actual{load<I>(src,0x150),load<I>(src,0x158),load<int>(src,0x5c),
       load<I>(image,0x5c43d30),fixed_mul_100k(radius,radius),load<I>(image,0x5c430f8)};
    if(check && std::memcmp(&q,&actual,sizeof(q)))return false;
    q=actual;
    accepted=0;
    for(unsigned i=0;i<n;i++,r+=16){
        const I c=load<int>(r,8);
        if(c<=0)return false;
        Row item{0,0,c};
        if(ratio(c,q.size)>=q.cut){
            auto obj=load<P>(r,0);
            if(!obj)return false;
            item={load<I>(obj,0x150),load<I>(obj,0x158),load<int>(obj,0xa4)?-c:c};
            ++accepted;
        }
        if(check && std::memcmp(rows+i,&item,sizeof(item)))return false;
        if(!check)rows[i]=item;
    }
    return true;
}
bool gpu_answer(const Query& q,Row* rows,unsigned n,U gen,U start,Best& answer){
    auto& s=sync_slot;
    unsigned state=Free;
    if(!s.state.compare_exchange_strong(state,Filling))return false;
    clear(s.data);s.generation=gen;
    if(!append(s.data,Score,n,0,reinterpret_cast<const I*>(rows),&q) || !valid_epoch(gen)){
        s.state.store(Free);return false;
    }
    const U budget=(freq*100+999999)/1000000;
    if(now()-start>=budget){s.state.store(Free);return false;}
    s.state.store(Offered);SetEvent(wake);
    for(;;){
        state=s.state.load();
        if(state==Done){
            const bool ok=valid_epoch(gen) && now()-start<budget;
            if(ok)answer=winner(s.result,0,n);
            s.state.store(Free);return ok;
        }
        if(!valid_epoch(gen) || now()-start>=budget){
            if(state==Offered && s.state.compare_exchange_strong(state,Free))return false;
            if(state==Running && s.state.compare_exchange_strong(state,Abandoned))return false;
        }
        _mm_pause();
    }
}
int WINAPI score(P src,P list){
    auto ret=static_cast<P>(__builtin_return_address(0));
    const U gen=session_reset::generation();
    if(!list || !valid_epoch(gen) || (ret!=image+0x1600ff1 && ret!=image+0x16014d2))
        return original_score(src,list);
    const auto n=load<unsigned>(list,12);
    auto& c=scores[ret==image+0x16014d2];
    ++c.calls;
    if(n>INT32_MAX){++invalid;return original_score(src,list);}
    c.rows+=n;++c.hist[bucket(n)];high(c.peak,n);
    if(!n || n>limit || (option==ScoreGpu && n<threshold)){
        if(n>limit)++invalid;
        return original_score(src,list);
    }
    Scratch* tmp=nullptr;
    for(auto& s:scratch)if(!s.busy.test_and_set()){tmp=&s;break;}
    if(!tmp){++invalid;return original_score(src,list);}
    struct Release {Scratch* s;~Release(){s->busy.clear();}} release{tmp};
    auto start=now();
    Query q;unsigned count{};
    if(!pack_score(src,list,n,q,tmp->rows,count) || !valid_epoch(gen)){
        ++invalid;return original_score(src,list);
    }
    c.eligible+=count;
    if(diagnostic()){
        const auto concurrent=inflight.fetch_add(n)+n;
        high(max_overlap,concurrent);
        observe_begin(n);
        const U t=now();
        const int original=original_score(src,list);
        const U cost=now()-t;
        observe_end(n);
        inflight-=n;c.elapsed+=cost;
        if(scope){scope->cost+=cost;++split_calls;}else ++outside;
        if(!valid_epoch(gen))return original;
        const auto b=reduce(q,tmp->rows,n);
        if(b.index!=original)fault=-105;
        else {++compared;submit(Score,n,0,reinterpret_cast<I*>(tmp->rows),nullptr,gen,&q);}
        return original;
    }
    Best result=none();
    const bool gpu=option==ScoreGpu && gpu_answer(q,tmp->rows,n,gen,start,result);
    if(!gpu){
        if(option==ScoreGpu)++late;
        result=reduce(q,tmp->rows,n);
    }
    if(!valid_epoch(gen) || result.index < -1 || result.index>=I(n) ||
       !pack_score(src,list,n,q,tmp->rows,count,true) || !valid_epoch(gen))
        return original_score(src,list);
    if(gpu)++gpu_used;else ++cpu_used;
    return int(result.index);
}

using SelectFn=P(WINAPI*)(P,P,P,P);
using ActionFn=P(WINAPI*)(P,P,P,P);
ActionFn previous_action{};
P WINAPI action(P a,P b,P c,P d){
    if(!scope || !a || __builtin_return_address(0)!=image+0x16e1ec8 ||
       !valid_epoch(session_reset::generation()))return previous_action(a,b,c,d);
    ++action_count;
    if(load<unsigned>(a,12)!=39)return previous_action(a,b,c,d);
    auto t=now();
    P out=previous_action(a,b,c,d);
    const auto dt=now()-t;
    ++action39;action39_ticks+=dt;high(action39_peak,dt);
    return out;
}
SelectFn previous_select{};
thread_local unsigned depth{};
thread_local U selection_epoch{};
thread_local Index index{};
P WINAPI select_objective(P ai,P region,P stance,P seed){
    const auto ret=static_cast<P>(__builtin_return_address(0));
    if(++depth==1)selection_epoch=ret==image+0x167d3e1?session_reset::generation():0;
    P result=previous_select(ai,region,stance,seed);
    --depth;
    return result;
}
using Merge=U(WINAPI*)(P,P,P,P);
Merge original_merge{};
struct Recent {
    Source input;
    Key destination;
    unsigned burst;
};
thread_local Recent sources[8]{};
thread_local unsigned sequence{};
thread_local bool inside_merge{};
thread_local unsigned in_node{};
using NodeFn=U(WINAPI*)(P);
NodeFn previous_node{};
U WINAPI node(P task){
    if(!valid_epoch(session_reset::generation()))return previous_node(task);
    ++node_calls;++in_node;
    auto answer=previous_node(task);
    --in_node;
    return answer;
}
// At this caller the result register is ignored; the local count survives.
// The reserve helper returns immediately for a zero-sized source table.
U WINAPI empty_guard(P dest,P src,P context,P filter){
    if(!src)return original_merge(dest,src,context,filter);
    const auto count=load<unsigned>(src,0x10);
    if(!count && empty_source(count,Key(__builtin_return_address(0))-Key(image),
                             valid_epoch(session_reset::generation()))){
        ++empty_used;
        return 0;
    }
    return original_merge(dest,src,context,filter);
}
U WINAPI merge(P dest,P src,P context,P filter){
    U gen=session_reset::generation();
    if(inside_merge || !valid_epoch(gen) || !src || !dest || !context || !filter)
        return original_merge(dest,src,context,filter);
    ++merges;
    if(in_node)++node_merges;
    if(empty_source(load<unsigned>(src,0x10),Key(__builtin_return_address(0))-Key(image),valid_epoch(gen))){
        ++empty_seen;
        if(in_node)++node_empty;
        auto counter=load<P>(context,8);
        if(!counter)return original_merge(dest,src,context,filter);
        auto before=load<unsigned>(counter,0);
        U result=original_merge(dest,src,context,filter);
        if(valid_epoch(gen)){
            if(load<unsigned>(counter,0)!=before)fault=-111;
            else ++empty_checked;
        }
        return result;
    }
    // Keep one short consecutive burst per thread so that the reuse
    // observation does not compare unrelated samples 64 calls apart.
    const auto id=sequence++;
    const auto phase=id%256;
    if(phase>=16)return original_merge(dest,src,context,filter);
    inside_merge=true;
    struct Guard {~Guard(){inside_merge=false;}} guard;
    Source s{};
    s.address=Key(src);s.epoch=gen;s.count=0;
    const auto count=load<unsigned>(src,0x10);
    const U length=U(load<unsigned>(src,0x14))+1+load<B>(src,0x18);
    auto slots=load<P>(src,8);
    const auto begin=load<P>(filter,0),end=load<P>(filter,8);
    const U mask=load<U>(filter,16);
    auto counter=load<P>(context,8);
    const auto weight=load<I>(context,0);
    if(!slots || !counter || count>Source::max_keys || length>2048 || !begin ||
       Key(end)<Key(begin) || Key(end)-Key(begin)>65536*8 || (Key(end)-Key(begin))%8){
        ++mod_skips;return original_merge(dest,src,context,filter);
    }
    const unsigned prior=load<unsigned>(counter,0);
    const U size=(Key(end)-Key(begin))/8;
    unsigned used=0;
    I data[2*Source::max_keys],expected[Source::max_keys];
    for(unsigned j=0;j<length;j++){
        auto p=slots+24*j;
        if(!p[4])continue;
        if(s.count>=count){++mod_skips;return original_merge(dest,src,context,filter);}
        const auto key=load<unsigned short>(p,8);
        const auto v=load<I>(p,16);
        s.items[s.count++]={v,key};
        if(key>=size || !(mask&load<U>(begin,8*key)))continue;
        data[2*used]=v;data[2*used+1]=weight;
        expected[used++]=fixed_mul_100k(v,weight);
    }
    if(s.count!=count){++mod_skips;return original_merge(dest,src,context,filter);}
    if(used)observe_begin(used);
    const U t=now();
    U result=original_merge(dest,src,context,filter);
    mod_ticks+=now()-t;
    if(used)observe_end(used);
    if(!valid_epoch(gen))return result;
    if(load<unsigned>(counter,0)-prior!=used){fault=-106;return result;}
    ++sampled;items+=count;passing+=used;
    if(in_node){++node_samples;node_passing+=used;}
    if(!used)++empty_masks;
    auto& record=sources[(Key(src)>>5)&7];
    if(phase && record.burst==id/256 && record.input.same(s)){
        ++same_source;
        if(in_node)++node_source_reuse;
        if(record.destination==Key(dest))++same_target;else ++new_target;
    }
    record.destination=Key(dest);record.input=s;record.burst=id/256;
    // A diagnostic copy of verified mask hits only. CPU owns the target
    // table, counters and notifications; no device wait under the lock.
    if(used)submit(Contribution,used,0,data,expected,gen);
    return result;
}
template<class T>bool install(unsigned rva,T fn,T& prev){
    return MH_CreateHook(image+rva,reinterpret_cast<void*>(fn),reinterpret_cast<void**>(&prev))==MH_OK;
}
} // namespace

extern "C" int v3_stance_pick(P db,P stance,const Key** bounds) noexcept {
    if(depth!=1 || !selection_epoch || !db || !stance || !valid_epoch(selection_epoch))return 0;
    auto base=load<P>(db,0x80);
    const auto n=load<unsigned>(db,0x8c);
    if(!base || !n || n>Index::defs){++index_skips;return 0;}
    auto fetch=[&](unsigned i,Index::Entry& e){
        auto row=load<P>(base,i*8);
        if(!row)return false;
        e.object=Key(row);e.size=load<unsigned>(row,0x4c);
        auto keys=load<P>(row,0x40);
        if(e.size>Index::stances || (e.size && !keys))return false;
        if(e.size)std::memcpy(e.keys,keys,e.size*8);
        return true;
    };
    if(!index.same(n,selection_epoch,fetch)){
        if(!index.assign(n,selection_epoch,fetch)){++index_skips;return 0;}
        ++rebuilds;
    }
    unsigned size=0;
    auto ptr=index.list(Key(stance),size);
    ++lookups;definitions+=n;matches+=size;
    if(option==WideVerify){
        unsigned seen=0;
        for(unsigned i=0;i<n;i++){
            Index::Entry e;
            if(!fetch(i,e)){++index_skips;return 0;}
            for(unsigned j=0;j<e.size;j++)if(e.keys[j]==Key(stance)){
                if(seen>=size || ptr[seen++]!=e.object){fault=-107;return 0;}
                break;
            }
        }
        if(seen!=size)fault=-108;else ++index_checked;
        return 0;
    }
    if(!ptr || size==n || !valid_epoch(selection_epoch)){++index_skips;return 0;}
    bounds[0]=ptr;bounds[1]=ptr+size;
    ++index_used;
    return 1;
}

bool profiling() noexcept{return diagnostic() && active.load();}
void enter(Range& a,U epoch,const void* range) noexcept {
    if(!range || scope || !valid_epoch(session_reset::generation()))return;
    auto p=static_cast<const B*>(range);
    a.first=load<unsigned>(p,0);a.end=load<unsigned>(p,4);
    if(a.end<=a.first)return;
    a.epoch=epoch;a.start=now();scope=&a;
}
void leave(Range& a) noexcept {
    const auto end=now();scope=nullptr;
    ++ranges;
    if(a.epoch>=std::size(epochs) || a.cost>end-a.start){++overflow;return;}
    auto& e=epochs[a.epoch];
    high(e.end,end);high(e.without,end-a.cost);
}
void sample(unsigned k,const I* x,const I* y,unsigned rows,unsigned cols,U epoch) noexcept {
    const auto kind=k==Growth?Population:k==Modifier?Factor:Demand;
    submit(kind,rows,cols,x,y,epoch);
}
// Interval between taking a numeric snapshot and native consumption, never
// used to claim that samples from different versions can actually be joined.
void observe_begin(unsigned rows) noexcept{
    high(peak_pending,pending_rows.fetch_add(rows,std::memory_order_relaxed)+rows);
}
void observe_end(unsigned rows) noexcept{
    pending_rows.fetch_sub(rows,std::memory_order_relaxed);
}
void flush() noexcept {
    if(option!=WideVerify || !active || packing.test_and_set())return;
    seal();packing.clear();
}
int error() noexcept{return fault.load();}
bool ready() noexcept{return active.load();}
void start() noexcept {
    if(option!=WideVerify && option!=ScoreGpu){active=true;return;}
    wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!wake){fault=-109;return;}
    HANDLE h=CreateThread(nullptr,0,worker,nullptr,0,nullptr);
    if(!h)fault=-110;else CloseHandle(h);
}
bool prepare(B* base,unsigned mode,unsigned ordinal,bool copy) noexcept {
    image=base;option=mode;device_id=ordinal;copy_only=copy;
    LARGE_INTEGER f;
    if(!QueryPerformanceFrequency(&f) || f.QuadPart<=0)return false;
    freq=U(f.QuadPart);
    struct Signature {unsigned off;const char (&bytes)[25];};
    static constexpr Signature sites[]={
        {0x2b4beb0,"\x48\x8b\x57\x08\x48\x8b\xda\x80\x7a\x04\x00\x75\x0d\x0f\x1f\x00\x48\x83\xc3\x18\x80\x7b\x04\x00"},
        {0x2b4beca,"\x0f\xb6\x4f\x18\x8b\x47\x14\xff\xc1\x03\xc1\x48\x98\x48\x8d\x0c\x40\x48\x8d\x3c\xca\x48\x3b\xdf"},
        {0x2b4c0d0,"\x48\x83\xc4\x50\x41\x5f\x41\x5e\x5f\x5d\x5b\xc3\xcc\xcc\xcc\xcc\x40\x53\x55\x57\x41\x54\x41\x57"},
        {0x2b4434e,"\xeb\x36\x48\x8d\x44\x24\x30\x48\x89\x6c\x24\x38\x4c\x8d\x4c\x24\x38\x48\x89\x44\x24\x50\x4c\x8d"},
        {0x798040,"\x4c\x8b\xc9\x85\xd2\x7e\x72\xc5\xfa\x10\x15\xf9\x9f\x39\x04\xc5\xea\x5e\x41\x1c\xc5\xfa\x5f\x0d"},
        {0x7980b9,"\xc3\xcc\xcc\xcc\xcc\xcc\xcc\x8b\xc2\x25\xff\xff\xff\x00\x3b\x41\x2c\x73\x21\x48\x8b\x49\x20\x44"},
        {0x15d9f40,"\x48\x8b\x41\x10\x4c\x63\x00\x48\x8b\x41\x08\x48\x8b\x10\x48\x8b\x01\x46\x8b\x0c\x82\x48\x8b\x08"},
        {0x15d9f7d,"\x0f\x85\x3d\xfd\x3a\xff\xc3\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\x40\x55\x41\x56\x41"},
        {0x1619480,"\x48\x8b\xc4\x48\x89\x58\x10\x48\x89\x70\x18\x48\x89\x78\x20\x48\x89\x48\x08\x55\x41\x54\x41\x55"},
        {0x16e1ec3,"\xe8\xb8\x75\xf3\xff\xff\xc3\x3b\xdf\x75\xa2\x45\x84\xf6\x74\x58\x83\x26\xfe\x48\x8d\x56\x50\x48"},
        {0x165a110,"\x4c\x8b\xdc\x49\x89\x4b\x08\x56\x41\x54\x48\x81\xec\x88\x00\x00\x00\x8b\x42\x0c\x45\x33\xe4\x8b"},
        {0x1600fec,"\xe8\x1f\x91\x05\x00\x85\xc0\x78\xab\x41\x80\x7c\x24\x08\x00\x75\x06\x49\x8b\x0c\x24\xeb\x03\x48"},
        {0x16014cd,"\xe8\x3e\x8c\x05\x00\x85\xc0\x78\xc6\x4c\x63\xe0\x4d\x03\xe4\x48\x8b\x85\xa0\x05\x00\x00\x4a\x8b"},
        {0x165a3d8,"\xe8\xf3\xeb\x58\xff\x48\xb9\x66\xe6\x09\x6a\x01\x00\x00\x00\x41\xba\x33\xf3\x04\xb5\x49\xb9\x09"},
        {0x165a75f,"\x48\x3b\xd6\x7e\x10\x45\x8b\xc4\x44\x89\xa4\x24\xa8\x00\x00\x00\x48\x8b\xf2\xeb\x08\x44\x8b\x84"},
        {0x167cf90,"\x48\x89\x5c\x24\x10\x4c\x89\x4c\x24\x20\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xec"},
        {0x167cffb,"\x4c\x8b\xb6\x80\x00\x00\x00\x48\x63\x86\x8c\x00\x00\x00\x4d\x8d\x2c\xc6\x4d\x3b\xf5\x0f\x84\x2b"},
        {0x167d00d,"\x4d\x3b\xf5\x0f\x84\x2b\x01\x00\x00\x66\x66\x0f\x1f\x84\x00\x00\x00\x00\x00\x49\x8b\x36\x33\xd2"},
        {0x167d020,"\x49\x8b\x36\x33\xd2\x33\xc9\x48\x63\x46\x4c\x85\xc0\x0f\x8e\x01\x01\x00\x00\x4c\x8b\xc0\x48\x8b"},
        {0x167d061,"\x4c\x8b\xcf\x4c\x8b\xc5\x49\x8b\xd4\x48\x8b\xce\xe8\xbe\x04\x1d\x00\x84\xc0\x0f\x84\xba\x00\x00"},
        {0x167d134,"\x49\x83\xc6\x08\x4d\x3b\xf5\x0f\x85\xdf\xfe\xff\xff\x48\x8b\x9c\x24\x88\x00\x00\x00\x49\x8b\xc7"},
        {0x167d3dc,"\xe8\xaf\xfb\xff\xff\x4c\x8b\xf0\x48\x8b\x08\x48\x8b\x11\x48\x8b\xc8\xff\xd2\x84\xc0\x0f\x84\xc0"},
        {0x2b4be90,"\x40\x53\x55\x57\x41\x56\x41\x57\x48\x83\xec\x50\x48\x8b\xfa\x4d\x8b\xf1\x8b\x52\x10\x4d\x8b\xf8"},
        {0x2b4bf90,"\xe8\xcb\x45\x00\x00\x80\x7c\x24\x38\x00\x48\x8b\x44\x24\x30\x4c\x8d\x50\x10\x0f\x85\xa6\x00\x00"},
        {0x2b4bfb3,"\xff\x00\x4d\x8b\x0f\x4a\x8d\x04\x21\x49\x3b\xc5\x77\x2a\x4b\x8d\x04\x21\x49\x3b\xc5\x77\x21\x49"},
        {0x2b4c047,"\x49\x89\x02\x48\x8b\x44\x24\x30\x49\x83\x3a\x00\x75\x50\x44\x0f\xb6\x40\x1c\x48\x8d\x50\x18\x41"},
        {0x2b48a60,"\x48\x89\x5c\x24\x08\x48\x8b\x41\x08\x48\x8b\xda\x48\xba\x66\xe6\x09\x6a\x01\x00\x00\x00\xff\x00"},
        {0x2b50560,"\x40\x55\x53\x56\x57\x41\x56\x41\x57\x48\x8b\xec\x48\x83\xec\x68\x48\x8b\xf9\x4d\x63\xf8\x48\x63"},
    };
    for(const auto& s:sites)if(std::memcmp(base+s.off,s.bytes,24))return false;
    if(mode==WideVerify || mode==StanceIndex){
        wchar_t stock[4]{};
        if(GetEnvironmentVariableW(L"V3PERF_REGION_STOCK",stock,4)!=1 || stock[0]!=L'1')return false;
        v3_stance_resume=base+0x167d00d;
        if(!install(0x167cf90,select_objective,previous_select) ||
           MH_CreateHook(base+0x167cffb,reinterpret_cast<void*>(&v3_stance_range),&v3_stance_original)!=MH_OK)
            return false;
    }
    if(mode==ModEmpty)return install(0x2b4be90,empty_guard,original_merge);
    if(mode==WideVerify || mode==ModProfile){
        if(!install(0x2b4be90,merge,original_merge) || !install(0x15d9f40,node,previous_node))return false;
    }
    if(diagnostic() && !install(0x1619480,action,previous_action))return false;
    return mode==StanceIndex || mode==ModProfile || install(0x165a110,score,original_score);
}
void profile_report(char* buf,int& n,int cap) noexcept {
    auto field=[&](const char* key,U value){
        if(n<0 || n>=cap)return;
        const auto size=std::snprintf(buf+n,cap-n," %s=%llu",key,value);
        if(size<0)n=cap;else n+=size;
    };
    U potential=0;
    for(auto& e:epochs){
        auto end=e.end.load(),residual=e.without.load();
        if(residual && end>residual)potential+=end-residual;
    }
    field("ranges",ranges);field("outside",outside);field("overflow",overflow);
    field("overlap_rows",max_overlap);field("bound_us",us(potential));field("scoped",split_calls);
    for(unsigned i=0;i<2;i++){
        auto& s=scores[i];
        if(n>=0 && n<cap)n+=std::snprintf(buf+n,cap-n,
            " site%u=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu",
            i,s.calls.load(),s.rows.load(),s.eligible.load(),s.peak.load(),us(s.elapsed.load()),
            s.hist[0].load(),s.hist[1].load(),s.hist[2].load(),s.hist[3].load(),s.hist[4].load());
    }
    field("score_checked",compared);field("score_cpu",cpu_used);field("score_gpu",gpu_used);
    field("score_late",late);field("invalid",invalid);
    field("lookups",lookups);field("defs",definitions);field("matches",matches);
    field("builds",rebuilds);field("index_checked",index_checked);
    field("index_used",index_used);field("index_skips",index_skips);
    field("merges",merges);field("sampled",sampled);field("items",items);field("passing",passing);
    field("same_source",same_source);field("same_target",same_target);field("new_target",new_target);
    field("mod_skips",mod_skips);field("empty_masks",empty_masks);field("sample_us",us(mod_ticks));
    field("packets",packets);field("large",large);field("mixed",mixed);field("wide_rows",total_rows);
    field("peak_rows",largest);field("dropped",dropped);field("families",families);field("wide_mapped",mapped);
    field("ai_rows",verified[0]);field("market_rows",verified[1]);field("growth_rows",verified[2]);
    field("factor_rows",verified[3]);field("contribution_rows",verified[4]);
    field("large_mixed",large_mixed);field("actions",action_count);field("actions39",action39);
    field("action39_us",us(action39_ticks));field("action39_max_us",us(action39_peak));
    field("node_calls",node_calls);field("node_merges",node_merges);field("node_samples",node_samples);
    field("node_reuse",node_source_reuse);field("node_passing",node_passing);field("node_empty",node_empty);
    field("empty_seen",empty_seen);field("empty_checked",empty_checked);field("empty_used",empty_used);
    field("peak_pending",peak_pending);field("pending",pending_rows);
    field("ms",GetTickCount64());
}
} // namespace v3::hot
