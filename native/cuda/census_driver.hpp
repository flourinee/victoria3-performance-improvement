#pragma once
#include "dual_driver.hpp"
#include "../scheduling/census.hpp"
#include "../scheduling/census_mask.hpp"

namespace v3::census {
struct Adapter {
    dual::Device device;
    bool init_sparse(unsigned ordinal,bool copy){
        return device.init(ordinal,copy,"census_sparse",sizeof(sparse::Packet),sizeof(sparse::Reply),0);
    }
    sparse::Packet& packet(){return *static_cast<sparse::Packet*>(device.input);}
    sparse::Reply& reply(){return *static_cast<sparse::Reply*>(device.output);}
    // Storage offsets are ABI constants. Only the live section of each
    // array crosses the bus. One stream and a single completion event.
    struct Span {size_t start,bytes;};
    template<size_t N,size_t M> bool submit(unsigned blocks,const Span (&up)[N],const Span (&down)[M]){
        auto& d=device.d;
        auto hostIn=static_cast<unsigned char*>(device.input);
        auto hostOut=static_cast<unsigned char*>(device.output);
        if(!device.mapped)for(auto [off,n]:up)
            if(n && !d.ok(d.p_cuMemcpyHtoDAsync(device.in+off,hostIn+off,n,d.stream)))return false;
        void* args[]={&device.in,&device.out};
        if(!d.ok(d.p_cuLaunchKernel(device.kernel,blocks,1,1,threads,1,1,0,d.stream,args,nullptr)))return false;
        if(!device.mapped)for(auto [off,n]:down)
            if(n && !d.ok(d.p_cuMemcpyDtoHAsync(hostOut+off,device.out+off,n,d.stream)))return false;
        return d.ok(device.record(device.event,d.stream)) && d.ok(device.wait(device.event));
    }
    bool run_sparse(){
        const auto& p=packet();
        if(!p.valid())return false;
        const Span up[]={{0,p.directory_bytes()},{offsetof(sparse::Packet,x),p.bytes()-p.directory_bytes()}};
        const Span down[]={{0,sparse::Reply::bytes(p)}};
        return submit(p.blocks(),up,down);
    }
    bool init(unsigned ordinal,bool copy){
        return device.init(ordinal,copy,"census_columns",sizeof(Input),sizeof(Output),0);
    }
    Input& input(){return *static_cast<Input*>(device.input);}
    Output& output(){return *static_cast<Output*>(device.output);}
    bool run(){
        const auto& in=input();
        if(!in.valid())return false;
        const Span up[]={{0,in.directory_bytes()},{offsetof(Input,row),in.rows*sizeof(Row)},
                         {offsetof(Input,x),in.values*sizeof(I)}};
        const Span down[]={{0,in.rows*sizeof(Prefix)},{offsetof(Output,rounded),in.values*sizeof(I)}};
        return submit(in.blocks(),up,down);
    }
};
}
