#pragma once
#include "producer_columns.hpp"
#include "dual_driver.hpp"

namespace v3::producer_columns {
constexpr unsigned capacity=1u<<18, limit=8192;
using Page=Ring<capacity>;
struct Measures {
    U groups{},rows{},peak{},cpu{},packing{},copied{},direct{};
    U cpu_diff{},direct_diff{},copy_diff{},splits{};
};
struct Controller {
    dual::Device dev;
    Page pages[Lanes];
    Measures stats[Lanes]{};
    I cpu[limit];
    I* staging{};
    static U now() noexcept {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return U(t.QuadPart);
    }
    bool init(unsigned ordinal) {
        if(!dev.init(ordinal,true,"producer_eval",sizeof(I)*2*(Lanes*capacity+limit),
                     sizeof(I)*limit,0))return false;
        staging=static_cast<I*>(dev.input);
        for(auto& p:pages){p.bind(staging);staging+=2*capacity;}
        return true;
    }
    bool launch(unsigned lane, unsigned start, unsigned n, bool repack) {
        auto& d=dev.d;
        auto x=dev.in, y=x+sizeof(I)*n;
        auto& p=pages[lane];
        if(repack){
            if(!d.ok(d.p_cuMemcpyHtoDAsync(x,staging,2*sizeof(I)*n,d.stream)))return false;
        }else{
            if(!d.ok(d.p_cuMemcpyHtoDAsync(x,p.x+start,sizeof(I)*n,d.stream)) ||
               !d.ok(d.p_cuMemcpyHtoDAsync(y,p.y+start,sizeof(I)*n,d.stream)))return false;
        }
        void* args[]={&x,&y,&dev.out,&n,&lane};
        return d.ok(d.p_cuLaunchKernel(dev.kernel,(n+127)/128,1,1,128,1,1,0,d.stream,args,nullptr)) &&
            d.ok(d.p_cuMemcpyDtoHAsync(dev.output,dev.out,n*sizeof(I),d.stream)) &&
            d.ok(dev.record(dev.event,d.stream)) && d.ok(dev.wait(dev.event));
    }
    // Hold the completed range across both device submissions. No copy
    // between the producer and the direct upload, even across a ring wrap.
    bool run(unsigned lane, unsigned start, unsigned n) {
        auto& p=pages[lane];
        auto& s=stats[lane];
        auto t=now();
        for(unsigned i=0;i<n;++i)cpu[i]=evaluate(lane,p.x[start+i],p.y[start+i]);
        s.cpu+=now()-t;
        for(unsigned i=0;i<n;++i)s.cpu_diff+=cpu[i]!=p.meta[start+i].expected;
        for(unsigned pass=0;pass<2;++pass){
            const bool repack=(s.groups+pass)&1;
            if(repack){
                t=now();
                std::memcpy(staging,p.x+start,sizeof(I)*n);
                std::memcpy(staging+n,p.y+start,sizeof(I)*n);
                s.packing+=now()-t;
            }
            t=now();
            if(!launch(lane,start,n,repack))return false;
            (repack?s.copied:s.direct)+=now()-t;
            auto out=static_cast<const I*>(dev.output);
            for(unsigned i=0;i<n;++i)
                (repack?s.copy_diff:s.direct_diff)+=out[i]!=p.meta[start+i].expected;
        }
        ++s.groups;s.rows+=n;s.peak=std::max<U>(s.peak,n);
        return true;
    }
    bool drain() {
        for(unsigned lane=0;lane<Lanes;++lane){
            auto& p=pages[lane];
            const U end=p.head.load(std::memory_order_acquire);
            while(p.tail.load()<end){
                if(p.skip())continue;
                auto count=p.available(limit,end);
                if(!count)break;
                const unsigned start=p.tail.load()&Page::mask;
                const unsigned first=std::min(count,capacity-start);
                if(!run(lane,start,first))return false;
                if(first<count){
                    ++stats[lane].splits;
                    if(!run(lane,0,count-first))return false;
                }
                p.release(count);
            }
        }
        return true;
    }
};
} // namespace v3::producer_columns
