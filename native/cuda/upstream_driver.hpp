#pragma once
#include "upstream.hpp"
#include "live_driver.hpp"

namespace v3::upstream {
// Single-owner service. Only the worker touches CUDA or the pinned staging area.
struct Device {
    cuda_market::live::Driver d;
    CUfunction build{}, compute{};
    CUdeviceptr input{}, basis{}, output{};
    void* upload{};
    void* download{};
    U sent{},received{};
    bool init(){
        return d.init(0) &&
            d.ok(d.p_cuModuleGetFunction(&build,d.module,"upstream_basis")) &&
            d.ok(d.p_cuModuleGetFunction(&compute,d.module,"upstream_compute")) &&
            d.ok(d.p_cuMemAlloc(&input,sizeof(Packet))) &&
            d.ok(d.p_cuMemAlloc(&basis,sizeof(First)*max_words)) &&
            d.ok(d.p_cuMemAlloc(&output,sizeof(Output))) &&
            d.ok(d.p_cuMemAllocHost(&upload,sizeof(Packet))) &&
            d.ok(d.p_cuMemAllocHost(&download,sizeof(Output)));
    }
    bool run(const Packet& p,Output& out){
        if(!valid(p) || !download)return false;
        sent=offsetof(Packet,x)+p.s.words()*sizeof(I);
        received=p.s.outputs()*sizeof(I);
        std::memcpy(upload,&p,sent);
        if(!d.ok(d.p_cuMemcpyHtoDAsync(input,upload,sent,d.stream)))return false;
        void* args[]={&input,&basis,&output};
        const unsigned n=p.s.keys*p.s.cols;
        if(n && !d.ok(d.p_cuLaunchKernel(build,(n+127)/128,1,1,128,1,1,0,d.stream,args,nullptr)))return false;
        if(!d.ok(d.p_cuLaunchKernel(compute,(p.s.jobs()+127)/128,1,1,128,1,1,0,d.stream,args,nullptr)) ||
           !d.ok(d.p_cuMemcpyDtoHAsync(download,output,received,d.stream)) ||
           !d.ok(d.p_cuStreamSynchronize(d.stream)))return false;
        std::memcpy(out.y,download,received);
        return true;
    }
    ~Device(){
        if(d.stream)d.p_cuStreamSynchronize(d.stream);
        if(input)d.p_cuMemFree(input);
        if(basis)d.p_cuMemFree(basis);
        if(output)d.p_cuMemFree(output);
        if(upload)d.p_cuMemFreeHost(upload);
        if(download)d.p_cuMemFreeHost(download);
    }
};
}
