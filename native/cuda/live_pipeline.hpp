#pragma once
#include "live_driver.hpp"
#include "market_packet.hpp"
#include <new>

namespace v3::cuda_market::live::pipe {
// Optional capabilities are resolved only for a pipeline run. The original
// synchronous worker remains available without the graph API.
struct Api {
#define V3_PIPE_EVENTS(X) X(cuEventCreate) X(cuEventDestroy) X(cuEventRecord) \
    X(cuEventQuery) X(cuEventSynchronize)
#define V3_PIPE_GRAPHS(X) X(cuStreamBeginCapture) X(cuStreamEndCapture) \
    X(cuGraphInstantiate) X(cuGraphLaunch) X(cuGraphExecDestroy) X(cuGraphDestroy)
#define V3_DECLARE(name) decltype(&::name) p_##name{};
    V3_PIPE_EVENTS(V3_DECLARE)
    V3_PIPE_GRAPHS(V3_DECLARE)
#undef V3_DECLARE
    CUfunction update{}, project{};
    bool graphs{};
    bool init(Driver& d,bool capture) noexcept {
        graphs=capture;
#define V3_STR_I(a) #a
#define V3_STR(a) V3_STR_I(a)
#define V3_RESOLVE(name) { auto address=GetProcAddress(d.dll,V3_STR(name)); \
    if(!address){ d.error=-22; return false; } std::memcpy(&p_##name,&address,sizeof(address)); }
        V3_PIPE_EVENTS(V3_RESOLVE)
        if(graphs){ V3_PIPE_GRAPHS(V3_RESOLVE) }
#undef V3_RESOLVE
#undef V3_STR
#undef V3_STR_I
#undef V3_PIPE_EVENTS
#undef V3_PIPE_GRAPHS
        return d.ok(d.p_cuModuleGetFunction(&update,d.module,"update_market_rows")) &&
               d.ok(d.p_cuModuleGetFunction(&project,d.module,"project_market_orders"));
    }
};

struct Lane {
    static constexpr unsigned classes=12;
    Directory directory{};
    CUstream stream{};
    CUevent done{};
    CUgraphExec graphs[classes][classes]{};
    CUdeviceptr input{},resident{},output{};
    Packet* packet{};
    Totals* totals{};
    Key host[batch_limit]{};
    Basis results[batch_limit]{};
    size_t upload{},download{};
    bool busy{},failed{};
    unsigned created{},replayed{};

    bool init(Driver& d,Api& api) noexcept {
        if(!d.ok(d.p_cuStreamCreate(&stream,CU_STREAM_NON_BLOCKING)) ||
           !d.ok(api.p_cuEventCreate(&done,CU_EVENT_DISABLE_TIMING)) ||
           !d.ok(d.p_cuMemAlloc(&input,input_limit)) ||
           !d.ok(d.p_cuMemAlloc(&resident,sizeof(Base)*(slots+row_limit))) ||
           !d.ok(d.p_cuMemAlloc(&output,result_limit)) ||
           !d.ok(d.p_cuMemAllocHost(reinterpret_cast<void**>(&packet),input_limit)) ||
           !d.ok(d.p_cuMemAllocHost(reinterpret_cast<void**>(&totals),result_limit)))return false;
        std::memset(packet,0,input_limit);
        return true;
    }
    void release(Driver& d,Api& api) noexcept {
        if(stream)d.p_cuStreamSynchronize(stream);
        for(auto& row:graphs)for(auto& graph:row)if(graph)api.p_cuGraphExecDestroy(graph);
        if(done)api.p_cuEventDestroy(done);
        if(input)d.p_cuMemFree(input);
        if(resident)d.p_cuMemFree(resident);
        if(output)d.p_cuMemFree(output);
        if(packet)d.p_cuMemFreeHost(packet);
        if(totals)d.p_cuMemFreeHost(totals);
        if(stream)d.p_cuStreamDestroy(stream);
    }
    static unsigned bucket(size_t& bytes,size_t limit) noexcept {
        unsigned index=0;
        size_t rounded=256;
        while(rounded<bytes){ rounded*=2;++index; }
        bytes=rounded<limit ? rounded : limit;
        return index;
    }
    bool enqueue(Driver& d,Api& api) noexcept {
        void* first[]={&input,&resident};
        void* second[]={&input,&resident,&output};
        const unsigned limit=1+unsigned(upload/sizeof(Patch));
        return d.ok(d.p_cuMemcpyHtoDAsync(input,packet,upload,stream)) &&
               d.ok(d.p_cuLaunchKernel(api.update,(limit+127)/128,1,1,128,1,1,0,stream,first,nullptr)) &&
               d.ok(d.p_cuLaunchKernel(api.project,(batch_limit+63)/64,1,1,64,1,1,0,stream,second,nullptr)) &&
               d.ok(d.p_cuMemcpyDtoHAsync(totals,output,download,stream));
    }
    bool launch(Driver& d,Api& api) noexcept {
        if(!api.graphs)return enqueue(d,api);
        // Capture a finite set of byte budgets. All addresses are lane-local
        // and fixed. Actual counts come from the header, including on replay.
        const unsigned a=bucket(upload,input_limit);
        const unsigned b=bucket(download,result_limit);
        if(a>=classes || b>=classes){ d.error=-25;return false; }
        auto& executable=graphs[a][b];
        if(!executable) {
            if(!d.ok(api.p_cuStreamBeginCapture(stream,CU_STREAM_CAPTURE_MODE_THREAD_LOCAL)))return false;
            const bool recorded=enqueue(d,api);
            CUgraph graph{};
            const auto rc=api.p_cuStreamEndCapture(stream,&graph);
            if(!recorded || !d.ok(rc) || !graph){
                if(graph)api.p_cuGraphDestroy(graph);
                if(!d.error)d.error=-26;
                return false;
            }
            const bool ok=d.ok(api.p_cuGraphInstantiate(&executable,graph,0));
            api.p_cuGraphDestroy(graph);
            if(!ok)return false;
            ++created;
        } else ++replayed;
        return d.ok(api.p_cuGraphLaunch(executable,stream));
    }
    bool submit(Driver& d,Api& api,unsigned n,U epoch) noexcept {
        if(busy || failed || !packet || !directory.pack(host,n,epoch,packet)){
            d.error=-23; return false;
        }
        upload=bytes_in(*packet);
        download=bytes_out(*packet);
        if(!launch(d,api) || !d.ok(api.p_cuEventRecord(done,stream))){
            // The directory now describes an unconfirmed device state.
            failed=true;return false;
        }
        busy=true;
        return true;
    }
    enum class Poll { pending, complete, error };
    Poll poll(Driver& d,Api& api,bool wait=false) noexcept {
        if(!busy || failed){ d.error=-24;return Poll::error; }
        const auto rc=wait ? api.p_cuEventSynchronize(done) : api.p_cuEventQuery(done);
        if(!wait && rc==CUDA_ERROR_NOT_READY)return Poll::pending;
        if(!d.ok(rc)){failed=true;return Poll::error;}
        const auto n=packet->count;
        const auto* h=reinterpret_cast<const PacketHeader*>(packet+1);
        const auto* pairs=reinterpret_cast<const Pair*>(totals+n);
        for(unsigned i=0;i<n;++i) {
            auto& v=results[i];
            const auto& t=totals[i];
            v.sum=t.sum;v.total=t.total;v.next_sum=t.next_sum;v.next_total=t.next_total;
            for(unsigned j=0;j<h[i].count;++j) {
                const auto& p=pairs[h[i].first+j];
                v.rows[j].clamped=p.clamped;
                v.rows[j].next=p.next;
            }
        }
        busy=false;
        return Poll::complete;
    }
};

struct Pipeline {
    Driver& driver;
    Api api{};
    Lane* buffers{};
    explicit Pipeline(Driver& d) noexcept : driver(d) {}
    Pipeline(const Pipeline&)=delete;
    Pipeline& operator=(const Pipeline&)=delete;
    bool init(bool graphs) noexcept {
        if(!api.init(driver,graphs))return false;
        buffers=new(std::nothrow) Lane[lanes];
        if(!buffers){driver.error=-21;return false;}
        for(unsigned i=0;i<lanes;++i)if(!buffers[i].init(driver,api))return false;
        return true;
    }
    ~Pipeline(){
        if(buffers)for(unsigned i=0;i<lanes;++i)buffers[i].release(driver,api);
        delete[] buffers;
    }
};
} // namespace v3::cuda_market::live::pipe
