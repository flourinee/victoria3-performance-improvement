#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <initializer_list>
#include "scope_study.hpp"
#include "../population/growth.hpp"

namespace v3::scope_study {
namespace {
using Count = std::atomic<Tick>;
using P = Byte*;
P image{};
Tick frequency{};
bool audit{}, fast_marks{}, fast_ai{};
bool solo() noexcept { return __atomic_load_n(image+0x5c9d578,__ATOMIC_ACQUIRE)==0; }
Tick now() noexcept {
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
void peak(Count& counter, Tick value) noexcept {
    auto last=counter.load(std::memory_order_relaxed);
    while(last<value && !counter.compare_exchange_weak(last,value,std::memory_order_relaxed)) {}
}

// The dirty byte is set before propagation. Always keep native propagation
// and native queue insertion. Only test membership in the current TLS set.
using Mark = bool (WINAPI*)(P,Tick);
using Register = void (WINAPI*)(P,U,U);
using LocalTable = P (WINAPI*)(P);
struct Result { P cell; Byte inserted; };
using Insert = Result* (WINAPI*)(P,Result*,U,const U*);
Mark mark{};
Register enqueue{};
LocalTable local_table{};
Insert group_insert{}, id_insert{};
Count requests{}, pre_dirty{}, accepted{}, repeated_marks{};
Count registered{}, duplicate{}, group_hits{}, direct{}, incorrect{};
thread_local unsigned local_groups{}, local_direct{};
// Never add a contended atomic to every lookup in the timing modes.
// The counters in those modes are lower bounds. Audit counts are exact.
void record(Count& total,unsigned& pending) noexcept {
    if (audit) ++total;
    else if (++pending==256) {
        total.fetch_add(256,std::memory_order_relaxed);
        pending=0;
    }
}

bool WINAPI observe_mark(P node,Tick mask) {
    if (!node || !solo()) return mark(node,mask);
    const bool dirty=__atomic_load_n(node+0x58,__ATOMIC_ACQUIRE)!=0;
    const bool ok=mark(node,mask);
    ++requests;
    if (dirty) ++pre_dirty;
    if (ok) {
        ++accepted;
        if (dirty) ++repeated_marks;
    }
    return ok;
}

void WINAPI register_node(P owner,U id,U type) {
    if (!owner || !solo()) return enqueue(owner,id,type);
    P map=local_table(owner+0x7c0);
    const auto a=hash32(type), b=hash32(id);
    Result group{}, item{};
    P g=home<56,4,8>(map,type,a);
    if (g) record(group_hits,local_groups);
    if (!g || audit) {
        group_insert(map,&group,a,&type);
        if (g && g!=group.cell) ++incorrect;
        g=group.cell;
    }
    P set=g+16;
    P found=home<8,0,4>(set,id,b);
    if (found) record(direct,local_direct);
    if (found && !audit) return;
    id_insert(set,&item,b,&id);
    if (audit) {
        ++registered;
        if (!item.inserted) ++duplicate;
        if (found && (found!=item.cell || item.inserted)) ++incorrect;
    }
}

// Per-invocation accounting. No handle or object survives the scope.
using Sync = void (WINAPI*)(P,P);
using Resolve = P (WINAPI*)(const U*);
using Find = P (WINAPI*)(P,const P*,const P*);
Sync sync_items{};
Resolve resolve{};
Find strategies{};
using GetMgr = P* (WINAPI*)();


bool is_default_item(P obj) noexcept {
    if (!obj) return false;
    P vt=read<P>(obj,0);
    if (!vt) return false;
    P test=read<P>(vt,8);
    return test==image+0x67bfd0 || (test==image+0x728600 && read<U>(obj,8)==~U(0));
}

Count proofs{}, refused[8]{}, neutral_matches{}, empty_missing{}, proof_errors{};
Count pre_ids{}, pre_types{}, avoided_ids{}, avoided_types{}, neutral_method{};
P neutral_strategy() {
    const auto mgr=reinterpret_cast<GetMgr>(image+0x7d6410)();
    return mgr && *mgr ? read<P>(*mgr,0xf60) : nullptr;
}

// Preflight *before* any engine mutation. The full native pass handles
// every ambiguous lookup, non-constant validity test or pending change.
unsigned prove_stable(P ai,P neutral) {
    if (!neutral || (read<int>(image,0x54658c8)!=2 && read<int>(image,0x54658b8)!=1))
        return 1;
    P dummy=read<P>(image,0x5cab058);
    P pool=read<P>(image,0x5cabd98);
    if (!pool || read<U>(pool,0x2c)>0xffffff || !is_default_item(dummy)) return 2;
    P country=reinterpret_cast<Resolve>(image+0x735ba0)(reinterpret_cast<const U*>(ai+0x50));
    if (!country) return 3;
    const auto count=read<U>(country,0x46c);
    const U* ids=read<const U*>(country,0x460);
    if (count>16 || (count && !ids)) return 3;
    Entry items[16];
    for (U i=0;i<count;++i) {
        if (audit) ++pre_ids;
        P item=reinterpret_cast<Resolve>(image+0x988fb0)(ids+i);
        if (!item || read<U>(item,8)!=ids[i] || ids[i]==~U(0)) return 4;
        P vt=read<P>(item,0);
        if (!vt || read<P>(vt,8)!=image+0x728600) return 4;
        items[i]={read<P>(item,0x18),read<P>(item,0x28)};
    }
    const auto mgr=reinterpret_cast<GetMgr>(image+0x7a24e0)();
    if (!mgr || !*mgr) return 5;
    const auto types=read<const P*>(*mgr,0xf60);
    const auto width=read<U>(*mgr,0xf6c);
    if (width>512 || !types || !read<P>(ai,0xd0)) return 5;
    P fallback=read<P>(image,0x5cab1c0);
    const auto lookup=reinterpret_cast<Find>(image+0x16a9ee0);
    for (U j=0;j<width;++j) {
        if (audit) ++pre_types;
        P expected=lookup(ai+0xc8,types+j,&fallback);
        const auto match=first_item(items,count,types[j],expected);
        if (match==Match::different) return 6;
        if (match==Match::absent && expected!=neutral) {
            // A dummy is not necessarily the manager's neutral value.
            if (!expected || !read<P>(expected,0) || read<P>(read<P>(expected,0),0)!=image+0x67bfd0)
                return 7;
        }
    }
    return 0;
}
struct Search {
    P neutral{};
    Handles seen;
    P key{}, expected{};
    unsigned types{}, matched{}, defaults{}, empty{}, pending{};
    bool found{};
    void finish() noexcept {
        if (key && !found && expected==neutral) { ++empty; ++neutral_matches; }
        else if (key && !found) ++empty_missing;
    }
};
thread_local Search* current{};
Count countries{}, queries{}, repeat{}, different{}, excess{}, max_lookups{}, synced{}, kinds{}, present{}, defaults{}, empty{}, pending{};
Count live_method{};
void WINAPI on_sync(P ai,P seed) {
    auto* outer=current;
    struct Restore { Search* old; ~Restore() { current=old; } } restore{outer};
    current=nullptr;
    if (__builtin_return_address(0)!=image+0x165d035 || !ai || !solo()) return sync_items(ai,seed);
    if (read<int>(image,0x54658c8)!=2 && read<int>(image,0x54658b8)!=1)
        return sync_items(ai,seed);
    P neutral=neutral_strategy();
    // The neutral strategy's validity test is still called by the engine.
    // Only elide that call for a proven side-effect-free stub.
    P vt=neutral ? read<P>(neutral,0) : nullptr;
    P test=vt ? read<P>(vt,0) : nullptr;
    const auto rva=reinterpret_cast<std::uintptr_t>(test)-reinterpret_cast<std::uintptr_t>(image);
    const bool pure=rva>=0x1000 && rva<=0x456e220 &&
        (test==image+0x67bfd0 || test==image+0x728600 ||
         !std::memcmp(test,"\xb0\x01\xc3",3) || !std::memcmp(test,"\x32\xc0\xc3",3));
    if (audit && rva<0x456e230) neutral_method.store(rva,std::memory_order_relaxed);
    const auto reason=pure ? prove_stable(ai,neutral) : 1u;
    if (reason==0) {
        ++proofs;
        if (!audit) return;
    } else if (audit) ++refused[reason];
    if (!audit) return sync_items(ai,seed);
    Search work;
    work.neutral=neutral;
    current=&work;
    sync_items(ai,seed);
    work.finish();
    ++countries;
    queries+=work.seen.calls;
    repeat+=work.seen.repeats;
    different+=work.seen.different;
    excess+=work.seen.excess;
    peak(max_lookups,work.seen.calls);
    kinds+=work.types;
    present+=work.matched;
    defaults+=work.defaults;
    empty+=work.empty;
    pending+=work.pending;
    if (work.types && work.empty+work.matched==work.types) ++synced;
    if (!reason) {
        avoided_ids+=work.seen.calls;
        avoided_types+=work.types;
    }
    if (!reason && (work.pending || work.seen.different || work.seen.excess))
        ++proof_errors;
}
P WINAPI on_strategy(P table,const P* key,const P* fallback) {
    auto* ctx=current;
    const bool observe=ctx && __builtin_return_address(0)==image+0x167d291;
    if (observe) {
        ctx->finish();
        ctx->key=*key;
        ctx->found=false;
        ++ctx->types;
    }
    P value=strategies(table,key,fallback);
    if (observe) {
        ctx->expected=value;
        if (value==*fallback) ++ctx->defaults;
    }
    return value;
}
P WINAPI on_resolve(const U* handle) {
    auto* ctx=current;
    if (!ctx || __builtin_return_address(0)!=image+0x167d2be) return resolve(handle);
    const U id=*handle;
    P obj=resolve(handle);
    ctx->seen.see(id,obj);
    if (obj && read<P>(obj,24)==ctx->key) {
        ctx->found=true;
        if (read<P>(obj,40)==ctx->expected) ++ctx->matched;
        else ++ctx->pending;
        if (auto* vt=read<P>(obj,0)) {
            auto addr=reinterpret_cast<std::uintptr_t>(read<P>(vt,8))-reinterpret_cast<std::uintptr_t>(image);
            if (addr < 0x456e230) live_method.store(addr,std::memory_order_relaxed);
        }
    }
    return obj;
}

// Only match one open dispatch of the specified kind. Discard nested or
// overlapping intervals. The stock dispatch joins its workers before return.
struct Window {
    Count depth{}, overlaps{}, start{}, first{}, work{}, n{}, width{}, widest{}, seen{}, late{}, sum{}, slow{}, zero{}, total{}, mismatch{};
    void enter(int count) noexcept {
        if (depth.fetch_add(1)) { ++overlaps; return; }
        start=0; first=0; work=0;
        if (count<=0) { ++zero; return; }
        ++n;
        width+=unsigned(count);
        peak(widest,unsigned(count));
        start=now();
    }
    void use() noexcept {
        if (depth.load()!=1 || !start.load()) return;
        if (!first.load()) {
            Tick unused=0;
            first.compare_exchange_strong(unused,now());
        }
        ++work;
    }
    void leave(int expected) noexcept {
        const auto initial=start.exchange(0);
        if (initial && depth.load()==1) {
            const auto t=first.load();
            if (t>=initial) {
                const auto dt=t-initial;
                ++seen;
                sum+=dt;
                if (double(dt)*1e6/frequency>=100) ++late;
                peak(slow,dt);
            }
            total+=work.load();
            if (expected>=0 && work.load()!=unsigned(expected)) ++mismatch;
        }
        --depth;
    }
};
Window investment, first_score, first_estimate, state_prices, market_prices;
using Dispatch = void (WINAPI*)(const growth::Desc*,P,P,P,P);
using Candidate = void (WINAPI*)(P,P,P,U,U);
using Loop = P (WINAPI*)(P,P);
using Score = P (WINAPI*)(P,U,P,P,P,P,P,P);
using Price = void (WINAPI*)(P,Byte);
Dispatch filtered{}, full{};
Candidate candidate{};
Loop loop{};
Score score{};
Price state_update{}, market_update{};
thread_local bool in_candidate{};
struct LoopData { unsigned scores{}, estimates{}; Tick start{}, first{}; };
thread_local LoopData* iteration{};
Count domestic{}, foreign{}, score_count{}, max_scores{}, estimates{}, max_estimates{}, loop_windows{}, loop_wait{};
// Distinct pools can dispatch concurrently. Keep a fixed set of observation
// slots, published before native dispatch and retired after the native join.
// An overlap for the same pool fails the coverage check instead of pairing
// workers by time or assuming they share the dispatcher's TLS.
struct PoolWindow {
    std::atomic<P> pool{};
    Tick start{};
    Count ready{}, first_read{}, reads{}, rows{};
    struct Sample {
        Count first{}, jobs{};
        void use() noexcept {
            if (!first.load()) {
                Tick blank=0;
                first.compare_exchange_strong(blank,now());
            }
            ++jobs;
        }
        void save(Window& summary,Tick start,int width,bool exact) {
            const auto t=first.exchange(0);
            const auto count=jobs.exchange(0);
            if (width<=0) { ++summary.zero; return; }
            ++summary.n;
            summary.width+=unsigned(width);
            peak(summary.widest,unsigned(width));
            summary.total+=count;
            if (exact && count!=unsigned(width)) ++summary.mismatch;
            if (t>=start) {
                ++summary.seen;
                summary.sum+=t-start;
                if ((t-start)*1e6/frequency>=100) ++summary.late;
                peak(summary.slow,t-start);
            }
        }
    } assigned, scored, valued;
};
PoolWindow pools[256];
SRWLOCK booking=SRWLOCK_INIT;
thread_local PoolWindow* selected{};
Count total_maps{}, total_rows{}, price_reads{}, price_batches{}, sum_ready{}, max_ready{}, all_ready{}, unmatched_workers{};
using Scale = P (WINAPI*)(P,std::int64_t);
using Value = std::int64_t* (WINAPI*)(const Byte*,std::int64_t*,const Byte*,const Byte*,const Byte*);
Scale scale{};
Value value{};

P WINAPI on_scale(P map,std::int64_t factor) {
    P result=scale(map,factor);
    if (selected && result==map && map && __builtin_return_address(0)==image+0xc873a5) {
        // Only groups with a nonempty caller vector can lead to consumption.
        const auto n=read<U>(map,0x24c-0xf0);
        if (n && n<=65536) {
            selected->rows+=n;
            ++selected->ready;
        }
    }
    return result;
}

std::int64_t* WINAPI on_value(const Byte* state,std::int64_t* out,const Byte* good,
                              const Byte* num,const Byte* den) {
    if (selected && __builtin_return_address(0)==image+0xc87796) {
        // Record how many scaled order maps existed by the first consumer.
        // Count+1 reserves zero as the "no call yet" marker.
        const Tick ready=selected->ready.load();
        Tick unset=0;
        selected->first_read.compare_exchange_strong(unset,ready+1);
        ++selected->reads;
    }
    return value(state,out,good,num,den);
}

// Linear probing keeps simultaneous, unrelated country pools independent.
// No pointer survives the join, including in nested dispatches.
PoolWindow* lane(P pool,bool claim) noexcept {
    const auto key=reinterpret_cast<std::uintptr_t>(pool);
    const auto index=(key^(key>>11)^(key>>18))&255;
    PoolWindow* free=nullptr;
    for (unsigned i=0; i<256; ++i) {
        auto& w=pools[(index+i)&255];
        P other=w.pool.load();
        if (other==pool) return claim?nullptr:&w;
        if (claim && !other && !free) free=&w;
    }
    if (free) free->pool=pool;
    return free;
}
template<bool all>
void WINAPI on_dispatch(const growth::Desc* d,P job,P a,P b,P source) {
    const auto fn=all?full:filtered;
    if (__builtin_return_address(0)!=image+(all?0x167fffd:0x167ff4c) ||
        !solo() || !d || !job || d->begin!=0 || d->tag!=1 || d->grain!=1 || d->mode!=2)
        return fn(d,job,a,b,source);
    P ptr=read<P>(job,8);
    P pool=all||!ptr?ptr:read<P>(ptr,0);
    AcquireSRWLockExclusive(&booking);
    auto* w=pool ? lane(pool,true) : nullptr;
    ReleaseSRWLockExclusive(&booking);
    if (!w) {
        ++investment.overlaps;
        return fn(d,job,a,b,source);
    }
    const int count=d->end;
    w->start=now();
    fn(d,job,a,b,source);
    w->assigned.save(investment,w->start,count,true);
    w->scored.save(first_score,w->start,count,false);
    w->valued.save(first_estimate,w->start,count,false);
    const Tick maps=w->ready.exchange(0), first=w->first_read.exchange(0);
    total_maps+=maps;
    total_rows+=w->rows.exchange(0);
    price_reads+=w->reads.exchange(0);
    if (first) {
        ++price_batches;
        sum_ready+=first-1;
        peak(max_ready,first-1);
        if (first-1==maps) ++all_ready;
    }
    w->pool=nullptr;
}
void WINAPI on_candidate(P pool,P context,P record,U flag,U mode) {
    auto* site=__builtin_return_address(0);
    const bool was=in_candidate;
    struct Restore { bool old; PoolWindow* before; ~Restore(){in_candidate=old; selected=before;} } restore{was,selected};
    in_candidate=(site==image+0x170c3af || site==image+0x170c47e ||
                  site==image+0x16bc7cd || site==image+0x16bc97e) && solo();
    selected=nullptr;
    if (in_candidate && pool) {
        if (auto* w=lane(pool,false)) {
            selected=w;
            w->assigned.use();
        } else ++unmatched_workers;
    }
    candidate(pool,context,record,flag,mode);
}
P WINAPI on_loop(P args,P country) {
    const auto ret=__builtin_return_address(0);
    LoopData* old=iteration;
    struct Restore { LoopData* p; ~Restore(){iteration=p;} } restore{old};
    iteration=nullptr;
    if (!in_candidate || (ret!=image+0x166b20a && ret!=image+0x166b244))
        return loop(args,country);
    LoopData data{};
    iteration=&data;
    data.start=now();
    P result=loop(args,country);
    if (ret==image+0x166b20a) ++domestic; else ++foreign;
    score_count+=data.scores;
    estimates+=data.estimates;
    peak(max_scores,data.scores);
    peak(max_estimates,data.estimates);
    if (data.first) { ++loop_windows; loop_wait+=data.first-data.start; }
    return result;
}
P WINAPI on_score(P out,U kind,P a,P b,P c,P d,P e,P f) {
    if (selected) {
        selected->scored.use();
        if (kind==1) selected->valued.use();
    }
    if (iteration && __builtin_return_address(0)==image+0x166b7ce) {
        if (!iteration->scores++) iteration->first=now();
        if (kind==1) ++iteration->estimates;
    }
    return score(out,kind,a,b,c,d,e,f);
}
void WINAPI update_state(P object,Byte flag) {
    if (solo()) state_prices.use();
    state_update(object,flag);
}
void WINAPI update_market(P object,Byte flag) {
    if (solo()) market_prices.use();
    market_update(object,flag);
}

template<std::size_t N>
bool matches(unsigned rva,const char(&s)[N]) {
    static_assert(N==25);
    return !std::memcmp(image+rva,s,24);
}

template<class Fn>
bool hook(unsigned rva, Fn fn, Fn& target) {
    return MH_CreateHook(image+rva,reinterpret_cast<void*>(fn),reinterpret_cast<void**>(&target))==MH_OK;
}
} // namespace

void begin_prices(bool market,int count) noexcept {
    if (audit) (market?market_prices:state_prices).enter(count);
}
void end_prices(bool market) noexcept {
    if (audit) (market?market_prices:state_prices).leave(-1);
}

bool prepare(Byte* base,bool test) {
    wchar_t option[8]{};
    if (!test || GetEnvironmentVariableW(L"V3PERF_SCOPE_STUDY",option,8)!=1) return true;
    audit=option[0]==L'4';
    fast_marks=option[0]==L'1'||option[0]==L'3';
    fast_ai=option[0]==L'2'||option[0]==L'3';
    image=base;
    LARGE_INTEGER f{};
    if (!QueryPerformanceFrequency(&f) || f.QuadPart<=0) return false;
    frequency=f.QuadPart;
    if (audit || fast_marks) {
        if (!matches(0x7977f0,"\x44\x89\x44\x24\x18\x89\x54\x24\x10\x48\x83\xec\x58\x48\x81\xc1\xc0\x07\x00\x00\xe8\x87\xbc\x06") || !matches(0x797852,"\xe8\x79\x5e\x07\x00\x0f\xb6\x44\x24\x68\x4c\x8d\x4c\x24\x68\x35\xc5\x9d\x1c\x81\x69\xc8\x93\x01") ||
            !matches(0x803490,"\x48\x89\x5c\x24\x18\x48\x89\x6c\x24\x20\x57\x41\x56\x41\x57\x48\x83\xec\x50\x65\x48\x8b\x04\x25") || !matches(0x80d6d0,"\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x20\x55\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\xd1\x48") ||
            !matches(0x80d794,"\x48\x89\x3a\xc6\x42\x08\x00\xe9\xb4\x01\x00\x00\x8b\x0f\xfe\xc0\x80\x7f\x3c\x00\x75\x37\x89\x4f") || !matches(0x80db90,"\x48\x89\x5c\x24\x10\x55\x56\x57\x48\x83\xec\x40\x48\x8b\xd9\x49\x63\xe8\x48\x63\x49\x14\x49\x8b") ||
            !matches(0x80dc46,"\x4c\x89\x1a\x48\x8b\xc7\xc6\x42\x08\x00\x48\x8b\x5c\x24\x68\x48\x83\xc4\x40\x5f\x5e\x5d\xc3\x88")) return false;
        local_table=reinterpret_cast<LocalTable>(base+0x803490);
        group_insert=reinterpret_cast<Insert>(base+0x80d6d0);
        id_insert=reinterpret_cast<Insert>(base+0x80db90);
        if (!hook(0x7977f0,register_node,enqueue)) return false;
    }
    if (audit || fast_ai) {
        if (!matches(0x735ba0,"\x48\x83\xec\x58\x48\x8b\x05\x75\x86\x50\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b") || !matches(0x7d6410,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x41\x54\x41\x55\x41\x56\x41\x57") ||
            !matches(0x7a24e0,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x41\x54\x41\x55\x41\x56\x41\x57") || !matches(0x728600,"\x83\x79\x08\xff\x0f\x95\xc0\xc3\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\x48\x89\x5c\x24\x08\x48\x89\x6c") ||
            !matches(0x67bfd0,"\x32\xc0\xc3\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\x48\x83\xec\x48\x48\x8b\xca\xe8") || !matches(0x167d367,"\x48\x8b\x03\x48\x8b\xcb\xff\x50\x08\x84\xc0\x74\x0a\x4c\x39\x7b\x28\x0f\x84\x3d\x01\x00\x00\x48") ||
            !matches(0x167d3b5,"\x49\x8b\x07\x49\x8b\xcf\xff\x10\x84\xc0\x0f\x84\xf6\x00\x00\x00\x4c\x3b\x7d\xd7\x0f\x84\xec\x00") || !matches(0x167d20c,"\x48\x8b\x83\x60\x0f\x00\x00\x48\x89\x45\xd7\xe8\xc4\x52\x12\xff\x48\x8b\x18\x48\x85\xdb\x75\x1f") ||
            !matches(0x167d243,"\x4c\x8b\xa3\x60\x0f\x00\x00\x48\x63\x83\x6c\x0f\x00\x00\x49\x8d\x04\xc4\x48\x89\x45\xe7\x4c\x3b") ||
            !matches(0x167d160,"\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x48\x8d\x6c\x24") || !matches(0x165d020,"\x48\x8b\xcf\xe8\x18\xf5\x01\x00\x48\x8d\x54\x24\x58\x48\x8b\xcf\xe8\x2b\x01\x02\x00\x48\x83\xc3") ||
            !matches(0x988fb0,"\x48\x83\xec\x58\x48\x8b\x05\xdd\x2d\x32\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b") || !matches(0x16a9ee0,"\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x0f\xb6\x02\x48\x8b\xf9\x44\x0f\xb6\x52\x02\x35\xc5\x9d")) return false;
        if (!hook(0x167d160,on_sync,sync_items)) return false;
    }
    if (audit) {
        if (!matches(0x148b700,"\x48\x89\x54\x24\x10\x57\x48\x83\xec\x50\x83\x79\x48\x00\x48\x8b\xf9\x75\x1f\x48\x85\xd2\x75\x1a") || !matches(0xc87390,"\x00\xe8\x6a\x43\x80\x00\x48\x8b\xd3\x48\x8d\x8d\xf0\x00\x00\x00\xe8\x5b\x43\x80\x00\x48\x8b\x07") ||
            !matches(0xc873c0,"\x48\x8b\x8d\x40\x02\x00\x00\x48\x89\x4d\xc8\x48\x63\x85\x4c\x02\x00\x00\x48\x8d\x04\xc1\x48\x89") || !matches(0xdbbba0,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x20\x57\x41\x56\x41\x57\x48\x83\xec\x20") ||
            !matches(0xc87780,"\x48\x8d\x95\x98\x01\x00\x00\x48\x8b\x85\x48\x04\x00\x00\x48\x8b\x08\xe8\x0a\x44\x13\x00\x48\x8b") ||
            !matches(0x16bc7b5,"\x24\x20\x41\xb9\x01\x00\x00\x00\x4f\x8b\x04\xd0\x48\x8b\x51\x08\x48\x8b\x09\xe8\xe3\x2e\xfc\xff") || !matches(0x16bc966,"\x01\x89\x44\x24\x20\x41\xb9\x01\x00\x00\x00\x48\x8b\x57\x10\x48\x8b\x4f\x08\xe8\x32\x2d\xfc\xff") ||
            !matches(0x170c397,"\x47\x28\x49\xc1\xe0\x04\x4c\x03\x00\x8b\x01\x48\x8b\x4f\x30\x89\x44\x24\x20\xe8\x01\x33\xf7\xff") || !matches(0x170c466,"\x8b\x00\x8b\x02\x48\x8b\x51\x08\x48\x8b\x09\x4f\x8b\x04\xd0\x89\x44\x24\x20\xe8\x32\x32\xf7\xff") ||
            !matches(0x167f6e0,"\x48\x8b\x47\x10\x4c\x8d\x97\x88\x00\x00\x00\x8b\x54\x24\x70\x4d\x8b\xce\x48\x89\x44\x24\x28\x44") || !matches(0x167ff90,"\xe7\x49\x8d\x85\x38\x02\x00\x00\x48\x89\x45\x97\x4c\x89\x6d\x9f\x48\x89\x55\xa7\x48\x89\x4d\xaf") ||
            !matches(0x167fd02,"\x48\x83\xc2\x08\x4c\x89\x6d\xff\x48\x89\x55\x07\x48\x8d\x4d\x6f\x48\x89\x4d\x0f\x41\x83\xf8\x02") ||
            !matches(0x7346e0,"\x40\x53\x48\x83\xec\x20\x83\x79\x08\xff\x48\x8b\xd9\x74\x3d\x48\x8b\x41\x50\x48\x8b\x40\x38\x48") ||
            !matches(0x167d160,"\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x48\x8d\x6c\x24") || !matches(0x165d020,"\x48\x8b\xcf\xe8\x18\xf5\x01\x00\x48\x8d\x54\x24\x58\x48\x8b\xcf\xe8\x2b\x01\x02\x00\x48\x83\xc3") ||
            !matches(0x167d284,"\x48\x89\x45\x77\x48\x89\x75\x7f\xe8\x4f\xcc\x02\x00\x48\x8b\x9f\x60\x04\x00\x00\x4c\x8b\xf8\x48") || !matches(0x167d2b0,"\x8b\x0b\x89\x4d\x77\x48\x8d\x4d\x77\xe8\xf2\xbc\x30\xff\x48\x39\x70\x18\x74\x6e\x48\x83\xc3\x04") ||
            !matches(0x988fb0,"\x48\x83\xec\x58\x48\x8b\x05\xdd\x2d\x32\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b") || !matches(0x16a9ee0,"\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x0f\xb6\x02\x48\x8b\xf9\x44\x0f\xb6\x52\x02\x35\xc5\x9d") ||
            !matches(0x167ff37,"\x8d\x45\xd7\x48\x89\x44\x24\x20\x48\x8d\x55\xef\x48\x8d\x4d\xb7\xe8\x04\xc7\x03\x00\x90\x48\x8b") || !matches(0x167ffe8,"\x8d\x45\xd7\x48\x89\x44\x24\x20\x48\x8d\x55\x97\x48\x8d\x4d\xb7\xe8\x03\xc8\x03\x00\x49\x8b\xcd") ||
            !matches(0x16bc650,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x81") || !matches(0x16bc800,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x81") ||
            !matches(0x167f6b0,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x56\x57\x41\x56\x48\x83\xec\x30\x49\x8b\xf8\x4c\x8b\xf2") || !matches(0x166b2d0,"\x48\x8b\xc4\x48\x89\x58\x08\x48\x89\x50\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d") ||
            !matches(0x164d390,"\x48\x89\x5c\x24\x08\x4c\x89\x4c\x24\x20\x4c\x89\x44\x24\x18\x89\x54\x24\x10\x55\x56\x57\x41\x54") || !matches(0x104ad50,"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x8b\xd9\x0f\xb6\xf2\x48\x83\xc1") ||
            !matches(0xdacc60,"\x40\x53\x55\x57\x48\x83\xec\x30\x48\x8b\xd9\x0f\xb6\xea\x48\x83\xc1\x08\xe8\xe9\x8a\x98\xff\x48")) return false;
        if (!hook(0x148b700,on_scale,scale) || !hook(0xdbbba0,on_value,value) ||
            !hook(0x7346e0,observe_mark,mark) ||
            !hook(0x988fb0,on_resolve,resolve) || !hook(0x16a9ee0,on_strategy,strategies) ||
            !hook(0x16bc650,on_dispatch<false>,filtered) || !hook(0x16bc800,on_dispatch<true>,full) ||
            !hook(0x167f6b0,on_candidate,candidate) || !hook(0x166b2d0,on_loop,loop) ||
            !hook(0x164d390,on_score,score) || !hook(0x104ad50,update_market,market_update) ||
            !hook(0xdacc60,update_state,state_update)) return false;
    }
    return true;
}

std::size_t summary(char* out,std::size_t cap) noexcept {
    if (!image || !out || !cap) return 0;
    std::size_t used=0;
    auto add=[&](const char* fmt, auto... fields) {
        const int n=std::snprintf(out+used,cap-used,fmt,fields...);
        if (n>0 && std::size_t(n)<cap-used) used+=std::size_t(n);
    };
    add("[scope_study] mode=%u direct=%llu group_hits=%llu incorrect=%llu proofs=%llu proof_errors=%llu\n",
        audit?4u:unsigned(fast_marks)+2u*unsigned(fast_ai),direct.load(),group_hits.load(),incorrect.load(),proofs.load(),proof_errors.load());
    if (!audit) return used;
    add("[scope_marks] calls=%llu dirty=%llu accepted=%llu already=%llu registrations=%llu duplicate=%llu\n",
        requests.load(),pre_dirty.load(),accepted.load(),repeated_marks.load(),registered.load(),duplicate.load());
    add("[scope_proof] neutral=%llu other=%llu denied=%llu/%llu/%llu/%llu/%llu/%llu/%llu\n",
        neutral_matches.load(),empty_missing.load(),refused[1].load(),refused[2].load(),refused[3].load(),
        refused[4].load(),refused[5].load(),refused[6].load(),refused[7].load());
    add("[scope_saved] pre_ids=%llu avoided_ids=%llu pre_types=%llu avoided_types=%llu neutral_method=%llx\n",
        pre_ids.load(),avoided_ids.load(),pre_types.load(),avoided_types.load(),neutral_method.load());
    add("[scope_ai] calls=%llu lookups=%llu repeat=%llu changed=%llu excess=%llu max=%llu "
        "types=%llu matches=%llu defaults=%llu empty=%llu pending=%llu stable=%llu method=%llx\n",
        countries.load(),queries.load(),repeat.load(),different.load(),excess.load(),max_lookups.load(),
        kinds.load(),present.load(),defaults.load(),empty.load(),pending.load(),synced.load(),live_method.load());
    for (auto* w:{&investment,&first_score,&first_estimate,&state_prices,&market_prices}) {
        const char* label=w==&investment?"dispatch":w==&first_score?"score":
            w==&first_estimate?"kind1":w==&state_prices?"states":"markets";
        add("[scope_%s] batches=%llu zero=%llu width=%llu max=%llu seen=%llu jobs=%llu "
            "mean_us=%.3f peak_us=%.3f ge100=%llu overlaps=%llu mismatch=%llu\n",
            label,w->n.load(),w->zero.load(),w->width.load(),w->widest.load(),w->seen.load(),
            w->total.load(),w->seen.load()?w->sum.load()*1e6/frequency/w->seen.load():0.0,
            w->slow.load()*1e6/frequency,w->late.load(),w->overlaps.load(),w->mismatch.load());
    }
    add("[scope_supply] groups=%llu rows=%llu reads=%llu batches=%llu ready_sum=%llu max_ready=%llu all=%llu unmatched=%llu\n",
        total_maps.load(),total_rows.load(),price_reads.load(),price_batches.load(),sum_ready.load(),max_ready.load(),
        all_ready.load(),unmatched_workers.load());
    add("[scope_country] domestic=%llu foreign=%llu scores=%llu max=%llu kind1=%llu max_kind1=%llu "
        "nonempty=%llu mean_us=%.3f\n",
        domestic.load(),foreign.load(),score_count.load(),max_scores.load(),estimates.load(),max_estimates.load(),
        loop_windows.load(),loop_windows.load()?loop_wait.load()*1e6/frequency/loop_windows.load():0.0);
    return used;
}
} // namespace v3::scope_study
