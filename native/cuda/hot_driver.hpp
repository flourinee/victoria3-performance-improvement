#pragma once
#include "hot_batch.hpp"
#include "upstream_driver.hpp"
namespace v3::hot {
// Reuse the optional worker's context, stream and mapping/copy choice.
struct DeviceBatch {
    using Driver=cuda_market::live::Driver;
    Driver* owner{};
    CUfunction kernel{};
    CUdeviceptr in{},out{};
    void* host{};
    void* result{};
    bool mapped{};
    bool init(Driver& d,bool copy){
        owner=&d;
        if(!d.ok(d.p_cuModuleGetFunction(&kernel,d.module,"hot_segments")) ||
           !d.ok(d.p_cuMemAllocHost(&host,sizeof(Input))) ||
           !d.ok(d.p_cuMemAllocHost(&result,sizeof(Results))))return false;
        decltype(&cuMemHostGetDevicePointer) address{};
        if(!copy && upstream::symbol(d.dll,"cuMemHostGetDevicePointer_v2",address) &&
           address(&in,host,0)==CUDA_SUCCESS && address(&out,result,0)==CUDA_SUCCESS){
            mapped=true;return true;
        }
        in=out=0;
        return d.ok(d.p_cuMemAlloc(&in,sizeof(Input))) && d.ok(d.p_cuMemAlloc(&out,sizeof(Results)));
    }
    bool run(const Input& p,Results& r){
        if(!owner || !valid_layout(p))return false;
        auto& d=*owner;
        auto& q=*static_cast<Input*>(host);
        std::memcpy(&q,&p,offsetof(Input,parts)+p.count*sizeof(Part));
        if(!mapped && p.count<descriptors)
            std::memset(q.parts+p.count,0,(descriptors-p.count)*sizeof(Part));
        std::memcpy(q.x,p.x,p.words*sizeof(I));
        if(!mapped && !d.ok(d.p_cuMemcpyHtoDAsync(in,host,offsetof(Input,x)+p.words*sizeof(I),d.stream)))return false;
        void* args[]={&in,&out};
        if(!d.ok(d.p_cuLaunchKernel(kernel,p.count,1,1,tile,1,1,0,d.stream,args,nullptr)))return false;
        if(!mapped && !d.ok(d.p_cuMemcpyDtoHAsync(result,out,p.outputs*sizeof(I),d.stream)))return false;
        if(!d.ok(d.p_cuStreamSynchronize(d.stream)))return false;
        std::memcpy(r.y,result,p.outputs*sizeof(I));
        return true;
    }
    ~DeviceBatch(){
        if(!owner)return;
        auto& d=*owner;
        if(d.stream)d.p_cuStreamSynchronize(d.stream);
        if(!mapped && in)d.p_cuMemFree(in);
        if(!mapped && out)d.p_cuMemFree(out);
        if(host)d.p_cuMemFreeHost(host);
        if(result)d.p_cuMemFreeHost(result);
    }
};
}
