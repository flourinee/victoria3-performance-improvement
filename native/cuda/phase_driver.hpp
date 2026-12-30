#pragma once
#include "need_driver.hpp"
#include "../scheduling/phase_pages.hpp"
namespace v3::phase {
struct Driver {
    dual::Device gpu;
    In* src{};
    Out* dst{};
    void* owned[2*(page_count-1)]{};
    unsigned count{};
    decltype(&cuMemHostGetDevicePointer) address{};
    bool grow(PagePool& pool,Out& shadow){
        return pool.grow(*src,*dst,shadow,[&]<class T>(std::unique_ptr<T>&,T*& p,T*& dev){
            MEMORYSTATUSEX mem{};mem.dwLength=sizeof(mem);
            if(!GlobalMemoryStatusEx(&mem) || mem.ullAvailPhys/2<sizeof(T) ||
               mem.ullAvailPageFile/2<sizeof(T) || count>=2*(page_count-1))return false;
            void* h{};CUdeviceptr ptr{};
            if(gpu.d.p_cuMemAllocHost(&h,sizeof(T))!=CUDA_SUCCESS)return false;
            if(address(&ptr,h,0)!=CUDA_SUCCESS){
                gpu.d.p_cuMemFreeHost(h);return false;
            }
            owned[count++]=h;
            p=new(h) T;dev=reinterpret_cast<T*>(ptr);
            return true;
        });
    }
    ~Driver(){
        if(count && gpu.d.p_cuStreamSynchronize(gpu.d.stream)==CUDA_SUCCESS)
            for(unsigned i=0;i<count;++i)gpu.d.p_cuMemFreeHost(owned[i]);
    }
    bool init(unsigned ordinal){
        if(!gpu.init(ordinal,false,"phase_service",sizeof(In),sizeof(Out),sizeof(Bank)) ||
           !gpu.mapped || !upstream::symbol(gpu.d.dll,"cuMemHostGetDevicePointer_v2",address))return false;
        src=new(gpu.input) In{};
        dst=new(gpu.output) Out{};
        return true;
    }
    bool run(){
        auto& d=gpu.d;
        unsigned window=needs::slice_ns;
        void* args[]={&gpu.in,&gpu.pages,&gpu.out,&window};
        return d.ok(d.p_cuLaunchKernel(gpu.kernel,channels,1,1,32,1,1,0,d.stream,args,nullptr)) &&
               d.ok(gpu.record(gpu.event,d.stream)) && d.ok(gpu.wait(gpu.event));
    }
};
inline unsigned index_of(unsigned ticket){return (ticket-1)&(ring-1);}
inline void issue(In& src,unsigned ticket,Job job){
    auto& cmd=src.work[index_of(ticket)];
    cmd.job=job;
    std::atomic_ref<unsigned>(cmd.ticket).store(ticket,std::memory_order_release);
}
inline bool ready(Out& dst,unsigned ticket){
    return needs::sequence(dst.done[index_of(ticket)].ack)==ticket;
}
} // namespace v3::phase
