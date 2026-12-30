#pragma once
#include "dual_driver.hpp"
#include "../scheduling/census_frame.hpp"
#include <bit>
#include <limits>

namespace v3::census::bank {
struct Transfer {
    U bytes_in{},bytes_out{},jobs{},patched{},reused{},retained{},skipped{},allocated{},growth{};
    U saved_in{},saved_out{},changed{},runs{};
};

// One producer/stream, one completed event per wave. Only the CUDA worker
// allocates, replaces or destroys storage. The simulation sees numeric
// replies after the existing generation lease is published.
struct Resident {
    dual::Device device;
    using Address=decltype(&cuMemHostGetDevicePointer);
    using Memory=decltype(&cuMemGetInfo);
    Address address{};
    Memory memory{};
    struct Slot {
        Image image;
        CUdeviceptr page{};
        U capacity{};
    };
    std::vector<Slot> slots;
    std::vector<CUdeviceptr> slabs;
    std::vector<Job> jobs;
    std::vector<unsigned> indices;
    U session{},allocated{},up_size{},down_size{};
    Transfer stats{};
    bool init(unsigned ordinal,bool copy){
        return device.init(ordinal,copy,"census_resident",sizeof(Job),sizeof(I),0) &&
            upstream::symbol(device.d.dll,"cuMemGetInfo_v2",memory) &&
            (!device.mapped || upstream::symbol(device.d.dll,"cuMemHostGetDevicePointer_v2",address));
    }
    bool room(U bytes){
        size_t available{},total{};
        return memory(&available,&total)==CUDA_SUCCESS && bytes<=available/2;
    }
    void clear(){
        for(auto v:slabs)device.d.p_cuMemFree(v);
        slabs.clear();slots.clear();allocated=0;
    }
    ~Resident(){
        if(device.d.stream && device.d.p_cuStreamSynchronize(device.d.stream)==CUDA_SUCCESS)clear();
    }
    // Grow by size class. Old generations of relocated slots are unused
    // until session retirement. Per-slot series is bounded by twice its peak.
    template<class Parts>
    bool reserve(Parts& parts){
        if(slots.size()<parts.size())slots.resize(parts.size());
        for(size_t i=parts.size();i<slots.size();++i)slots[i].image.epoch=0;
        U bytes=0;
        for(size_t i=0;i<parts.size();++i){
            auto& p=parts[i].part;
            if(!p.rows || p.words()<=slots[i].capacity)continue;
            auto add=std::bit_ceil(p.words())*sizeof(I);
            if(add>UINT64_MAX-bytes)return false;
            bytes+=add;
        }
        if(!bytes)return true;
        slabs.reserve(slabs.size()+1);
        CUdeviceptr ptr{};
        if(!room(bytes) || !device.d.ok(device.d.p_cuMemAlloc(&ptr,bytes)))return false;
        slabs.push_back(ptr);allocated+=bytes;stats.growth+=bytes;
        for(size_t i=0;i<parts.size();++i){
            auto& slot=slots[i];auto& p=parts[i].part;
            if(!p.rows || p.words()<=slot.capacity)continue;
            slot.capacity=std::bit_ceil(p.words());slot.page=ptr;slot.image.epoch=0;
            ptr+=slot.capacity*sizeof(I);
        }
        return true;
    }
    bool resize(void*& host,CUdeviceptr& buffer,U& capacity,U bytes){
        if(bytes<=capacity)return true;
        if(bytes>(U(1)<<62))return false;
        auto n=std::bit_ceil(bytes);
        auto& d=device.d;
        void* h{};CUdeviceptr ptr{};
        if((!device.mapped && !room(n)) || !d.ok(d.p_cuMemAllocHost(&h,n)))return false;
        if(!d.ok(device.mapped?address(&ptr,h,0):d.p_cuMemAlloc(&ptr,n))){
            d.p_cuMemFreeHost(h);return false;
        }
        if(!device.mapped)d.p_cuMemFree(buffer);
        d.p_cuMemFreeHost(host);
        host=h;buffer=ptr;capacity=n;return true;
    }
    template<class Parts>
    bool run(Parts& parts,U gen){
        if(!gen || parts.size()>INT32_MAX)return false;
        stats={};jobs.clear();indices.clear();
        if(gen!=session){clear();session=gen;}
        if(!reserve(parts))return false;
        stats.allocated=allocated;
        U up=0,down=0;
        for(unsigned i=0;i<parts.size();++i){
            auto& p=parts[i].part;auto& slot=slots[i];
            if(!p.rows){slot.image.epoch=0;continue;}
            if(!p.valid())return false;
            Job j{};
            j.page=reinterpret_cast<I*>(slot.page);j.src=up;j.dst=down;
            auto n=slot.image.plan(p,gen,j);
            stats.patched+=n.logical_in;stats.reused+=p.active()-n.logical_in;
            stats.retained+=4*U(p.rows)+p.values-n.logical_out;
            stats.changed+=n.changed;stats.runs+=n.ranges;
            if(!j.dirty){++stats.skipped;slot.image.publish(p,gen);continue;}
            auto sent=n.up,returned=n.down;
            stats.saved_in+=n.logical_in+n.ranges-sent;stats.saved_out+=n.logical_out-returned;
            jobs.push_back(j);
            indices.push_back(i);
            if(sent>UINT64_MAX-up || returned>UINT64_MAX-down)return false;
            up+=sent;down+=returned;
        }
        if(jobs.empty())return true;
        stats.jobs=jobs.size();
        const U descriptors=jobs.size()*sizeof(Job);
        if(up>(UINT64_MAX-descriptors)/8 || down>UINT64_MAX/8)return false;
        stats.bytes_in=descriptors+up*sizeof(I);stats.bytes_out=down*sizeof(I);
        if(!resize(device.input,device.in,up_size,stats.bytes_in) ||
           !resize(device.output,device.out,down_size,stats.bytes_out))return false;
        std::memcpy(device.input,jobs.data(),descriptors);
        auto data=reinterpret_cast<I*>(static_cast<unsigned char*>(device.input)+descriptors);
        for(unsigned j=0;j<jobs.size();++j)pack(parts[indices[j]].part,jobs[j],data);
        auto source=device.in+descriptors;
        void* args[]={&device.in,&source,&device.out};
        if(!device.dispatch(unsigned(jobs.size()),stats.bytes_in,stats.bytes_out,args))return false;
        for(unsigned j=0;j<jobs.size();++j){
            auto i=indices[j];auto& p=parts[i].part;
            readback(p,jobs[j],static_cast<const I*>(device.output));
            slots[i].image.publish(p,gen);
        }
        return true;
    }
};
} // namespace v3::census::bank
