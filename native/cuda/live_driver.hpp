#pragma once
#include <windows.h>
#include <cuda.h>
#include "live_basis.hpp"
#include "pop_jobs.hpp"
#include "live_ptx.inc"

namespace v3::cuda_market::live {
// Resolve the installed CUDA driver only in the optional worker. No CUDA
// runtime dependency, JIT or device synchronization on simulation threads.
struct Driver {
    HMODULE dll{};
    CUdevice device{};
    CUcontext ctx{};
    CUmodule module{};
    CUfunction function{}, compact{}, population{};
    PacketHeader* packed{};
    Totals* totals{};
    size_t upload{}, download{};
    CUstream stream{};
    CUdeviceptr keys{}, outputs{};
    Key* host{};
    Basis* results{};
    int error{};
    static constexpr unsigned capacity=256;

#define V3_CUDA_SYMBOLS(X) \
    X(cuInit) X(cuDeviceGet) X(cuDevicePrimaryCtxRetain) X(cuCtxSetCurrent) \
    X(cuModuleLoadData) X(cuModuleGetFunction) X(cuStreamCreate) X(cuMemAlloc) \
    X(cuMemAllocHost) X(cuMemcpyHtoDAsync) X(cuLaunchKernel) X(cuMemcpyDtoHAsync) \
    X(cuStreamSynchronize) X(cuStreamDestroy) X(cuMemFreeHost) X(cuMemFree) \
    X(cuModuleUnload) X(cuDevicePrimaryCtxRelease)
#define V3_DECLARE(fn) decltype(&::fn) p_##fn{};
    V3_CUDA_SYMBOLS(V3_DECLARE)
#undef V3_DECLARE
    Driver()=default;
    Driver(const Driver&)=delete;
    Driver& operator=(const Driver&)=delete;
    bool ok(CUresult code) noexcept { error=int(code); return code==CUDA_SUCCESS; }
    bool init(int ordinal) noexcept {
        error=-1;
        dll=LoadLibraryExW(L"nvcuda.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!dll) return false;
#define V3_AS_STRING_(x) #x
#define V3_AS_STRING(x) V3_AS_STRING_(x)
#define V3_RESOLVE(fn) { auto addr=GetProcAddress(dll,V3_AS_STRING(fn)); \
    if(!addr) { return false; } std::memcpy(&p_##fn,&addr,sizeof(addr)); }
        V3_CUDA_SYMBOLS(V3_RESOLVE)
#undef V3_RESOLVE
#undef V3_AS_STRING
#undef V3_AS_STRING_
#undef V3_CUDA_SYMBOLS
        return ok(p_cuInit(0)) && ok(p_cuDeviceGet(&device,ordinal)) &&
            ok(p_cuDevicePrimaryCtxRetain(&ctx,device)) && ok(p_cuCtxSetCurrent(ctx)) &&
            ok(p_cuModuleLoadData(&module,market_ptx)) &&
            ok(p_cuModuleGetFunction(&function,module,"prepare_market")) &&
            ok(p_cuModuleGetFunction(&compact,module,"prepare_orders")) &&
            ok(p_cuModuleGetFunction(&population,module,"population_values")) &&
            ok(p_cuStreamCreate(&stream,CU_STREAM_NON_BLOCKING)) &&
            ok(p_cuMemAlloc(&keys,capacity*sizeof(Key))) &&
            ok(p_cuMemAlloc(&outputs,capacity*sizeof(Basis))) &&
            ok(p_cuMemAllocHost(reinterpret_cast<void**>(&host),capacity*sizeof(Key))) &&
            ok(p_cuMemAllocHost(reinterpret_cast<void**>(&results),capacity*sizeof(Basis))) &&
            ok(p_cuMemAllocHost(reinterpret_cast<void**>(&packed),capacity*sizeof(Key))) &&
            ok(p_cuMemAllocHost(reinterpret_cast<void**>(&totals),
                               capacity*(sizeof(Totals)+max_rows*sizeof(Pair))));
    }
    bool run(unsigned n,bool orders=false) noexcept {
        if(!stream || !n || n>capacity)return false;
        void* args[]={&keys,&outputs,&n};
        unsigned used=0;
        for(unsigned i=0;i<n;i++){
            if(!host[i].count || host[i].count>max_rows){error=-7;return false;}
            if(orders) {
                const auto count=unsigned(host[i].count);
                packed[i]={host[i].divisor,used,count};
                auto rows=reinterpret_cast<Fixed*>(packed+n);
                std::memcpy(rows+used,host[i].rows,count*sizeof(Fixed));
                used+=count;
            }
        }
        upload=orders?n*sizeof(PacketHeader)+used*sizeof(Fixed):n*sizeof(Key);
        download=orders?n*sizeof(Totals)+used*sizeof(Pair):n*sizeof(Basis);
        const void* src=orders?static_cast<void*>(packed):static_cast<void*>(host);
        void* dst=orders?static_cast<void*>(totals):static_cast<void*>(results);
        if(!ok(p_cuMemcpyHtoDAsync(keys,src,upload,stream)) ||
           !ok(p_cuLaunchKernel(orders?compact:function,(n+63)/64,1,1,64,1,1,0,stream,args,nullptr)) ||
           !ok(p_cuMemcpyDtoHAsync(dst,outputs,download,stream)) ||
           !ok(p_cuStreamSynchronize(stream)))return false;
        if(orders){
            const auto pairs=reinterpret_cast<const Pair*>(totals+n);
            for(unsigned i=0;i<n;i++){
                auto& v=results[i];
                const auto& t=totals[i];
                v.sum=t.sum;v.total=t.total;v.next_sum=t.next_sum;v.next_total=t.next_total;
                for(unsigned j=0;j<packed[i].count;j++){
                    const auto& x=pairs[packed[i].first+j];
                    v.rows[j].clamped=x.clamped;
                    v.rows[j].next=x.next;
                }
            }
        }
        return true;
    }
    bool run_population(unsigned n) noexcept {
        using namespace v3::pop_jobs;
        if (!stream || !n || n>capacity) return false;
        static_assert(sizeof(Input)<=sizeof(Key) && sizeof(Output)<=sizeof(Basis));
        void* args[]={&keys,&outputs,&n};
        return ok(p_cuMemcpyHtoDAsync(keys,host,n*sizeof(Input),stream)) &&
               ok(p_cuLaunchKernel(population,(n+63)/64,1,1,64,1,1,0,stream,args,nullptr)) &&
               ok(p_cuMemcpyDtoHAsync(results,outputs,n*sizeof(Output),stream)) &&
               ok(p_cuStreamSynchronize(stream));
    }
    ~Driver() {
        if(stream) p_cuStreamSynchronize(stream);
        if(totals) p_cuMemFreeHost(totals);
        if(packed) p_cuMemFreeHost(packed);
        if(results) p_cuMemFreeHost(results);
        if(host) p_cuMemFreeHost(host);
        if(outputs) p_cuMemFree(outputs);
        if(keys) p_cuMemFree(keys);
        if(stream) p_cuStreamDestroy(stream);
        if(module) p_cuModuleUnload(module);
        if(ctx) p_cuDevicePrimaryCtxRelease(device);
        if(dll) FreeLibrary(dll);
    }
};
} // namespace v3::cuda_market::live
