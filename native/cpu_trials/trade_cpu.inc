// Included in upstream state_trades_fast.cpp, next to the existing P1 hook.
namespace trial {
using namespace v3::trade_cpu;
using Byte=unsigned char;
using Work=void(WINAPI*)(void*);
using Resolve=P(WINAPI*)(P,unsigned);
using Goods=P*(WINAPI*)();
Work orig_work{},orig_normal[2]{};
Resolve orig_pair{};
CalcTradeBaseFn orig_price{};
unsigned bits{};
wchar_t path[32768]{};
struct Counts {
    std::atomic<unsigned long long> empty{},empty_fb{},empty_active{},empty_checked{},
        factor{},factor_fb{},factor_cold{},pair{},pair_fb{},bad{};
} totals;
struct Job {
    EmptyView view;
    Modifier mod;
    U gen{};
    P manager{},pending_good{};
    void* pending_state{};
    bool inside{},poison{},saw{};
    unsigned empty_hits{},empty_fb{},empty_checked{},factor_hits{},factor_fb{},factor_cold{};
};
struct Range {
    Pairs hints;
    U gen{};
    unsigned kind{},hits{},fallbacks{};
    bool poison{};
};
thread_local Job* job{};
thread_local Range* range{};
inline bool valid(U gen) {
    return role()==0 && gen==session_reset::generation();
}
inline bool checked(){return (bits&trade_cpu::audit)!=0;}
void WINAPI process(void* p) {
    if(!p || job || role()!=0 || totals.bad.load(std::memory_order_relaxed)){
        if(job)job->poison=true;
        return orig_work(p);
    }
    Job local;local.gen=session_reset::generation();job=&local;
    orig_work(p);
    job=nullptr;
    totals.empty+=local.empty_hits;totals.empty_fb+=local.empty_fb;
    totals.empty_checked+=local.empty_checked;totals.empty_active+=unsigned(local.empty_hits!=0);
    totals.factor+=local.factor_hits;totals.factor_cold+=local.factor_cold;totals.factor_fb+=local.factor_fb;
}
template<unsigned K> void WINAPI normalize(void* p){
    if(!p || range || role()!=0 || totals.bad.load(std::memory_order_relaxed)){
        if(range)range->poison=true;
        return orig_normal[K](p);
    }
    Range r;r.kind=K;r.gen=session_reset::generation();range=&r;
    orig_normal[K](p);
    range=nullptr;
    totals.pair+=r.hits;totals.pair_fb+=r.fallbacks;
}
P WINAPI resolve(P owner,unsigned key){
    auto* r=range;
    if(!r || r->poison || !owner || __builtin_return_address(0)!=image+(r->kind?0xdaa3c4:0xdaa037))
        return orig_pair(owner,key);
    if(!valid(r->gen)){r->poison=true;return orig_pair(owner,key);}
    const auto hint=r->hints.lookup(owner,key);
    if(hint && !checked()){++r->hits;return hint;}
    const auto answer=orig_pair(owner,key);
    if(hint){
        if(hint!=answer){r->poison=true;++totals.bad;}
        else ++r->hits;
    }else{
        ++r->fallbacks;
        if(answer && answer!=get<P>(image,0x5ca8288))r->hints.remember(owner,key,answer);
    }
    return answer;
}

I* cost_request(const void* st,I* out,const void* item) {
    auto& j=*job;
    if(!st || !out || !item || j.poison || !valid(j.gen)) {
        j.poison=true;
        return orig_dd6260(st,out,item);
    }
    const P state=static_cast<P>(st),good=static_cast<P>(item);
    const auto holder=get<P>(state,0x1928);
    I value{};bool hit{};
    if(!j.mod.read(holder,get<std::uint16_t>(image,0x543a3f4),get<I>(image,0x46b3a70),value,hit)){
        ++j.factor_fb;
        return orig_dd6260(st,out,item);
    }
    const I answer=trade_cpu::cost(get<I>(good,0x50),value,get<I>(image,0x5c45578));
    if(hit)++j.factor_hits;else ++j.factor_cold;
    if(checked() || !hit){
        auto* native=orig_dd6260(st,out,item);
        if(native!=out || *out!=answer){++totals.bad;j.poison=true;}
        return native;
    }
    *out=answer;
    return out;
}

// Observe the exact input presented to the original price calculation.
// The audit never evaluates a candidate twice and never publishes its own result.
I* WINAPI price(I* out,void* state,const void* good,Byte side,const void* maps) {
    auto* j=job;
    if(j && j->inside && !j->saw && j->pending_good==good && j->pending_state==state){
        if(!valid(j->gen) || side!=j->view.side || !j->view.equal(static_cast<P>(maps))){
            j->poison=true;++totals.bad;
        }else{ j->saw=true;++j->empty_checked; }
    }
    return orig_price(out,state,good,side,maps);
}

bool try_empty(B* rec,B* maps,void* state,P good,unsigned side,I delta,int id) {
    Job& j=*job;
    if(j.poison || j.inside || !valid(j.gen) || id<0 || side>1 || !delta ||
       get<unsigned>(static_cast<P>(state),8)!=get<unsigned>(rec,kTradeRecStateHandleOff))return false;
    if(!j.manager){
        auto slot=reinterpret_cast<Goods>(image+0x7d0400)();
        if(!slot || !*slot)return false;
        j.manager=*slot;
    }
    auto n=get<unsigned>(j.manager,0x8c);
    auto defs=get<P const*>(j.manager,0x80);
    if(!defs || unsigned(id)>=n || n>max_goods || defs[id]!=good || get<int>(j.manager,0xf08) ||
       !j.view.build(maps,unsigned(id),side,delta,n)){
        ++j.empty_fb;
        return false;
    }
    ++j.empty_hits;
    j.inside=true;
    if(checked()){
        j.pending_good=good;j.pending_state=state;j.saw=false;
        orig_da4650(rec,maps);
        if(!j.saw || get<I>(rec,kTradeRecOutScoreOff)!=
            market_delta_fast::fixed_mul_100k(get<I>(rec,kTradeRecOutVolumeOff),delta)){
            ++totals.bad;j.poison=true;
        }
        j.pending_good=nullptr;j.pending_state=nullptr;
    }else{
        I tmp=0;
        fn_c8c210(&tmp,state,good,Byte(side),j.view.data);
        fn_dafb90(static_cast<B*>(state)+kStateP18Off,&tmp,good,Byte(side),tmp);
        set(rec,kTradeRecOutVolumeOff,tmp);
        set(rec,kTradeRecOutScoreOff,market_delta_fast::fixed_mul_100k(tmp,delta));
    }
    j.inside=false;
    return true;
}

bool install(Byte* base,bool player) {
    char spec[5]{};
    auto size=GetEnvironmentVariableA("V3PERF_TRADE_CPU",spec,5);
    if(!size || !player)return true;
    if(size>=5)return false;
    unsigned val=0;
    for(unsigned i=0;i<size;++i){
        if(spec[i]<'0' || spec[i]>'9')return false;
        val=10*val+unsigned(spec[i]-'0');
    }
    if(val>15 || val==8 || !base || base!=image)return false;
    auto len=GetEnvironmentVariableW(L"V3PERF_TEST_TRACE",path,32768);
    if(!len || len>=32760)return false;
    std::memcpy(path+len,L".trade",sizeof(L".trade"));
    bits=val;
    if(!bits)return true;
    static constexpr struct {unsigned rva;const char* bytes;} signs[]={
        {0xdaa720,"\x40\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\xc8\xfd\xff\xff\x48\x81\xec"},
        {0xda9f20,"\x40\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xe1\x48\x81\xec\xe8\x00\x00"},
        {0xdaa290,"\x40\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xe1\x48\x81\xec\xe8\x00\x00"},
        {0xdac550,"\x4c\x8b\x91\x88\x08\x00\x00\x4c\x8b\xc9\x4c\x63\x99\x94\x08\x00\x00\x0f\xb6\xc2\x35\xc5\x9d\x1c"},
        {0xc8c210,"\x48\x89\x5c\x24\x20\x48\x89\x54\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xec"},
        {0xdaa3bf,"\xe8\x8c\x21\x00\x00\x48\x8b\xf0\x48\x8b\x4d\x77\x4c\x63\x71\x10\x41\x8b\xce\xe8\xa9\xf5\x6d\x00"},
        {0xdaa032,"\xe8\x19\x25\x00\x00\x48\x8b\xf0\x48\x8b\x4d\x6f\x4c\x63\x71\x10\x41\x8b\xce\xe8\x36\xf9\x6d\x00"},
        {0xdd6260,"\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x20\x48\x8b\x89\x28\x19\x00\x00\x48\x8b\xfa\x49\x8b\x58\x50"},
        {0xdd6334,"\x48\x8b\x05\x3d\xf2\xe6\x04\x48\x8b\x5c\x24\x38\x48\x3b\xc2\x48\x0f\x4c\xc2\x48\x89\x07\x48\x8b"},
        {0xda43a7,"\xe8\xb4\x1e\x03\x00\x4c\x8b\x00\x4d\x89\x46\x38\x49\x8b\x06\x48\x63\x58\x10\x8b\xcb\x41\x80\x7e"},
        {0xdaae63,"\xe8\xf8\xb3\x02\x00\x4c\x8b\x10\x4d\x85\xd2\x75\x08\x49\x8b\xdf\xe9\xc5\x00\x00\x00\x48\xb8\xa3"},
        {0xda4622,"\xe8\x29\x00\x00\x00\x49\x8b\xd7\x49\x8b\xce\x48\x8b\x9c\x24\xc8\x00\x00\x00\x48\x81\xc4\x80\x00"},
        {0xda478b,"\xe8\x80\x7a\xee\xff\x49\x8d\x4e\x18\x48\x8b\x84\x24\xd0\x02\x00\x00\x48\x89\x44\x24\x20\x44\x0f"},
        {0xda4650,"\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x81\xec\xb0\x02\x00\x00\x48\x8b\xea"},
        {0xd37d50,"\x48\x8b\x41\x10\x48\x63\x10\x48\x8b\x41\x08\x48\x8b\x08\x48\x8b\x0c\xd1\x48\x83\xc1\x18\xe9\xb5"},
        {0x7d0400,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x41\x54\x41\x55\x41\x56\x41\x57"},
        {0x850830,"\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x4c\x8b\x59\x08\x4c\x8b\xd1\x48\x63\x59\x14\x48\x8b\xfa"},
        {0xd37e70,"\x48\x83\xec\x28\x48\x8b\x41\x10\x48\x63\x10\x48\x8b\x41\x08\x48\x8b\x08\x8b\x04\x91\x48\x8d\x4c"},
        {0xd37ea0,"\x48\x83\xec\x28\x48\x8b\x41\x10\x48\x63\x10\x48\x8b\x41\x08\x48\x8b\x08\x8b\x04\x91\x48\x8d\x4c"},
        {0xda4734,"\xe8\x87\x65\x6e\x00\x48\x8d\x8c\x24\xc0\x01\x00\x00\xeb\x19\x4c\x8b\x46\x38\x48\x8b\x16\x48\x8d"},
        {0xda4763,"\xe8\x58\x65\x6e\x00\x0f\xb6\x5e\x08\x48\x8b\x3e\x48\x8d\x44\x24\x30\x48\x89\x44\x24\x20\x44\x0f"},
        {0x148acc0,"\x4d\x85\xc0\x0f\x84\xc5\x00\x00\x00\x53\x57\x48\x83\xec\x28\x48\x8b\xf9\x4c\x89\x7c\x24\x20\x4c"},
        {0x8a2b40,"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x8b\xd9\x48\x8d\x35\x5f\xb0\xe0"},
        {0xda474f,"\xe8\x6c\x65\x6e\x00\x48\x8d\x8c\x24\x70\x01\x00\x00\x4c\x8b\x46\x38\x48\x8b\x16\xe8\x58\x65\x6e"},
    };
    for(auto s:signs)if(std::memcmp(base+s.rva,s.bytes,24))return false;
    auto hook=[&](unsigned i,auto fn,auto& original){
        return MH_CreateHook(base+signs[i].rva,reinterpret_cast<void*>(fn),
                             reinterpret_cast<void**>(&original))==MH_OK;
    };
    if((bits&trade_cpu::empty) && (!orig_da4650 || !fn_c8c210 || !fn_735760 || !fn_dafb90 ||
       (checked() && !hook(4,price,orig_price))))return false;
    if((bits&(trade_cpu::empty|trade_cpu::factor)) && !hook(0,process,orig_work))return false;
    if((bits&trade_cpu::pair) && (!hook(1,normalize<0>,orig_normal[0]) ||
       !hook(2,normalize<1>,orig_normal[1]) || !hook(3,resolve,orig_pair)))return false;
    return true;
}
void report() {
    if(!path[0])return;
    auto* f=_wfopen(path,L"a");if(!f)return;
    auto& t=totals;
    std::fprintf(f,"pid=%lu mask=%u empty=%llu empty_fb=%llu empty_active=%llu empty_checked=%llu "
        "factor=%llu factor_cold=%llu factor_fb=%llu pair=%llu pair_fb=%llu bad=%llu\n",
        GetCurrentProcessId(),bits,t.empty.load(),t.empty_fb.load(),t.empty_active.load(),t.empty_checked.load(),
        t.factor.load(),t.factor_cold.load(),t.factor_fb.load(),t.pair.load(),t.pair_fb.load(),t.bad.load());
    std::fclose(f);
}
} // namespace trial
