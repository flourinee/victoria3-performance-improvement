#pragma once
#include "dual_driver.hpp"
#include "../scheduling/resident_columns.hpp"

namespace v3::resident {
struct Driver {
    dual::Device gpu;
    CUfunction main{},score{};
    bool init(unsigned ordinal){
        auto& d=gpu.d;
        return gpu.init(ordinal,true,"resident_patch",sizeof(Packet),sizeof(Result),sizeof(Store)) &&
            d.ok(d.p_cuModuleGetFunction(&main,d.module,"resident_main")) &&
            d.ok(d.p_cuModuleGetFunction(&score,d.module,"resident_score"));
    }
    Packet& packet(){return *static_cast<Packet*>(gpu.input);}
    Result& result(){return *static_cast<Result*>(gpu.output);}
    bool run(){
        const auto& p=packet();
        if(!p.valid())return false;
        void* args[]={&gpu.in,&gpu.pages,&gpu.out};
        auto& d=gpu.d;
        auto launch=[&](CUfunction f,unsigned n){
            return !n || d.ok(d.p_cuLaunchKernel(f,(n+127)/128,1,1,128,1,1,0,d.stream,args,nullptr));
        };
        return d.ok(d.p_cuMemcpyHtoDAsync(gpu.in,gpu.input,p.bytes(),d.stream)) &&
            launch(gpu.kernel,p.changes) && launch(main,p.main) && launch(score,p.ai) &&
            (!p.result_bytes() || d.ok(d.p_cuMemcpyDtoHAsync(gpu.output,gpu.out,p.result_bytes(),d.stream))) &&
            d.ok(gpu.record(gpu.event,d.stream)) && d.ok(gpu.wait(gpu.event));
    }
};
}
