#pragma once
#include "../scheduling/dual_columns.hpp"
#include "upstream_driver.hpp"

namespace v3::dual {
// Only the service thread touches this object. A single stream orders all
// device page writes, event completion and later reads.
struct Device {
    cuda_market::live::Driver d;
    CUfunction kernel{};
    CUdeviceptr in{},out{},pages{};
    void *input{},*output{};
    CUevent event{};
    decltype(&cuEventRecord) record{};
    decltype(&cuEventSynchronize) wait{};
    decltype(&cuEventDestroy) destroy{};
    U luid{};
    bool mapped{};
    bool init(int ordinal,bool copy,const char* entry="dual_columns",
              size_t input_size=sizeof(Wave),size_t output_size=sizeof(Output),
              size_t storage=cells*sizeof(I)){
        using upstream::symbol;
        decltype(&cuDeviceGetLuid) identity{};
        decltype(&cuMemHostGetDevicePointer) address{};
        decltype(&cuEventCreate) create{};
        unsigned node{};
        if(!d.init(ordinal) || !symbol(d.dll,"cuDeviceGetLuid",identity) ||
           !d.ok(identity(reinterpret_cast<char*>(&luid),&node,d.device)) || !luid ||
           !symbol(d.dll,"cuEventCreate",create) || !symbol(d.dll,"cuEventRecord",record) ||
           !symbol(d.dll,"cuEventSynchronize",wait) || !symbol(d.dll,"cuEventDestroy_v2",destroy) ||
           !d.ok(create(&event,CU_EVENT_DISABLE_TIMING|CU_EVENT_BLOCKING_SYNC)) ||
           !d.ok(d.p_cuModuleGetFunction(&kernel,d.module,entry)) ||
           (storage && !d.ok(d.p_cuMemAlloc(&pages,storage))) ||
           !d.ok(d.p_cuMemAllocHost(&input,input_size)) ||
           !d.ok(d.p_cuMemAllocHost(&output,output_size)))return false;
        if(!copy && symbol(d.dll,"cuMemHostGetDevicePointer_v2",address) &&
           address(&in,input,0)==CUDA_SUCCESS && address(&out,output,0)==CUDA_SUCCESS){
            mapped=true;return true;
        }
        in=out=0;
        return d.ok(d.p_cuMemAlloc(&in,input_size)) && d.ok(d.p_cuMemAlloc(&out,output_size));
    }
    Wave& packet(){return *static_cast<Wave*>(input);}
    Output& result(){return *static_cast<Output*>(output);}
    size_t upload(){return offsetof(Wave,x)+packet().used*sizeof(I);}
    size_t download(){return packet().returned*sizeof(I);}
    bool dispatch(unsigned blocks,size_t bytes_in,size_t bytes_out,void** args){
        return blocks &&
            (mapped || d.ok(d.p_cuMemcpyHtoDAsync(in,input,bytes_in,d.stream))) &&
            d.ok(d.p_cuLaunchKernel(kernel,blocks,1,1,128,1,1,0,d.stream,args,nullptr)) &&
            (mapped || d.ok(d.p_cuMemcpyDtoHAsync(output,out,bytes_out,d.stream))) &&
            d.ok(record(event,d.stream)) && d.ok(wait(event));
    }
    bool run(){
        void* args[]={&in,&pages,&out};
        return dispatch(packet().count,upload(),download(),args);
    }
    ~Device(){
        if(d.stream)d.p_cuStreamSynchronize(d.stream);
        if(event)destroy(event);
        if(!mapped && in)d.p_cuMemFree(in);
        if(!mapped && out)d.p_cuMemFree(out);
        if(input)d.p_cuMemFreeHost(input);
        if(output)d.p_cuMemFreeHost(output);
        if(pages)d.p_cuMemFree(pages);
    }
};
}
