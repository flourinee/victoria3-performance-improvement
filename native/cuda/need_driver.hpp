#pragma once
#include "dual_driver.hpp"
#include "../scheduling/need_columns.hpp"
#include <atomic>
#include <new>

namespace v3::needs {
// Acquire/release pairs match the system-scope stores/loads in the kernel.
static_assert(std::atomic_ref<unsigned>::is_always_lock_free);
inline unsigned sequence(unsigned& word){
    return std::atomic_ref<unsigned>(word).load(std::memory_order_acquire);
}
inline unsigned post(Request& request,const Input& in){
    const unsigned next=sequence(request.ticket)+1;
    auto& dst=request.payload;
    std::memcpy(&dst,&in,offsetof(Input,row)+in.rows*sizeof(Row));
    std::memcpy(dst.item,in.item,in.items*sizeof(Item));
    std::atomic_ref<unsigned>(request.ticket).store(next,std::memory_order_release);
    return next;
}
struct StreamDriver {
    dual::Device gpu;
    Requests* send{};
    Replies* receive{};
    bool init(unsigned ordinal){
        if(!gpu.init(ordinal,false,"persistent_needs",sizeof(Requests),sizeof(Replies),0) ||
           !gpu.mapped)return false;
        send=new(gpu.input) Requests{};
        receive=new(gpu.output) Replies{};
        return true;
    }
    bool run(unsigned duration=slice_ns){
        auto& d=gpu.d;
        void* args[]={&gpu.in,&gpu.out,&duration};
        return duration && duration<=slice_ns &&
            d.ok(d.p_cuLaunchKernel(gpu.kernel,channels,1,1,32,1,1,0,d.stream,args,nullptr)) &&
            d.ok(gpu.record(gpu.event,d.stream)) && d.ok(gpu.wait(gpu.event));
    }
};
struct Driver {
    dual::Device gpu;
    bool init(unsigned ordinal,bool copy){
        return gpu.init(ordinal,copy,"state_needs",sizeof(Wire),sizeof(Results),0);
    }
    Wire& input(){return *static_cast<Wire*>(gpu.input);}
    Results& output(){return *static_cast<Results*>(gpu.output);}
    bool run(const Batch& batch){
        void* args[]={&gpu.in,&gpu.pages,&gpu.out};
        return gpu.dispatch(batch.states,batch.upload(),batch.download(),args);
    }
};
} // namespace v3::needs
