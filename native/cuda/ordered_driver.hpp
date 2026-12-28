#pragma once
#include "ordered_values.hpp"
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
    CUfunction kernel{};
    Item* keys{};
    void* packet{};
    size_t upload{};
    Answer* results{};
    unsigned size{};
    explicit Stream(live::Driver& d,live::pipe::Api& a) noexcept:driver(d),api(a){}
    Stream(const Stream&)=delete;
    Stream& operator=(const Stream&)=delete;
    bool init() noexcept {
        constexpr size_t in=batch_size*sizeof(Item),out=batch_size*sizeof(Answer);
        keys=new(std::nothrow) Item[batch_size];
        return keys && driver.ok(driver.p_cuModuleGetFunction(&kernel,driver.module,"score_orders")) &&
            driver.ok(driver.p_cuStreamCreate(&stream,CU_STREAM_NON_BLOCKING)) &&
            driver.ok(api.p_cuEventCreate(&event,CU_EVENT_DISABLE_TIMING)) &&
            driver.ok(driver.p_cuMemAlloc(&input,in)) &&
            driver.ok(driver.p_cuMemAlloc(&output,out)) &&
            driver.ok(driver.p_cuMemAllocHost(&packet,in)) &&
            driver.ok(driver.p_cuMemAllocHost(reinterpret_cast<void**>(&results),out));
    }
    bool submit(unsigned n) noexcept {
        if(!n || n>batch_size || size || !stream)return false;
        void* args[]={&input,&output,&n};
        upload=pack(packet,keys,n);
        if(!upload || !driver.ok(driver.p_cuMemcpyHtoDAsync(input,packet,upload,stream)) ||
           !driver.ok(driver.p_cuLaunchKernel(kernel,(n+63)/64,1,1,64,1,1,0,stream,args,nullptr)) ||
           !driver.ok(driver.p_cuMemcpyDtoHAsync(results,output,n*sizeof(Answer),stream)) ||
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
        delete[] keys;
        if(packet)driver.p_cuMemFreeHost(packet);
        if(results)driver.p_cuMemFreeHost(results);
        if(stream)driver.p_cuStreamDestroy(stream);
    }
};
} // namespace v3::cuda_market::ordered
