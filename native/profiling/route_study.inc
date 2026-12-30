// The route loop evaluates each side independently. Observe the two
// additions that become visible to 0xc8c210; leave every original call intact.
namespace routes {
using RouteFn=void*(WINAPI*)(void*,P);
using QuoteFn=I*(WINAPI*)(I*,P,P,Byte,P);
using PassFn=Byte(WINAPI*)(P);
RouteFn route{},a{},b{},c{};
QuoteFn price{};
PassFn valid{};
Timer totals[9];
A sampled{},eligible{},bypassed{},compared{},bad{},empty{},active_bits{},payloads{},untouched{},tables{};
A matching_handle{},same_context{},missing{},alias{};
thread_local bool observing{};
thread_local P bound{};
thread_local P context_maps{};
thread_local P previous{};
struct PairRows {
    Page* page{};
    U at{};
    P source{},good{};
    unsigned id{},dir{};
    I delta{};
};
thread_local PairRows* pending{};

bool take(P mr,P source,PairRows& pair){
    ++attempted[StateMerge];
    auto ctrl=device.load(std::memory_order_acquire);
    if(!ctrl || !mr || !source || read<unsigned>(mr,0x2c)!=1)return false;
    pair.dir=read<Byte>(mr,8);
    pair.good=read<P>(mr,0);
    pair.source=source;
    if(pair.dir>1 || !pair.good)return false;
    pair.id=read<unsigned>(pair.good,0x10);
    pair.delta=read<I>(mr,0x38);
    if(pair.id>=goods)return false;
    I raw[2]{};
    for(unsigned i=0;i<8;++i){
        auto map=source+i*80;
        if(read<int>(map,0x3c))return false;
        if(i%4==pair.dir && !market_delta_fast::map_lookup_checked(map,pair.id,goods,raw[i/4]))
            return false;
    }
    auto& p=ctrl->pages[StateMerge];
    if(!p.reserve(2,pair.at))return false;
    pair.page=&p;
    for(unsigned i=0;i<2;++i){
        const auto idx=(pair.at+i)&Page::mask;
        p.x[idx]=raw[i];p.y[idx]=pair.delta;
    }
    return true;
}
bool check(PairRows& pair,P replacement){
    if(!replacement || replacement==pair.source){++alias;return false;}
    auto& p=*pair.page;
    for(unsigned i=0;i<8;++i){
        const auto base=pair.source+80*i, update=replacement+80*i;
        if(read<int>(update,0x3c))return false;
        const bool edited=i%4==pair.dir;
        const unsigned pos=(pair.at+i/4)&Page::mask;
        for(unsigned word=0;word<2;++word){
            const U bits=read<U>(base,32+8*word);
            U mask=bits;
            if(edited && word==pair.id/64 && pair.delta){
                const U bit=U(1)<<(pair.id%64);
                if(U(p.x[pos])+U(pair.delta))mask|=bit;
                else mask&=~bit;
            }
            if(mask!=read<U>(update,32+8*word))return false;
            active_bits+=std::popcount(bits);
            for(U left=bits;left;left&=left-1){
                const auto id=word*64+std::countr_zero(left);
                if(edited && id==pair.id)continue;
                I x{},y{};
                if(!market_delta_fast::map_lookup_checked(base,id,goods,x) ||
                   !market_delta_fast::map_lookup_checked(update,id,goods,y) || x!=y)return false;
                ++untouched;
            }
        }
        if(edited && !market_delta_fast::map_lookup_checked(update,pair.id,goods,p.meta[pos].expected))
            return false;
        ++tables;
        if(!(read<U>(base,32)|read<U>(base,40)))++empty;
    }
    return true;
}
void* WINAPI evaluate_route(void* mr,P maps){
    const auto site=__builtin_return_address(0);
    if(!observing || bound || (site!=image+0xdaaa40 && site!=image+0xdaaaa1))
        return route(mr,maps);
    bound=static_cast<P>(mr);context_maps=maps;
    if(previous==maps)++same_context;
    previous=maps;
    const auto t=Service::now();
    auto result=route(mr,maps);
    totals[0].add(t);
    bound=nullptr;context_maps=nullptr;
    return result;
}
void* WINAPI phase_a(void* mr,P maps){
    if(!bound || mr!=bound || __builtin_return_address(0)!=image+0xda461c)return a(mr,maps);
    const auto t=Service::now();auto r=a(mr,maps);totals[1].add(t);return r;
}
void* WINAPI phase_b(void* mr,P maps){
    if(!bound || mr!=bound || __builtin_return_address(0)!=image+0xda4627)return b(mr,maps);
    PairRows x;
    const auto t=Service::now();
    if(maps==context_maps && take(bound,maps,x)){
        ++eligible;pending=&x;
    }else{++bypassed;++excluded[StateMerge];}
    totals[7].add(t);
    const auto start=Service::now();
    auto r=b(mr,maps);
    totals[2].add(start);
    if(x.page){x.page->cancel(x.at,2);++missing;}
    pending=nullptr;
    return r;
}
void* WINAPI phase_c(void* mr,P maps){
    if(!bound || mr!=bound)return c(mr,maps);
    const auto t=Service::now();auto r=c(mr,maps);totals[3].add(t);return r;
}
I* WINAPI compute(I* out,P owner,P good,Byte dir,P maps){
    const auto site=__builtin_return_address(0);
    if(!bound || (site!=image+0xda4790 && site!=image+0xda47f0))
        return price(out,owner,good,dir,maps);
    if(pending && pending->page){
        const auto t=Service::now();
        auto& x=*pending;
        if(owner && read<unsigned>(owner,8)==read<unsigned>(bound,0x28))++matching_handle;
        if(good==x.good && dir==x.dir && check(x,maps)){
            x.page->publish(x.at,2);
            ++compared;read_values[StateMerge]+=2;
        }else{
            x.page->cancel(x.at,2);++bad;++changed[StateMerge];
        }
        x.page=nullptr;
        totals[8].add(t);
    }
    const auto t=Service::now();auto r=price(out,owner,good,dir,maps);totals[4].add(t);return r;
}
Byte WINAPI accept(P mr){
    const auto site=__builtin_return_address(0);
    if(!observing || (site!=image+0xdaaa4a && site!=image+0xdaaab8))
        return valid(mr);
    const auto t=Service::now();auto r=valid(mr);totals[5].add(t,unsigned(r!=0));return r;
}
void* copy(void* dst,P src){
    const auto t=Service::now();auto r=clone(dst,src);totals[6].add(t);++payloads;return r;
}
// Same worker, same invocation only. Every observation calls the original
// lookup. An equal address says nothing about the next good's numeric value.
struct KeySeen { P owner,table; unsigned key; };
struct Visit {
    unsigned path;
    U calls{},again{},different{},samples{},sample_ticks{};
    KeySeen seen[128]{};
};
struct Profile { Timer t; A again{},different{},samples{},sample_ticks{}; };
Profile profile[2];
thread_local Visit* visit{};
Clear normalize[2]{};
LookupState pair_map{};
template<unsigned N> void WINAPI normalized(void* arg){
    if(!live() || visit)return normalize[N](arg);
    Visit local{N};
    visit=&local;
    const auto t=Service::now();
    normalize[N](arg);
    visit=nullptr;
    auto& dst=profile[N];
    dst.t.add(t,local.calls);
    dst.again+=local.again;dst.different+=local.different;
    dst.samples+=local.samples;dst.sample_ticks+=local.sample_ticks;
}
P WINAPI read_pair(P owner,unsigned key) {
    auto* v=visit;
    if(!v || __builtin_return_address(0)!=image+(v->path?0xdaa3c4:0xdaa037))return pair_map(owner,key);
    const bool sample=!(random_bits()&127);
    const auto t=sample?Service::now():0;
    auto result=pair_map(owner,key);
    if(sample){v->sample_ticks+=Service::now()-t;++v->samples;}
    ++v->calls;
    auto& slot=v->seen[((U(owner)>>5)^key^(key>>16))&127];
    if(slot.owner==owner && owner && slot.key==key){
        if(slot.table==result)++v->again;
        else ++v->different;
    }
    slot={owner,result,key};
    return result;
}
bool install(){
    static constexpr struct { unsigned rva; const char* code; } sites[]={
        {0xda4370,"\x48\x89\x5c\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x81\xec\x80\x00\x00\x00\x4c"},
        {0xda4030,"\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x48\x83\xec\x20\x80\x79\x08\x00"},
        {0xda4650,"\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x81\xec\xb0\x02\x00\x00\x48\x8b\xea"},
        {0xda48f0,"\x40\x55\x56\x57\x41\x54\x41\x55\x41\x56\x48\x83\xec\x38\x4c\x8b\xf1\x4c\x8b\xea\x48\x83\xc1\x28"},
        {0xc8c210,"\x48\x89\x5c\x24\x20\x48\x89\x54\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xec"},
        {0xda4250,"\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x83\x3d\x67\x16\x6c\x04\x00\x48\x8b\xf9\x48\x8b\x1d\x8d"},
        {0xdaaa3b,"\xe8\x30\x99\xff\xff\x48\x8d\x4c\x24\x30\xe8\x06\x98\xff\xff\x84\xc0\x74\x0c\x41\xb4\x01\x4c\x8b"},
        {0xdaaa9c,"\xe8\xcf\x98\xff\xff\x41\x80\xfc\x02\x74\x07\x4c\x39\x7c\x24\x48\x7e\x22\x48\x8d\x4c\x24\x30\xe8"},
        {0xda4617,"\xe8\x14\xfa\xff\xff\x49\x8b\xd7\x49\x8b\xce\xe8\x29\x00\x00\x00\x49\x8b\xd7\x49\x8b\xce\x48\x8b"},
        {0xda4647,"\xe9\xa4\x02\x00\x00\xcc\xcc\xcc\xcc\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48"},
        {0xda4689,"\xe8\xb2\x6f\xb7\xff\x48\x8d\x55\x50\x48\x8d\x8c\x24\x80\x00\x00\x00\xe8\xa1\x6f\xb7\xff\x48\x8d"},
        {0xda4712,"\xe8\x29\x6f\xb7\xff\x90\x0f\xb6\x4e\x08\x85\xc9\x74\x23\x83\xf9\x01\x75\x43\x4c\x8b\x46\x38\x48"},
        {0xda4734,"\xe8\x87\x65\x6e\x00\x48\x8d\x8c\x24\xc0\x01\x00\x00\xeb\x19\x4c\x8b\x46\x38\x48\x8b\x16\x48\x8d"},
        {0xda474f,"\xe8\x6c\x65\x6e\x00\x48\x8d\x8c\x24\x70\x01\x00\x00\x4c\x8b\x46\x38\x48\x8b\x16\xe8\x58\x65\x6e"},
        {0xda4763,"\xe8\x58\x65\x6e\x00\x0f\xb6\x5e\x08\x48\x8b\x3e\x48\x8d\x44\x24\x30\x48\x89\x44\x24\x20\x44\x0f"},
        {0xda478b,"\xe8\x80\x7a\xee\xff\x49\x8d\x4e\x18\x48\x8b\x84\x24\xd0\x02\x00\x00\x48\x89\x44\x24\x20\x44\x0f"},
        {0xda47eb,"\xe8\x20\x7a\xee\xff\x49\x8d\x4e\x18\x48\x8b\x84\x24\xd0\x02\x00\x00\x48\x89\x44\x24\x20\x44\x0f"},
        {0x148acc0,"\x4d\x85\xc0\x0f\x84\xc5\x00\x00\x00\x53\x57\x48\x83\xec\x28\x48\x8b\xf9\x4c\x89\x7c\x24\x20\x4c"},
    };
    static constexpr struct { unsigned rva;const char* code; } normalization[]={
        {0xdac550,"\x4c\x8b\x91\x88\x08\x00\x00\x4c\x8b\xc9\x4c\x63\x99\x94\x08\x00\x00\x0f\xb6\xc2\x35\xc5\x9d\x1c"},
        {0xda9f20,"\x40\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xe1\x48\x81\xec\xe8\x00\x00"},
        {0xdaa290,"\x40\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xe1\x48\x81\xec\xe8\x00\x00"},
        {0xdaa032,"\xe8\x19\x25\x00\x00\x48\x8b\xf0\x48\x8b\x4d\x6f\x4c\x63\x71\x10\x41\x8b\xce\xe8\x36\xf9\x6d\x00"},
        {0xdaa3bf,"\xe8\x8c\x21\x00\x00\x48\x8b\xf0\x48\x8b\x4d\x77\x4c\x63\x71\x10\x41\x8b\xce\xe8\xa9\xf5\x6d\x00"},
        {0xd37e70,"\x48\x83\xec\x28\x48\x8b\x41\x10\x48\x63\x10\x48\x8b\x41\x08\x48\x8b\x08\x8b\x04\x91\x48\x8d\x4c"},
        {0xd37ea0,"\x48\x83\xec\x28\x48\x8b\x41\x10\x48\x63\x10\x48\x8b\x41\x08\x48\x8b\x08\x8b\x04\x91\x48\x8d\x4c"},
    };
    for(auto s:normalization)if(std::memcmp(image+s.rva,s.code,24))return false;
    for(auto s:sites)if(std::memcmp(image+s.rva,s.code,24))return false;
    auto observe=[](unsigned i,auto fn,auto& orig){
        return MH_CreateHook(image+normalization[i].rva,reinterpret_cast<void*>(fn),
                             reinterpret_cast<void**>(&orig))==MH_OK;
    };
    if(!observe(0,read_pair,pair_map) || !observe(1,normalized<0>,normalize[0]) ||
       !observe(2,normalized<1>,normalize[1]))return false;
    auto hook=[](unsigned i,auto fn,auto& orig){
        return MH_CreateHook(image+sites[i].rva,reinterpret_cast<void*>(fn),
                             reinterpret_cast<void**>(&orig))==MH_OK;
    };
    return hook(0,evaluate_route,route) && hook(1,phase_a,a) && hook(2,phase_b,b) &&
           hook(3,phase_c,c) && hook(4,compute,price) && hook(5,accept,valid);
}
void dump(FILE* f){
    std::fprintf(f,"[routes.maps]\npath,invocations,ms,lookups,same,changed,samples,sample_ms\n");
    for(unsigned i=0;i<2;++i){
        auto& x=profile[i];
        std::fprintf(f,"%u,%llu,%.6f,%llu,%llu,%llu,%llu,%.6f\n",i,x.t.calls.load(),x.t.ticks.load()*1000./hz,
            x.t.objects.load(),x.again.load(),x.different.load(),x.samples.load(),x.sample_ticks.load()*1000./hz);
    }
    std::fprintf(f,"\n");
    std::fprintf(f,"[routes.counts]\nsampled=%llu eligible=%llu bypassed=%llu compared=%llu bad=%llu "
        "missing=%llu alias=%llu tables=%llu empty=%llu active_bits=%llu untouched=%llu copies=%llu "
        "matching_handle=%llu same_context=%llu\n\n",sampled.load(),eligible.load(),bypassed.load(),
        compared.load(),bad.load(),missing.load(),alias.load(),tables.load(),empty.load(),
        active_bits.load(),untouched.load(),payloads.load(),matching_handle.load(),same_context.load());
    std::fprintf(f,"[routes.regions]\nname,calls,ms\n");
    const char* labels[]={"route_da4370","a_da4030","b_da4650","c_da48f0","price_c8c210","gate_da4250",
                          "copies","emit","compare"};
    for(unsigned j=0;j<9;++j)
        std::fprintf(f,"%s,%llu,%.6f\n",labels[j],totals[j].calls.load(),totals[j].ticks.load()*1000./hz);
    std::fprintf(f,"\n");
}
} // namespace routes
