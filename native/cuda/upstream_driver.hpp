#pragma once
#include "upstream.hpp"
#include "upstream_cache.hpp"
#include "live_driver.hpp"
#include <memory>

namespace v3::upstream {
// Single-owner service. Only the worker touches CUDA or the pinned staging area.
struct Device {
    cuda_market::live::Driver d;
    CUfunction build{}, compute{};
    CUdeviceptr input{}, basis{}, output{};
    void* upload{};
    void* download{};
    U sent{},received{};
    Factors factors{};
    std::unique_ptr<StatePages> pages_host;
    CUdeviceptr states{};
    bool init(){
        pages_host.reset(new(std::nothrow) StatePages);
        return pages_host && d.init(0) &&
            d.ok(d.p_cuMemAlloc(&states,pages*stride*sizeof(I))) &&
            d.ok(d.p_cuModuleGetFunction(&build,d.module,"upstream_basis")) &&
            d.ok(d.p_cuModuleGetFunction(&compute,d.module,"upstream_compute")) &&
            d.ok(d.p_cuMemAlloc(&input,sizeof(Packet))) &&
            d.ok(d.p_cuMemAlloc(&basis,sizeof(First)*(max_words+resident_size+scalar_batch))) &&
            d.ok(d.p_cuMemAlloc(&output,sizeof(Output))) &&
            d.ok(d.p_cuMemAllocHost(&upload,sizeof(Packet))) &&
            d.ok(d.p_cuMemAllocHost(&download,sizeof(Output)));
    }
    bool run(const Packet& p,Output& out,U epoch=1,const unsigned* ids=nullptr){
        if(!valid(p) || !download)return false;
        sent=offsetof(Packet,x)+p.s.words()*sizeof(I);
        received=p.s.outputs()*sizeof(I);
        unsigned n=p.s.keys*p.s.cols;
        if(p.s.kind==Modifier){
            auto& wire=*static_cast<Packet*>(upload);
            sent=factors.pack(p,wire,epoch);
            if(!sent)return false;
            n=wire.s.keys;
        }else if(p.s.kind==Market && ids){
            auto& wire=*static_cast<Packet*>(upload);
            const auto bytes=pages_host->pack(p,wire,epoch,ids);
            if(bytes){
                sent=bytes;n=wire.s.keys>1?p.s.rows*p.s.cols:0;
            }else std::memcpy(upload,&p,sent);
        }else std::memcpy(upload,&p,sent);
        if(!d.ok(d.p_cuMemcpyHtoDAsync(input,upload,sent,d.stream)))return false;
        void* args[]={&input,&basis,&states,&output};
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
        if(states)d.p_cuMemFree(states);
        if(output)d.p_cuMemFree(output);
        if(upload)d.p_cuMemFreeHost(upload);
        if(download)d.p_cuMemFreeHost(download);
    }
};
}
