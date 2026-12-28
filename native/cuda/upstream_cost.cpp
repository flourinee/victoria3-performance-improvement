// Driver-side latency breakdown. Uses the production packet and worker kernels.
// No game data, objects or game process required.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "upstream_driver.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>

using namespace v3::upstream;
namespace {
Device gpu;
Packet p;
Output out,reference;
First tmp[max_words];
volatile I observed;
void check(bool ok){
    if(!ok){std::fprintf(stderr,"CUDA/validation error %d\n",gpu.d.error);std::abort();}
}
template<class F>
double time_us(F f,unsigned repeats){
    using Clock=std::chrono::steady_clock;
    const auto begin=Clock::now();
    for(unsigned i=0;i<repeats;++i)f();
    return std::chrono::duration<double,std::micro>(Clock::now()-begin).count()/repeats;
}
enum Case { CpuOnly, H2D, D2H, Transfers, Compute, RoundTrip, Grouped, Mapped, CaseCount };
struct Row { Packet p; Output out; };
alignas(4096) Row pending[max_group];
void wave_cost(bool force_copy){
    Group map;
    check(map.init(gpu.d,pending,sizeof pending,force_copy));
    Work items{};
    for(unsigned i=0;i<max_group;i++){
        auto& a=pending[i];
        a.p.s={Stats,2,72,0};
        for(unsigned j=0;j<144;j++)a.p.x[j]=i*7+j;
        items.parts[i]={&a.p,&a.out,72};
    }
    for(unsigned size:{1u,4u,8u,16u,24u}){
        std::array<double,11> v[2]{};
        for(unsigned i=0;i<12;i++)check(map.submit(gpu.d,items,size,false));
        for(unsigned j=0;j<11;j++)for(unsigned k=0;k<2;k++){
            unsigned q=k^(j&1);
            v[q][j]=time_us([&]{check(map.submit(gpu.d,items,size,q!=0));},128);
        }
        for(unsigned i=0;i<size;i++)
            for(unsigned j=0;j<72;j++)check(pending[i].out.y[j]==I(14*i+2*j+72));
        for(auto& a:v)std::sort(a.begin(),a.end());
        std::printf("group_%s,%u,%.4f,%.4f,%.4f\n",map.mapped?"mapped":"copy",size,
                    v[0][5],v[1][5],v[0][5]/size);
    }
}
void bench(const char* name,Shape shape){
    p.s=shape;
    check(valid(p) || shape.kind==Navy);
    for(unsigned i=0;i<shape.words();i++)p.x[i]=I(i%51+1)*103;
    if(shape.kind==Navy){
        for(unsigned i=0;i<shape.rows;i++)
            p.x[1+shape.cols*2+3*i]=I(i%shape.keys);
    }
    check(cpu(p,tmp,reference));
    for(unsigned j=0;j<32;++j)check(gpu.run(p,out));
    check(!std::memcmp(reference.y,out.y,gpu.received));
    auto& d=gpu.d;
    void* args[]={&gpu.input,&gpu.basis,&gpu.states,&gpu.output};
    auto sync=[&]{check(d.ok(d.p_cuStreamSynchronize(d.stream)));};
    auto send=[&]{check(d.ok(d.p_cuMemcpyHtoDAsync(gpu.input,gpu.upload,gpu.sent,d.stream)));};
    auto receive=[&]{check(d.ok(d.p_cuMemcpyDtoHAsync(gpu.download,gpu.output,gpu.received,d.stream)));};
    auto compute=[&](void** params){
        if(shape.kind==Navy)
            check(d.ok(d.p_cuLaunchKernel(gpu.build,(shape.cols*shape.keys+127)/128,
                                         1,1,128,1,1,0,d.stream,params,nullptr)));
        check(d.ok(d.p_cuLaunchKernel(gpu.compute,(shape.jobs()+127)/128,
                                    1,1,128,1,1,0,d.stream,params,nullptr)));
    };
    CUdeviceptr mapped_in{},mapped_out{};
    decltype(&cuMemHostGetDevicePointer) map_host{};
    auto address=GetProcAddress(d.dll,"cuMemHostGetDevicePointer_v2");
    std::memcpy(&map_host,&address,sizeof(address));
    bool mapped=map_host && map_host(&mapped_in,gpu.upload,0)==CUDA_SUCCESS &&
                map_host(&mapped_out,gpu.download,0)==CUDA_SUCCESS;
    void* direct[]={&mapped_in,&gpu.basis,&gpu.states,&mapped_out};
    auto zero_copy=[&]{
        // Identical already packed inputs. Warm modifier entries are kept
        // resident, just as for the kernel-only measurements.
        compute(direct);
        sync();
    };
    if(mapped){
        std::memset(gpu.download,0x5a,gpu.received);
        zero_copy();
        check(!std::memcmp(reference.y,gpu.download,gpu.received));
    }
    constexpr unsigned rounds=11,block=64;
    const unsigned repeats=shape.words()>4096?64:256;
    std::array<double,rounds> samples[CaseCount]{};
    for(unsigned r=0;r<rounds;++r){
        // Shift the order to reduce sensitivity to cold clocks.
        for(unsigned j=0;j<CaseCount;++j){
            const unsigned k=(j+r)%CaseCount;
            auto& v=samples[k][r];
            switch(k){
            case CpuOnly:v=time_us([&]{
                check(cpu(p,tmp,out));observed=out.y[0];
                __asm__ volatile("" : : "g"(&out) : "memory");
            },repeats);break;
            case H2D:v=time_us([&]{send();sync();},repeats);break;
            case D2H:v=time_us([&]{receive();sync();},repeats);break;
            case Transfers:v=time_us([&]{send();receive();sync();},repeats);break;
            case Compute:v=time_us([&]{compute(args);sync();},repeats);break;
            case RoundTrip:v=time_us([&]{check(gpu.run(p,out));},repeats);break;
            case Grouped:v=time_us([&]{
                for(unsigned b=0;b<block;b++){send();compute(args);receive();}
                sync();
            },repeats/block)/block;break;
            case Mapped:v=mapped ? time_us(zero_copy,repeats) : -1.0;break;
            }
        }
    }
    check(!std::memcmp(reference.y,gpu.download,gpu.received));
    std::printf("%s,%llu,%llu",name,gpu.sent,gpu.received);
    for(auto& a:samples){
        std::sort(a.begin(),a.end());std::printf(",%.4f",a[rounds/2]);
    }
    std::puts("");
}
}
int main(){
    check(gpu.init());
    std::puts("shape,h2d_bytes,d2h_bytes,cpu_us,h2d_sync_us,d2h_sync_us,both_sync_us,kernel_sync_us,full_us,group64_us,mapped_sync_us");
    bench("market_4x15",{Market,4,15,0});
    bench("navy_3x2",{Navy,3,2,2});
    for(unsigned n:{2u,5u,17u,65u,129u,257u}){
        char label[32];std::snprintf(label,sizeof label,"stats_%ux72",n);
        bench(label,{Stats,n,72,0});
    }
    bench("world_302x108",{World,302,108,0});
    bench("growth_128",{Growth,128,0,0});
    bench("modifier_128_warm",{Modifier,128,0,0});
    std::puts("backend,requests,one_wave_us,one_wave_with_query_us,per_request_us");
    wave_cost(false);
    wave_cost(true);
}
