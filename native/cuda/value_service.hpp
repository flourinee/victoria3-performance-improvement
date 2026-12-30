#pragma once
#include "dual_driver.hpp"
#include "value_bank.hpp"
#include <atomic>
#include <bit>
#include <memory>
#include <unordered_map>

namespace v3::value_study {
// Bounded, single-consumer queue. Rows have already been consumed in game.
// A full queue loses observations, never delays simulation or replays writes.
struct Feed {
    static constexpr U size=131072;
    struct Cell { Row value{}; std::atomic<bool> ready{}; };
    Cell cells[size]{};
    std::atomic<U> head{}, tail{}, dropped{};
    void offer(const Row& r) noexcept {
        auto h=head.load(std::memory_order_relaxed);
        for (;;) {
            const U t=tail.load(std::memory_order_acquire);
            if(h<t || h-t>=size) { ++dropped; return; }
            if(head.compare_exchange_weak(h,h+1,std::memory_order_relaxed)) break;
        }
        auto& c=cells[h%size];
        c.value=r;
        c.ready.store(true,std::memory_order_release);
    }
};

struct Audit {
    U calls{}, cpu_ticks{}, gpu_ticks{}, full_ticks{}, pack_ticks{}, up{}, down{}, full_up{};
    U compared[Kinds]{}, errors[Kinds]{}, cpu_errors[Kinds]{}, full_errors[Kinds]{}, mixed{}, largest{}, luid{};
    int fault{};
};
struct Service {
    dual::Device dev;
    CUfunction patch{};
    Bank bank;
    Audit stats;
    Row work[batch]{};
    Job jobs[batch]{};
    Patch changes[batch]{};
    I answers[batch]{};
    bool track_pairs{};
    U pairs[8]{}, by_source[4]{};
    std::unordered_map<U,unsigned> masks;
    static U now() { LARGE_INTEGER v; QueryPerformanceCounter(&v); return U(v.QuadPart); }
    bool init(unsigned device) {
        if (!dev.init(device,true,"value_query",batch*(sizeof(Job)+sizeof(Patch))+goods*sizeof(Good),
                      batch*sizeof(I),sizeof(Book)) ||
            !dev.d.ok(dev.d.p_cuModuleGetFunction(&patch,dev.d.module,"value_patch")))return false;
        stats.luid=dev.luid;
        return true;
    }

    // Reuse the same kernel and submit only changed bases. The full-upload
    // control writes into a separate book, so it cannot seed a resident hit.
    CUdeviceptr control{};
    ~Service() {
        if(control) { dev.d.p_cuStreamSynchronize(dev.d.stream);dev.d.p_cuMemFree(control); }
    }
    bool submit(unsigned n, bool full) {
        auto& d=dev.d;
        if(full && !control && !d.ok(d.p_cuMemAlloc(&control,sizeof(Book))))return false;
        auto target=full?control:dev.pages;
        auto* in=static_cast<Job*>(dev.input);
        auto* p=reinterpret_cast<Patch*>(in+n);
        const unsigned count=full?n:bank.writes;
        if(full){
            for(unsigned i=0;i<n;++i){
                in[i]={work[i].delta,i,work[i].base.good};
                p[i]={work[i].base,i,0};
            }
        }else{
            std::memcpy(in,jobs,sizeof(Job)*n);
            std::memcpy(p,changes,sizeof(Patch)*count);
        }
        const size_t bytes=sizeof(Job)*n+sizeof(Patch)*count;
        if(!d.ok(d.p_cuMemcpyHtoDAsync(dev.in,in,bytes,d.stream)))return false;
        if(full || bank.refresh) {
            auto* defs=p+count;
            std::memcpy(defs,bank.defs,sizeof(bank.defs));
            if(!d.ok(d.p_cuMemcpyHtoDAsync(target,defs,sizeof(bank.defs),d.stream)))return false;
        }
        (full?stats.full_up:stats.up)+=bytes+((full||bank.refresh)?sizeof(bank.defs):0);
        if(count) {
            auto patches=dev.in+sizeof(Job)*n;
            unsigned m=count;
            void* args[]={&patches,&target,&m};
            if(!d.ok(d.p_cuLaunchKernel(patch,(m+127)/128,1,1,128,1,1,0,d.stream,args,nullptr)))return false;
        }
        void* args[]={&dev.in,&target,&dev.out,&n};
        if(!d.ok(d.p_cuLaunchKernel(dev.kernel,(n+127)/128,1,1,128,1,1,0,d.stream,args,nullptr)) ||
           !d.ok(d.p_cuMemcpyDtoHAsync(dev.output,dev.out,n*sizeof(I),d.stream)) ||
           !d.ok(dev.record(dev.event,d.stream)) || !d.ok(dev.wait(dev.event)))return false;
        return true;
    }

    bool compare(unsigned n) {
        unsigned mask=0;
        auto start=now();
        for(unsigned i=0;i<n;++i) {
            const auto& r=work[i];
            answers[i]=evaluate(r.definition,r.base,r.delta);
        }
        stats.cpu_ticks+=now()-start;
        start=now();
        bank.begin();
        for(unsigned i=0;i<n;++i){
            const auto& r=work[i];
            if(!bank.add(r,jobs[i],changes))return false;
            mask|=1u<<r.base.kind;
        }
        stats.pack_ticks+=now()-start;
        for(unsigned turn=0;turn<2;++turn){
            const bool full=(turn+stats.calls)%2;
            start=now();
            if(!submit(n,full))return false;
            (full?stats.full_ticks:stats.gpu_ticks)+=now()-start;
            const auto* out=static_cast<const I*>(dev.output);
            for(unsigned i=0;i<n;++i) {
                const auto k=work[i].base.kind;
                if(full) stats.full_errors[k]+=out[i]!=work[i].native;
                else {
                    ++stats.compared[k];
                    stats.errors[k]+=out[i]!=work[i].native;
                    stats.cpu_errors[k]+=answers[i]!=work[i].native;
                }
            }
        }
        ++stats.calls;
        stats.mixed+=mask==7;
        if(n>stats.largest)stats.largest=n;
        stats.down+=sizeof(I)*n;
        if(track_pairs){
            for(unsigned i=0;i<n;++i){
                const auto& b=work[i].base;
                if(b.kind==World){
                    ++by_source[b.route];
                    if(b.route<2)continue; // World market members have a separate identity space.
                }
                const U key=(U(b.owner)<<32)|b.good;
                auto& mask=masks[key];
                if(mask)--pairs[mask];
                mask|=1u<<b.kind;
                ++pairs[mask];
            }
        }
        return true;
    }
    bool drain(Feed& feed) {
        auto at=feed.tail.load();
        const auto end=feed.head.load();
        while(at<end) {
            unsigned n=0;
            while(at<end && n<batch){
                auto& c=feed.cells[at%Feed::size];
                if(!c.ready.load(std::memory_order_acquire))break;
                work[n++]=c.value;
                c.ready.store(false,std::memory_order_release);
                ++at;
            }
            if(!n)break;
            feed.tail.store(at,std::memory_order_release);
            if(!compare(n))return false;
        }
        return true;
    }
};
}
