#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "trials.hpp"
#include "model.hpp"
#include "sites.hpp"
#include "../ai/action_runtime.hpp"
#include "../scheduling/features.hpp"
#include "../scheduling/session_reset.hpp"
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstring>

extern "C" {
void cpu_pop();void cpu_pop_end();void cpu_growth();void cpu_growth_end();
void cpu_factor_check();void cpu_factor_fast();void cpu_factor_end();
void cpu_lane();void cpu_masked();void cpu_plain();
void* v3_cpu_original[4]{};
void* v3_cpu_finish[4]{};
void* v3_cpu_resume[4]{};
void* cpu_empty_orig[2]{};
void* cpu_empty_next{};
unsigned char* cpu_mp{};
alignas(64) unsigned long long cpu_hits[128][8]{};
}

namespace v3::cpu_trials {
namespace {
using B=unsigned char;
using P=B*;
using A=std::atomic<U>;
struct Registers {U rax,rcx,rdx,r8,r9,r10,r11,rbx,rbp,rsi,rdi,r12,r13,r14,r15,sp;};
static_assert(sizeof(Registers)==128);
using Resolve=P(WINAPI*)(const unsigned*);
using Merge=U(WINAPI*)(P,P,P,P);
Merge merge[2]{};
P base{};
unsigned mask{};
bool audit{};
HANDLE output=INVALID_HANDLE_VALUE;
A fault{};
struct alignas(64) Counts {
    A pop{},lanes{},growth{},factor{},empty[2]{},fallback{};
};
Counts counts[128];
thread_local Counts* local{};
Counts& stats(){
    if(!local)local=&counts[(GetCurrentThreadId()>>2)%128];
    return *local;
}
bool live(U gen){
    return !__atomic_load_n(cpu_mp,__ATOMIC_ACQUIRE) &&
           gen==session_reset::generation() && !fault.load(std::memory_order_relaxed);
}
template<class T>T get(P p,std::ptrdiff_t n=0){return market_delta_fast::load_pod<T>(p+n);}
template<class T>void set(P p,T x){market_delta_fast::store_pod(p,x);}
template<unsigned K> U WINAPI observe_merge(P dst,P src,P context,P filter){
    U gen=session_reset::generation();
    if(!src || !context || !dst || !filter || !live(gen) || get<unsigned>(src,16) ||
       __builtin_return_address(0)!=base+(K?0x2b44386:0x2b4434e))return merge[K](dst,src,context,filter);
    auto counter=get<P>(context,8);
    if(!counter)return merge[K](dst,src,context,filter);
    unsigned original=get<unsigned>(counter),size=get<unsigned>(dst,16);
    auto first=get<P>(dst,8);
    U result=merge[K](dst,src,context,filter);
    if(live(gen)){
        if(get<unsigned>(counter)!=original || size!=get<unsigned>(dst,16) || get<P>(dst,8)!=first)
            fault=10+K;
        else ++stats().empty[K];
    }
    return result;
}

struct Check {
    U stack{},generation{},bits{},observed{};
    P dst{},pop{};
    unsigned n{};
    I answer[census::types]{},before[2]{},sizes[2]{};
    upstream::Change change{};
};
thread_local Check pending[3];

// Keep the original eligibility branch. The state denominator is produced
// immediately before traversal. Never carry it into another population.
bool classify(Registers& r,Check& check,U gen){
    P st=P(r.r14),pop=P(r.r12),defs=P(r.r13),v=P(r.rsi);
    if(!pop || !st || !v || !defs || r.r15 || r.rbx || r.rbp!=r.sp+0x49 ||
       get<P>(P(r.sp),0xa8)!=base+0xdcde1f || !r.rdi || r.rdi>census::types ||
       !get<P>(base,0x5cac5b8) || !get<P>(base,0x5c3fa90))return false;
    unsigned n=unsigned(r.rdi);
    if(n!=get<unsigned>(st,0x124) || n!=get<unsigned>(defs,0x8c) || n!=get<unsigned>(v,12))
        return false;
    auto list=get<P*>(defs,0x80);
    P src=get<P>(v),dst=get<P>(st,0x118),own=get<P>(pop,16);
    if(!src || !dst || !list || !own || (U(src)<U(dst)+8*n && U(dst)<U(src)+8*n))return false;
    unsigned a=get<unsigned>(pop,0x44),s=get<unsigned>(pop,0x40);
    auto job=reinterpret_cast<Resolve>(base+0x98bb30)(&a);
    auto state=reinterpret_cast<Resolve>(base+0x735760)(&s);
    if(!job || !state || state+0x1238!=st || get<unsigned>(state,8)!=s || !get<P>(job,0xf0))
        return false;
    auto definition=get<P>(get<P>(job,0xf0),0x168);
    if(!definition)return false;
    bool same_bit=get<B>(definition,0x40)&64;
    I cutoff=census::threshold(get<I>(job,0x138),get<I>(state,0x12c8),get<I>(own,0x80));
    U bits=0;
    for(unsigned j=0;j<n;j++){
        if(!list[j])return false;
        if(census::allowed(own==list[j],same_bit,cutoff,get<I>(list[j],0x80)))bits|=U(1)<<j;
    }
    if(!live(gen))return false;
    if(audit){
        check.dst=dst;check.n=n;check.bits=bits;check.observed=0;
        for(unsigned j=0;j<n;j++)check.answer[j]=plus(get<I>(dst,j*8),
            (bits>>j)&1?census::round_100k(get<I>(src,j*8)):0);
    }else{
        while(bits){
            unsigned j=unsigned(std::countr_zero(bits));bits&=bits-1;
            auto raw=get<I>(src,8*j);
            if(nonzero(raw))set(dst+8*j,plus(get<I>(dst,8*j),census::round_100k(raw)));
        }
        r.rbx=8*n;r.r15=n;r.rdi=get<U>(P(r.rbp),7);
    }
    stats().lanes+=n;
    return true;
}
bool growth(Registers& r,Check& z,U gen){
    auto block=P(r.rbp),pop=P(r.rax),sp=P(r.sp);
    if(!pop || !block || r.r12!=U(F) || r.rsi!=0xffffffff || get<U>(sp,0xc0)!=r.r13 ||
       U(F)-r.r15!=r.r13)return false;
    upstream::GrowthInput g{get<I>(pop),get<I>(pop,8),get<I>(sp,64),get<I>(sp,72),
        get<I>(sp,48),get<I>(sp,56),I(r.r15),I(r.r13),I(r.rdi),I(r.rbx)};
    z.change=cpu_trials::grow(g);
    z.before[0]=get<I>(block,56);z.before[1]=get<I>(block,64);
    z.sizes[0]=g.p0;z.sizes[1]=g.p1;
    if(!live(gen) || std::memcmp(pop,z.sizes,16))return false;
    z.pop=pop;z.dst=block;
    if(!audit){
        set(block+56,plus(z.before[0],z.change.da));set(block+64,plus(z.before[1],z.change.db));
        std::memcpy(block+16,&z.change,32);
    }
    return true;
}
bool verify(unsigned i,const Registers& r,const Check& z){
    if(i==0)return z.observed==z.bits && !std::memcmp(z.dst,z.answer,8*z.n);
    if(i==2)return I(r.rdx)==z.answer[0];
    return !std::memcmp(z.pop,z.sizes,16) && !std::memcmp(z.dst+16,&z.change,32) &&
        get<I>(z.dst,56)==plus(z.before[0],z.change.da) && get<I>(z.dst,64)==plus(z.before[1],z.change.db);
}
} // namespace

extern "C" int v3_cpu_boundary(unsigned i,Registers* p,unsigned after) noexcept{
    auto& r=*p;
    if(i==3){
        if(pending[0].stack==r.sp && r.r15<census::types)pending[0].observed|=U(1)<<r.r15;
        return 0;
    }
    auto& z=pending[i];
    auto& counter=i==0?stats().pop:i==1?stats().growth:stats().factor;
    if(after){
        if(z.stack!=r.sp)return 0;
        z.stack=0;
        if(live(z.generation)){
            if(!verify(i,r,z))fault=20+i;
            else ++counter;
        }
        return 0;
    }
    U gen=session_reset::generation();
    if(z.stack || !live(gen))return 0;
    bool ok=i==0?classify(r,z,gen):i==1?growth(r,z,gen):
        product(get<I>(P(r.rbp),-128),plus(get<I>(P(r.rbp),368),get<I>(P(r.rbp),384)),z.answer[0]);
    if(!ok){++stats().fallback;return 0;}
    if(audit){z.stack=r.sp;z.generation=gen;return 0;}
    ++counter;return 1;
}

bool prepare(P image,std::uint64_t mode,bool record) noexcept{
    wchar_t arg[8]{};
    auto size=GetEnvironmentVariableW(L"V3PERF_CPU_TRIAL",arg,8);
    if(!size)return true;
    if(!record || mode!=feature::player || size>2)return false;
    for(unsigned i=0;i<size;i++){
        if(arg[i]<L'0' || arg[i]>L'9')return false;
        mask=10*mask+unsigned(arg[i]-L'0');
    }
    if(mask>All || !mask)return false;
    audit=GetEnvironmentVariableW(L"V3PERF_CPU_CHECK",arg,8)!=0;
    base=image;cpu_mp=image+0x5c9d578;
    for(auto& s:sites)if(std::memcmp(base+s.offset,s.code,24))return false;
    auto hook=[&](unsigned off,auto fn,auto& prev){
        return MH_CreateHook(base+off,reinterpret_cast<void*>(fn),reinterpret_cast<void**>(&prev))==MH_OK;
    };
    auto pair=[&](unsigned i,unsigned a,unsigned z,auto start,auto end){
        v3_cpu_resume[i]=base+z;
        return hook(a,start,v3_cpu_original[i]) && (!audit || hook(z,end,v3_cpu_finish[i]));
    };
    if((mask&AI) && !action_batch::prepare(image,mode,record))return false;
    if(mask&Mod){
        cpu_empty_next=image+0x2b44386;
        if(audit){
            if(!hook(0x2b4be90,observe_merge<0>,merge[0]) ||
               !hook(0x2b4c0e0,observe_merge<1>,merge[1]))return false;
        }else if(!hook(0x2b44349,cpu_masked,cpu_empty_orig[0]) ||
                 !hook(0x2b44381,cpu_plain,cpu_empty_orig[1]))return false;
    }
    if((mask&Population) && (!pair(0,0xe95f60,0xe95fcf,cpu_pop,cpu_pop_end) ||
        (audit && !hook(0xe95fb4,cpu_lane,v3_cpu_original[3]))))return false;
    if((mask&Growth) && !pair(1,0xe7cebe,0xe7d803,cpu_growth,cpu_growth_end))return false;
    if((mask&Consumption) && !pair(2,0xe714aa,0xe71547,audit?cpu_factor_check:cpu_factor_fast,
                                   cpu_factor_end))return false;
    wchar_t path[32768]{};
    const auto n=GetEnvironmentVariableW(L"V3PERF_TEST_TRACE",path,32768);
    if(!n || n>32755)return false;
    std::memcpy(path+n,L".cpu",sizeof(L".cpu"));
    output=CreateFileW(path,GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    return output!=INVALID_HANDLE_VALUE;
}

void report() noexcept{
    if(output==INVALID_HANDLE_VALUE)return;
    U values[7]{};
    for(unsigned j=0;j<128;j++){
        auto& c=counts[j];
        values[0]+=c.empty[0].load()+__atomic_load_n(cpu_hits[j],__ATOMIC_RELAXED);
        values[1]+=c.empty[1].load()+__atomic_load_n(cpu_hits[j]+1,__ATOMIC_RELAXED);
        values[2]+=c.pop.load();values[3]+=c.lanes.load();values[4]+=c.growth.load();
        values[5]+=c.factor.load()+__atomic_load_n(cpu_hits[j]+2,__ATOMIC_RELAXED);
        values[6]+=c.fallback.load();
    }
    char line[2048];
    int n=std::snprintf(line,sizeof(line),
        "ms=%llu pid=%lu mask=%u audit=%u fault=%llu masked=%llu plain=%llu pop=%llu "
        "lanes=%llu growth=%llu factor=%llu refused=%llu\n",GetTickCount64(),GetCurrentProcessId(),
        mask,unsigned(audit),fault.load(),values[0],values[1],values[2],values[3],values[4],values[5],values[6]);
    if(n<=0 || unsigned(n)>=sizeof(line))return;
    if(mask&AI)n+=int(action_batch::summary(line+n,sizeof(line)-n));
    if(unsigned(n)>=sizeof(line))return;
    DWORD written{};
    if(!WriteFile(output,line,n,&written,nullptr) || written!=unsigned(n))fault=30;
}
} // namespace v3::cpu_trials
