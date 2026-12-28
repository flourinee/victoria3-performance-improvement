#pragma once
#include "ordered_resident.hpp"
#include "live_pipeline.hpp"

namespace v3::cuda_market::ordered {
// The stream, both DMA buffers and the owner tags stay paired through
// completion. A consumer never dereferences a device or staging address.
struct Stream {
    live::Driver& driver;
    live::pipe::Api& api;
    CUstream stream{};
    CUevent event{};
    CUdeviceptr input{},output{};
    CUfunction kernel{},build{},apply{};
    CUdeviceptr table{};
    split::Directory* directory{};
    bool export_quotes{};
    split::Quote* quotes() const noexcept {
        return reinterpret_cast<split::Quote*>(results+size_at_submit);
    }
    unsigned size_at_submit{};
    Item* keys{};
    void* packet{};
    size_t upload{};
    Answer* results{};
    unsigned size{};
    explicit Stream(live::Driver& d,live::pipe::Api& a) noexcept:driver(d),api(a){}
    Stream(const Stream&)=delete;
    Stream& operator=(const Stream&)=delete;
    bool init(bool resident=false,bool mirror=false) noexcept {
        if(resident){
            directory=new(std::nothrow) split::Directory;
            if(!directory || !driver.ok(driver.p_cuModuleGetFunction(&build,driver.module,"build_order_bases")) ||
               !driver.ok(driver.p_cuModuleGetFunction(&apply,driver.module,"apply_order_deltas")) ||
               !driver.ok(driver.p_cuMemAlloc(&table,sizeof(split::Device))))return false;
            export_quotes=mirror;
        }
        const auto in=resident ? split::capacity : batch_size*sizeof(Item);
        const auto out=batch_size*(sizeof(Answer)+(export_quotes?sizeof(split::Quote):0));
        keys=new(std::nothrow) Item[batch_size];
        return keys && driver.ok(driver.p_cuModuleGetFunction(&kernel,driver.module,"score_orders")) &&
            driver.ok(driver.p_cuStreamCreate(&stream,CU_STREAM_NON_BLOCKING)) &&
            driver.ok(api.p_cuEventCreate(&event,CU_EVENT_DISABLE_TIMING)) &&
            driver.ok(driver.p_cuMemAlloc(&input,in)) &&
            driver.ok(driver.p_cuMemAlloc(&output,out)) &&
            driver.ok(driver.p_cuMemAllocHost(&packet,in)) &&
            driver.ok(driver.p_cuMemAllocHost(reinterpret_cast<void**>(&results),out));
    }
    bool submit(unsigned n,U epoch=1) noexcept {
        if(!n || n>batch_size || size || !stream)return false;
        upload=directory ? directory->pack(packet,keys,n,epoch) : pack(packet,keys,n);
        if(!upload || !driver.ok(driver.p_cuMemcpyHtoDAsync(input,packet,upload,stream)))return false;
        size_at_submit=n;
        if(directory){
            const auto& p=*static_cast<const split::Packet*>(packet);
            const unsigned updates=p.price_writes+p.need_writes;
            void* base_args[]={&input,&table};
            if(updates && !driver.ok(driver.p_cuLaunchKernel(build,(updates+63)/64,1,1,64,1,1,0,stream,base_args,nullptr)))return false;
            CUdeviceptr mirror=export_quotes?output+n*sizeof(Answer):0;
            void* args[]={&input,&table,&output,&mirror};
            if(!driver.ok(driver.p_cuLaunchKernel(apply,(n+63)/64,1,1,64,1,1,0,stream,args,nullptr)))return false;
        }else{
            void* args[]={&input,&output,&n};
            if(!driver.ok(driver.p_cuLaunchKernel(kernel,(n+63)/64,1,1,64,1,1,0,stream,args,nullptr)))return false;
        }
        const size_t download=n*(sizeof(Answer)+(export_quotes?sizeof(split::Quote):0));
        if(!driver.ok(driver.p_cuMemcpyDtoHAsync(results,output,download,stream)) ||
           !driver.ok(api.p_cuEventRecord(event,stream)))return false;
        size=n;
        return true;
    }
    int poll(bool wait) noexcept {
        if(!size)return 0;
        auto rc=wait ? api.p_cuEventSynchronize(event) : api.p_cuEventQuery(event);
        if(rc==CUDA_ERROR_NOT_READY && !wait)return 0;
        if(!driver.ok(rc))return -1;
        const unsigned n=size;
        size=0;
        return int(n);
    }
    ~Stream(){
        if(stream)driver.p_cuStreamSynchronize(stream);
        if(event)api.p_cuEventDestroy(event);
        if(input)driver.p_cuMemFree(input);
        if(output)driver.p_cuMemFree(output);
        if(table)driver.p_cuMemFree(table);
        delete directory;
        delete[] keys;
        if(packet)driver.p_cuMemFreeHost(packet);
        if(results)driver.p_cuMemFreeHost(results);
        if(stream)driver.p_cuStreamDestroy(stream);
    }
};
} // namespace v3::cuda_market::ordered
