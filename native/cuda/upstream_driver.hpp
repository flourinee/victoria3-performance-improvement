#pragma once
#include "upstream.hpp"
#include "upstream_cache.hpp"
#include "live_driver.hpp"
#include <memory>

namespace v3::upstream {
template<class T> bool symbol(HMODULE dll,const char* name,T& out){
    auto p=GetProcAddress(dll,name);
    if(!p)return false;
    std::memcpy(&out,&p,sizeof(p));
    return true;
}
struct Group {
    using Driver=cuda_market::live::Driver;
    CUfunction kernel{};
    CUdeviceptr mapped{};
    const unsigned char* host{};
    size_t bytes{};
    decltype(&cuMemHostUnregister) unpin{};
    decltype(&cuStreamQuery) query{};
    Driver* driver{};
    CUdeviceptr copy_in{},copy_out{};
    void *stage_in{},*stage_out{};
    U sent{},received{};
    bool init(Driver& d,void* region,size_t size,bool force_copy=false){
        driver=&d;
        if(!d.ok(d.p_cuModuleGetFunction(&kernel,d.module,"upstream_group")) ||
           !symbol(d.dll,"cuStreamQuery",query))return false;
        decltype(&cuMemHostRegister) pin{};
        decltype(&cuMemHostGetDevicePointer) pointer{};
        decltype(&cuDeviceGetAttribute) attr{};
        int available=0;
        if(!force_copy && symbol(d.dll,"cuDeviceGetAttribute",attr) &&
           attr(&available,CU_DEVICE_ATTRIBUTE_CAN_MAP_HOST_MEMORY,d.device)==CUDA_SUCCESS && available &&
           symbol(d.dll,"cuMemHostRegister_v2",pin) && symbol(d.dll,"cuMemHostUnregister",unpin) &&
           symbol(d.dll,"cuMemHostGetDevicePointer_v2",pointer) &&
           pin(region,size,CU_MEMHOSTREGISTER_DEVICEMAP)==CUDA_SUCCESS){
            if(pointer(&mapped,region,0)==CUDA_SUCCESS){
                host=static_cast<unsigned char*>(region);bytes=size;
                return true;
            }
            unpin(region);mapped=0;
        }
        const size_t in=max_group*(offsetof(Packet,x)+4096*sizeof(I));
        const size_t out=max_group*sizeof(Output);
        return d.ok(d.p_cuMemAlloc(&copy_in,in)) && d.ok(d.p_cuMemAlloc(&copy_out,out)) &&
               d.ok(d.p_cuMemAllocHost(&stage_in,in)) && d.ok(d.p_cuMemAllocHost(&stage_out,out));
    }
    template<class T> T* address(T* p)const{
        auto offset=std::uintptr_t(p)-std::uintptr_t(host);
        if(!mapped || sizeof(T)>bytes || offset>bytes-sizeof(T))return nullptr;
        return reinterpret_cast<T*>(mapped+offset);
    }
    bool submit(Driver& d,const Work& inputs,unsigned n,bool poll){
        if(!n || n>max_group)return false;
        Work wave{};
        sent=received=0;
        for(unsigned i=0;i<n;i++){
            const auto& x=inputs.parts[i];
            if(!x.input || !x.output || !mappable(x.input->s) || !x.jobs ||
               x.jobs>x.input->s.jobs())return false;
            if(mapped){
                wave.parts[i]={address(x.input),address(x.output),x.jobs};
                if(!wave.parts[i].input || !wave.parts[i].output)return false;
            }else{
                const size_t len=offsetof(Packet,x)+8*x.input->s.words();
                std::memcpy(static_cast<char*>(stage_in)+sent,x.input,len);
                wave.parts[i]={reinterpret_cast<Packet*>(copy_in+sent),
                               reinterpret_cast<Output*>(copy_out+received),x.jobs};
                sent+=len;
                received+=8*(x.input->s.kind==Growth?6*x.jobs:x.jobs);
            }
        }
        if(sent && !d.ok(d.p_cuMemcpyHtoDAsync(copy_in,stage_in,sent,d.stream)))return false;
        void* args[]={&wave};
        if(!d.ok(d.p_cuLaunchKernel(kernel,n,1,1,128,1,1,0,d.stream,args,nullptr)))return false;
        if(received && !d.ok(d.p_cuMemcpyDtoHAsync(stage_out,copy_out,received,d.stream)))return false;
        if(poll){
            const auto status=query(d.stream);
            if(status!=CUDA_SUCCESS && status!=CUDA_ERROR_NOT_READY)return false;
        }
        if(!d.ok(d.p_cuStreamSynchronize(d.stream)))return false;
        if(received){
            size_t offset=0;
            for(unsigned i=0;i<n;i++){
                const auto& x=inputs.parts[i];
                const size_t len=8*(x.input->s.kind==Growth?6*x.jobs:x.jobs);
                std::memcpy(x.output,static_cast<char*>(stage_out)+offset,len);
                offset+=len;
            }
        }
        return true;
    }
    ~Group(){
        if(driver && driver->stream)driver->p_cuStreamSynchronize(driver->stream);
        if(host)unpin(const_cast<unsigned char*>(host));
        if(stage_in)driver->p_cuMemFreeHost(stage_in);
        if(stage_out)driver->p_cuMemFreeHost(stage_out);
        if(copy_in)driver->p_cuMemFree(copy_in);
        if(copy_out)driver->p_cuMemFree(copy_out);
    }
};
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
    bool init(unsigned ordinal=0){
        pages_host.reset(new(std::nothrow) StatePages);
        return pages_host && d.init(int(ordinal)) &&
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
