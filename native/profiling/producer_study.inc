// Included by value_study.cpp inside its diagnostic-only namespace.
// No game write, wait, allocation, or CUDA API call in any of these hooks.
namespace producers {
using namespace producer_columns;
enum Id : unsigned {
    List, Owner, Existing, Intermediate, Final, InnerCopy, Cleanup,
    ResolveState, Insert, MergeA, MergeB, D0, D1, D2, D3, D4, D5, TailAll, Dispatch,
    Worker, FillOrder, FillState, FillTail, CheckOrder, CheckState, CostNative, Total
};
constexpr const char* names[]={
    "list_c947c0","owner_c94720","existing_c862b0","intermediate_c848e0","output_c848e0",
    "copy_in_c848e0","clean_c861e0","resolve_798110","insert_d31f70","merge_4a0","merge_450",
    "dispatch_d26fe0","dispatch_d273d0","dispatch_d27630","dispatch_d27890","dispatch_d27af0",
    "dispatch_d27d50","tail_d1a1b0","dispatch_d27fb0","worker_daa720",
    "fill_order","fill_state","fill_tail","read_order","read_state","cost_native"
};
static_assert(std::size(names)==Total);
struct Timer {
    A calls{},ticks{},peak{},objects{};
    void add(U start,U n=0) {
        auto t=Service::now()-start;
        ++calls;ticks+=t;objects+=n;
        auto old=peak.load(std::memory_order_relaxed);
        while(old<t && !peak.compare_exchange_weak(old,t,std::memory_order_relaxed)){}
    }
};
Timer timings[Total];
std::atomic<Controller*> device{};
std::atomic<bool> in_tail{};
A attempted[Lanes]{},excluded[Lanes]{},changed[Lanes]{},read_values[Lanes]{};
A state_ids{},bad_owner{},entered{},with_cost{},test_market{},allowed_market{},cost_count{},reuse{},uncaptured{};
A lag_count{},lag_ticks{},no_factor{},factor_count{},budget[4]{};
struct Slice {
    Page* q{};
    U pos{},born{},bits[2]{};
    unsigned n{};
    P map{};
    unsigned char ids[goods]{};
    void cancel(){
        if(q && n)q->cancel(pos,n);
        q=nullptr;n=0;
    }
    void capture(P src,unsigned lane) {
        cancel();
        ++attempted[lane];
        auto* c=device.load(std::memory_order_acquire);
        if(!c || !src || read<int>(src,0x3c) || !live()){++excluded[lane];return;}
        bits[0]=read<U>(src,32);bits[1]=read<U>(src,40);
        map=src;
        const unsigned count=std::popcount(bits[0])+std::popcount(bits[1]);
        if(!count)return;
        const auto data=read<P>(src,8);
        const auto length=read<int>(src,0x14);
        const auto high=bits[1]?128-std::countl_zero(bits[1]):64-std::countl_zero(bits[0]);
        if(!data || length<high){++excluded[lane];return;}
        auto& page=c->pages[lane];
        if(!page.reserve(count,pos))return;
        q=&page;
        for(unsigned word=0;word<2;++word){
            for(U mask=bits[word];mask;mask&=mask-1){
                auto id=word*64+std::countr_zero(mask);
                ids[n]=static_cast<unsigned char>(id);
                q->x[(pos+n)&Page::mask]=read<I>(data,id*8);
                ++n;
            }
        }
        born=Service::now();
    }
    bool consume(P source,P target,I factor,unsigned lane) {
        if(!q)return false;
        const auto now=Service::now();
        if(lane==Orders){
            ++lag_count;lag_ticks+=now-born;
            const U ns=(now-born)*1000000000ULL/hz;
            ++budget[ns<1000?0:ns<5000?1:ns<20000?2:3];
        }
        // Independent check of the actual source at the native read. A
        // changed map cannot consume columns prepared for its predecessor.
        bool ok=source && !read<int>(source,0x3c) && bits[0]==read<U>(source,32) &&
                bits[1]==read<U>(source,40) && live() &&
                (lane==Orders || (source==map && target && !read<int>(target,0x3c)));
        for(unsigned j=0;ok && j<n;++j) {
            auto at=(pos+j)&Page::mask;
            I raw{};
            ok=market_delta_fast::map_lookup_checked(source,ids[j],goods,raw) && raw==q->x[at];
            if(lane==Orders)q->y[at]=factor;
            else ok=ok && market_delta_fast::map_lookup_checked(target,ids[j],goods,q->y[at]);
        }
        timings[lane==Orders?CheckOrder:CheckState].add(now,n);
        if(!ok){++changed[lane];cancel();return false;}
        read_values[lane]+=n;
        return true;
    }
    void result(P dst,unsigned lane){
        if(!q)return;
        for(unsigned j=0;j<n;++j){
            if(!dst || !market_delta_fast::map_lookup_checked(dst,ids[j],goods,
                       q->meta[(pos+j)&Page::mask].expected)){
                ++excluded[lane];cancel();return;
            }
        }
        q->publish(pos,n);q=nullptr;n=0;
    }
};
struct Pending { Slice data[2]; const Scope* frame{}; };
thread_local Pending order{};
thread_local Slice state[2]{};
thread_local bool worker{};
struct Context {
    P state{},modifier{};
    I factor{};
    bool first=true,reuse_ok=false,has=false;
    Page* q{};
    U pos{},start{};
};
thread_local Context* current{};

void assembled(void* dst,void* result){
    if(mode!=5 || !scope || !dst || dst!=result)return;
    const auto t=Service::now();
    order.frame=scope;
    auto ptr=static_cast<P>(dst);
    order.data[0].capture(ptr,Orders);
    order.data[1].capture(ptr+0x50,Orders);
    timings[FillOrder].add(t,order.data[0].n+order.data[1].n);
}
void scale_begin(void* p,I factor,bool second){
    if(order.frame!=scope)return;
    auto& v=order.data[second];
    if(v.consume(static_cast<P>(p),nullptr,factor,Orders))++factor_count;
}
void scale_end(void* dst,bool second){
    if(order.frame==scope)order.data[second].result(static_cast<P>(dst),Orders);
}
void end_order(const Scope* f){
    if(order.frame!=f)return;
    for(auto& s:order.data){if(s.q)++no_factor;s.cancel();}
    order.frame=nullptr;
}

using Two=void*(WINAPI*)(void*,P);
using Three=void*(WINAPI*)(void*,P,P);
using Clear=void(WINAPI*)(void*);
using LookupState=P(WINAPI*)(P,unsigned);
using InsertFn=void*(WINAPI*)(void*,void*,unsigned,P);
using DispatchFn=void(WINAPI*)(P,P,U,U,P);
using EndFn=void(WINAPI*)();
#include "route_study.inc"
Two list{},existing{};
Three owner{},combine{};
Clear clean{},item{};
LookupState resolve_state{};
InsertFn insert{};
DispatchFn dispatch[7]{};
EndFn tail{};
template<class Fn,class... Args>
auto timed(Id id,Fn fn,Args... args){
    auto t=Service::now();
    auto r=fn(args...);
    timings[id].add(t);
    return r;
}
void* WINAPI from_list(void* dst,P src){
    if(scope && __builtin_return_address(0)==image+0xc864d9)return timed(List,list,dst,src);
    return list(dst,src);
}
void* WINAPI from_owner(void* dst,P src,P who){
    if(scope && __builtin_return_address(0)==image+0xc86561)return timed(Owner,owner,dst,src,who);
    return owner(dst,src,who);
}
void* WINAPI from_existing(void* dst,P src){
    if(scope && __builtin_return_address(0)==image+0xc864f4)return timed(Existing,existing,dst,src);
    return existing(dst,src);
}
void* WINAPI join(void* dst,P a,P b){
    if(scope){
        auto site=__builtin_return_address(0);
        if(site==image+0xc86529 || site==image+0xc86596)return timed(Intermediate,combine,dst,a,b);
        if(site==image+0xc866e4)return timed(Final,combine,dst,a,b);
    }
    return combine(dst,a,b);
}
void* inside_copy(void* dst,P src){return timed(InnerCopy,clone,dst,src);}
void WINAPI release_maps(void* p){
    if(!scope || __builtin_return_address(0)!=image+0xc866ee)return clean(p);
    const auto start=Service::now();clean(p);timings[Cleanup].add(start);
}

void world_begin(){for(auto& s:state)s.cancel();}
void world_end(){for(auto& s:state)s.cancel();}
P WINAPI resolve(P mgr,unsigned id){
    if(collecting!=2 || __builtin_return_address(0)!=image+0xd18581)return resolve_state(mgr,id);
    auto p=timed(ResolveState,resolve_state,mgr,id);
    ++state_ids;
    if(!p || read<unsigned>(p,8)!=id){++bad_owner;world_end();return p;}
    if(mode==5){
        const auto start=Service::now();
        state[0].capture(p+0x4a0,StateMerge);
        state[1].capture(p+0x450,StateMerge);
        timings[FillState].add(start,state[0].n+state[1].n);
    }
    return p;
}
void* state_merge(void* dst,P src,bool second){
    auto& v=state[second];
    if(mode==5)v.consume(src,static_cast<P>(dst),0,StateMerge);
    auto r=timed(second?MergeB:MergeA,merge,dst,src);
    if(mode==5)v.result(static_cast<P>(dst),StateMerge);
    return r;
}
void* WINAPI index_item(void* a,void* b,unsigned id,P arg){
    if(collecting==2 && __builtin_return_address(0)==image+0xd1865d)
        return timed(Insert,insert,a,b,id,arg);
    return insert(a,b,id,arg);
}
template<unsigned K> void WINAPI submit(P a,P b,U c,U d,P e){
    constexpr unsigned ret[]={0xd18df6,0xd19512,0xd195f6,0xd196da,0xd197fa,0xd198de,0xd1a2a7};
    if(!a || (K==6?!in_tail.load():collecting!=2) ||
       __builtin_return_address(0)!=image+ret[K])return dispatch[K](a,b,c,d,e);
    const auto lo=read<unsigned>(a,12),hi=read<unsigned>(a,16);
    auto t=Service::now();
    dispatch[K](a,b,c,d,e);
    timings[K==6?Dispatch:D0+K].add(t,hi>=lo?hi-lo:0);
}
void WINAPI potentials(){
    if(!live() || in_tail.exchange(true))return tail();
    const auto start=Service::now();
    tail();
    in_tail.store(false);
    timings[TailAll].add(start);
}
void WINAPI work(void* p){
    if(!in_tail.load() || worker || !live())return item(p);
    auto start=Service::now();
    Context c{};
    current=&c;worker=true;
    if(mode==6 && !(random_bits()&31)){
        routes::observing=true;routes::previous=nullptr;++routes::sampled;
    }
    item(p);
    routes::observing=false;routes::previous=nullptr;
    worker=false;current=nullptr;
    timings[Worker].add(start);
    if(c.has)++with_cost;
}
void gate(bool allowed){++test_market;if(allowed)++allowed_market;}
void potential_begin(P s,P g){
    auto& w=*current;
    ++cost_count;w.has=true;
    if(mode!=5 || !s || !g || !live()){w.start=Service::now();return;}
    auto* ctrl=device.load(std::memory_order_acquire);
    if(!ctrl){++uncaptured;w.start=Service::now();return;}
    const auto t=Service::now();
    ++attempted[Potential];
    const auto mod=read<P>(s,0x1928);
    using Lookup=I*(WINAPI*)(P,I*,unsigned);
    if(w.first || w.state!=s || w.modifier!=mod || !w.reuse_ok){
        w.state=s;w.modifier=mod;w.first=false;
        const auto key=read<std::uint16_t>(image,0x543a3f4);
        I value{};
        w.reuse_ok=mod && reinterpret_cast<Lookup>(image+0x850830)(mod+0x10,&value,key)==&value;
        w.factor=I(U(value)+100000);
        ++entered;
    }else ++reuse;
    auto& page=ctrl->pages[Potential];
    if(!w.reuse_ok)++excluded[Potential];
    else if(page.reserve(1,w.pos)){
        w.q=&page;
        const unsigned j=w.pos&Page::mask;
        page.x[j]=read<I>(g,0x50);
        page.y[j]=w.factor;
    }
    timings[FillTail].add(t,w.q?1:0);
    w.start=Service::now();
}
void potential_end(I* answer,I* dst){
    auto& w=*current;
    timings[CostNative].add(w.start);
    if(!w.q)return;
    if(answer && answer==dst){
        ++read_values[Potential];
        w.q->meta[w.pos&Page::mask].expected=*answer;
        w.q->publish(w.pos,1);
    }else{
        ++changed[Potential];w.q->cancel(w.pos,1);
    }
    w.q=nullptr;
}

bool prepare(){
    static constexpr struct { unsigned rva; const char* code; } sites[]={
        {0xc947c0,"\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x55\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\x90\x48"},
        {0xc94720,"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x50\x83\x3d\x92\x11\x7d\x04\x00\x49\x8b"},
        {0xc862b0,"\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x4c\x24\x08\x57\x41\x56\x41\x57\x48\x83\xec\x20"},
        {0xc848e0,"\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41"},
        {0xc861e0,"\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x8b\x91\xa0\x00\x00\x00\x33\xff\x48\x8b\xd9\x48\x85"},
        {0x798110,"\x8b\xc2\x25\xff\xff\xff\x00\x3b\x41\x2c\x73\x21\x48\x8b\x49\x20\x44\x8b\xc0\x4d\x03\xc0\x4a\x8b"},
        {0xd31f70,"\x48\x89\x5c\x24\x10\x55\x56\x57\x41\x56\x41\x57\x48\x81\xec\xe0\x00\x00\x00\x4d\x8b\xf9\x49\x63"},
        {0xd26fe0,"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x4c\x24\x20\x55\x48\x8d\xac"},
        {0xd273d0,"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x4c\x24\x20\x55\x48\x8d\xac"},
        {0xd27630,"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x4c\x24\x20\x55\x48\x8d\xac"},
        {0xd27890,"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x4c\x24\x20\x55\x48\x8d\xac"},
        {0xd27af0,"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x4c\x24\x20\x55\x48\x8d\xac"},
        {0xd27d50,"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x4c\x24\x20\x55\x48\x8d\xac"},
        {0xd27fb0,"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x4c\x89\x4c\x24\x20\x55\x48\x8d\xac"},
        {0xd1a1b0,"\x48\x89\x5c\x24\x10\x55\x48\x8d\x6c\x24\xa9\x48\x81\xec\xc0\x00\x00\x00\xc7\x45\xe7\xb7\x04\x00"},
        {0xdaa720,"\x40\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\xc8\xfd\xff\xff\x48\x81\xec"},
        {0xc864d4,"\xe8\xe7\xe2\x00\x00\xe9\xc6\x00\x00\x00\x80\x7f\x40\x00\x74\x4f\x48\x8b\x57\x38\x48\x8d\x8d\xa0"},
        {0xc864ef,"\xe8\xbc\xfd\xff\xff\x90\x48\x8d\x95\xa8\x00\x00\x00\x48\x8d\x4c\x24\x78\xe8\x3a\x51\xc9\xff\x48"},
        {0xc8655c,"\xe8\xbf\xe1\x00\x00\x90\x48\x8d\x95\xd8\x01\x00\x00\x48\x8d\x4c\x24\x78\xe8\xcd\x50\xc9\xff\x48"},
        {0xc86524,"\xe8\xb7\xe3\xff\xff\x90\x48\x8d\x8d\xa0\x00\x00\x00\xeb\x6b\x48\x8b\x07\x8b\x88\xb0\x0e\x00\x00"},
        {0xc86591,"\xe8\x4a\xe3\xff\xff\x90\x48\x8d\x8d\xd0\x01\x00\x00\xe8\x7d\xdf\xbd\xff\x90\x48\x8b\x4f\x10\x48"},
        {0xc866df,"\xe8\xfc\xe1\xff\xff\x90\x48\x8d\x4d\xe0\xe8\xf2\xfa\xff\xff\x48\x8b\xc6\x4c\x8d\x9c\x24\x00\x04"},
        {0xc866e9,"\xe8\xf2\xfa\xff\xff\x48\x8b\xc6\x4c\x8d\x9c\x24\x00\x04\x00\x00\x49\x8b\x5b\x10\x49\x8b\x73\x20"},
        {0xc84919,"\xe8\x22\x6d\xc9\xff\x90\x48\x8b\xd6\x49\x8d\x4d\x50\xe8\x15\x6d\xc9\xff\x90\x4d\x8d\xbd\xa0\x00"},
        {0xd1857c,"\xe8\x8f\xfb\xa7\xff\x48\x8b\xf0\x4c\x8d\xae\x50\x04\x00\x00\x48\x8d\x96\xa0\x04\x00\x00\x48\x89"},
        {0xd18658,"\xe8\x13\x99\x01\x00\x4c\x8b\x74\x24\x60\x48\x8b\x45\x10\x48\x63\x70\x10\x8b\xce\xe8\x0f\x13\x77"},
        {0xd18df1,"\xe8\xea\xe1\x00\x00\x90\x80\x7d\xbc\x00\x74\x09\x48\x8b\x4d\xb0\x8b\x45\xb8\x89\x01\x48\x8d\x4d"},
        {0xd1950d,"\xe8\xbe\xde\x00\x00\x90\x80\x7d\xbc\x00\x74\x09\x48\x8b\x4d\xb0\x8b\x45\xb8\x89\x01\x48\x8d\x4d"},
        {0xd195f1,"\xe8\x3a\xe0\x00\x00\x90\x80\x7d\xbc\x00\x74\x09\x48\x8b\x4d\xb0\x8b\x45\xb8\x89\x01\x48\x8d\x4d"},
        {0xd196d5,"\xe8\xb6\xe1\x00\x00\x90\x80\x7d\xbc\x00\x74\x09\x48\x8b\x4d\xb0\x8b\x45\xb8\x89\x01\x48\x8d\x4d"},
        {0xd197f5,"\xe8\xf6\xe2\x00\x00\x90\x80\x7d\xbc\x00\x74\x09\x48\x8b\x4d\xb0\x8b\x45\xb8\x89\x01\x48\x8d\x4d"},
        {0xd198d9,"\xe8\x72\xe4\x00\x00\x90\x80\x7d\xbc\x00\x74\x09\x48\x8b\x4d\xb0\x8b\x45\xb8\x89\x01\x48\x8d\x4d"},
        {0xd1a2a2,"\xe8\x09\xdd\x00\x00\x90\x80\x7d\x3b\x00\x74\x09\x48\x8b\x4d\x2f\x8b\x45\x37\x89\x01\x48\x8d\x4d"},
        {0xd37d50,"\x48\x8b\x41\x10\x48\x63\x10\x48\x8b\x41\x08\x48\x8b\x08\x48\x8b\x0c\xd1\x48\x83\xc1\x18\xe9\xb5"},
        {0xdaa96a,"\xe8\xf1\x6f\xb9\xff\x84\xc0\x0f\x84\x01\x06\x00\x00\x48\x63\x5f\x10\x8b\xcb\xe8\xfe\xef\x6d\x00"},
        {0xdaae63,"\xe8\xf8\xb3\x02\x00\x4c\x8b\x10\x4d\x85\xd2\x75\x08\x49\x8b\xdf\xe9\xc5\x00\x00\x00\x48\xb8\xa3"},
        {0x1050ef8,"\x48\x83\xc4\x20\x5b\xe9\xae\x92\xcc\xff\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc"},
    };
    for(auto s:sites)if(std::memcmp(image+s.rva,s.code,24))return false;
    auto hook=[](unsigned i,auto fn,auto& orig){
        return MH_CreateHook(image+sites[i].rva,reinterpret_cast<void*>(fn),
                             reinterpret_cast<void**>(&orig))==MH_OK;
    };
    return (mode!=6 || routes::install()) &&
        hook(0,from_list,list) && hook(1,from_owner,owner) && hook(2,from_existing,existing) &&
        hook(3,join,combine) && hook(4,release_maps,clean) && hook(5,resolve,resolve_state) &&
        hook(6,index_item,insert) && hook(7,submit<0>,dispatch[0]) && hook(8,submit<1>,dispatch[1]) &&
        hook(9,submit<2>,dispatch[2]) && hook(10,submit<3>,dispatch[3]) &&
        hook(11,submit<4>,dispatch[4]) && hook(12,submit<5>,dispatch[5]) &&
        hook(13,submit<6>,dispatch[6]) && hook(14,potentials,tail) && hook(15,work,item);
}

// Called by the profiling controller. It is the sole CUDA owner.
void report(FILE* f,bool done){
    auto ms=[](U t){return 1000.*t/hz;};
    std::fprintf(f,"[producer.regions]\nname,calls,ms,peak_ms,objects\n");
    for(unsigned j=0;j<Total;++j){
        auto& s=timings[j];
        std::fprintf(f,"%s,%llu,%.6f,%.6f,%llu\n",names[j],s.calls.load(),ms(s.ticks.load()),
                     ms(s.peak.load()),s.objects.load());
    }
    std::fprintf(f,"\n[producer.inputs]\nstates=%llu bad_owner=%llu workers_cost=%llu gates=%llu allowed=%llu "
        "cost=%llu factor_reads=%llu reuse=%llu uncaptured=%llu missing=%llu factors=%llu "
        "lag_count=%llu lag_ms=%.6f lt1=%llu lt5=%llu lt20=%llu ge20=%llu\n\n",
        state_ids.load(),bad_owner.load(),with_cost.load(),test_market.load(),allowed_market.load(),
        cost_count.load(),entered.load(),reuse.load(),uncaptured.load(),no_factor.load(),factor_count.load(),
        lag_count.load(),ms(lag_ticks.load()),budget[0].load(),budget[1].load(),budget[2].load(),budget[3].load());
    std::fprintf(f,"[producer.assembly]\ncalls=%llu ms=%.6f outer_copies=%llu outer_copy_ms=%.6f\n\n",
                 producer.calls.load(),ms(producer.ticks.load()),nested_copies.calls.load(),ms(nested_copies.ticks.load()));
    if(mode==6)routes::dump(f);
    if(mode!=5 && mode!=6)return;
    static int error{};
    static bool finished{};
    static Measures summary[Lanes]{};
    static U heads[Lanes]{},tails[Lanes]{},lost[Lanes]{},skip[Lanes]{},luid{};
    if(!finished && !error){
        auto* ctrl=device.load();
        if(!ctrl){
            ctrl=new(std::nothrow) Controller{};
            if(!ctrl || !ctrl->init(ordinal)){delete ctrl;ctrl=nullptr;error=1;}
            else {luid=ctrl->dev.luid;device.store(ctrl,std::memory_order_release);}
        }
        if(ctrl){
            if(!ctrl->drain())error=2;
            bool empty=true;
            for(unsigned k=0;k<Lanes;++k){
                auto& p=ctrl->pages[k];
                summary[k]=ctrl->stats[k];heads[k]=p.head.load();tails[k]=p.tail.load();
                skip[k]=p.cancelled.load();lost[k]=p.dropped.load();
                empty&=heads[k]==tails[k];
            }
            if(done && empty){device.store(nullptr);delete ctrl;finished=true;}
        }
    }
    std::fprintf(f,"[producer.device]\nordinal=%u luid=%llu error=%d finished=%d\n\n",
                 ordinal,luid,error,int(finished));
    std::fprintf(f,"[producer.lanes]\nlane,attempts,excluded,changed,published,head,tail,dropped,cancelled,"
        "batches,rows,peak,splits,cpu_ms,pack_ms,staged_ms,direct_ms,cpu_diff,staged_diff,direct_diff\n");
    for(unsigned k=0;k<Lanes;++k){
        if(mode==6 && k!=StateMerge)continue;
        const auto& s=summary[k];
        std::fprintf(f,"%u,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,"
            "%.6f,%.6f,%.6f,%.6f,%llu,%llu,%llu\n",k,attempted[k].load(),excluded[k].load(),
            changed[k].load(),read_values[k].load(),heads[k],tails[k],lost[k],skip[k],s.groups,s.rows,
            s.peak,s.splits,ms(s.cpu),ms(s.packing),ms(s.copied),ms(s.direct),s.cpu_diff,s.copy_diff,s.direct_diff);
    }
    std::fprintf(f,"\n");
}
} // namespace producers
