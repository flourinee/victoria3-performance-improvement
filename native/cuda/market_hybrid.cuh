#pragma once
#include "market_resident.hpp"
#include "market_gpu.cuh"
#include <vector>

namespace v3::cuda_market {

// Each lane owns an entire request, including all substituted goods. A
// normalized result can depend on every row even when just one was edited.
static __global__ void apply_edits(Resident* slots, const Edit* edits, const I* values,
                                   Result* results, unsigned n) {
    const unsigned i = blockIdx.x*blockDim.x + threadIdx.x;
    if (i < n) {
        const Edit e = edits[i];
        results[i] = slots[e.slot].apply(e.mask, values+e.offset);
    }
}

// Single-owner offline executor. Dispatch a sorted prefix to the device and
// the remaining requests to OpenMP while the stream runs. A change of split,
// slot identity or any non-delta input requires a new bind and generation.
class Hybrid {
    const unsigned capacity;
    Buffer<Resident> host, gpu;
    Buffer<Edit> edits, dev_edits;
    Buffer<I> values, dev_values;
    Buffer<Result> staging, dev_output;
    std::vector<unsigned> widths;
    cudaStream_t stream{};
    Journal log{};
    U generation = 0;
    unsigned count = 0, boundary = 0;
    bool live = false, open = false, reuse = false, ready = false;
    U layout = 0;

    void require(bool condition) {
        if (!condition) {
            live = open = false;
            throw std::invalid_argument("invalid or stale hybrid market batch");
        }
    }
    static unsigned checked(unsigned n) {
        if (!n || n > max_calls) throw std::invalid_argument("invalid resident capacity");
        return n;
    }
    void cpu_part(int threads) {
        const int start = int(log.device), end = int(log.size);
        if (start == end) return;
        #pragma omp parallel for schedule(static) num_threads(threads) if(end-start>=128)
        for (int i=start;i<end;++i) {
            const Edit e=edits.ptr[i];
            staging.ptr[i]=host.ptr[e.slot].apply(e.mask,values.ptr+e.offset);
        }
    }
public:
    struct Pattern {
        U epoch;
        U serial;
        unsigned values;
    };
    explicit Hybrid(unsigned n) :
        capacity(checked(n)),host(n,true),gpu(n),edits(n,true),dev_edits(n),
        values(size_t(n)*max_rows,true),dev_values(size_t(n)*max_rows),
        staging(n,true),dev_output(n),widths(n) {
        check(cudaStreamCreateWithFlags(&stream,cudaStreamNonBlocking));
    }
    ~Hybrid() {
        cudaStreamSynchronize(stream);
        cudaStreamDestroy(stream);
    }
    void bind(const Request* input,unsigned n,unsigned split,U epoch) {
        require(input && n && n<=capacity && split<=n && epoch>generation && !open);
        live=ready=reuse=false;
        generation=epoch;
        for (unsigned i=0;i<n;++i) {
            require(host.ptr[i].bind(input[i]));
            widths[i]=input[i].count;
        }
        if (split) {
            check(cudaMemcpyAsync(gpu.ptr,host.ptr,split*sizeof(Resident),cudaMemcpyHostToDevice,stream));
            check(cudaStreamSynchronize(stream));
        }
        boundary=split;
        count=n;
        live=true;
    }
    void begin(U epoch) {
        require(live && !open && epoch==generation);
        log=Journal{edits.ptr,values.ptr,widths.data(),count,boundary,epoch};
        ++layout;
        ready=reuse=false;
        open=true;
    }
    // Reuse is an explicit promise by the producer that request IDs, row masks
    // and their order are unchanged. A new journal or rebind retires the token.
    Pattern pattern() const {
        if (!ready || open || !live) throw std::invalid_argument("no committed pattern");
        return {generation,layout,log.used};
    }
    void repeat(Pattern token, const I* replacements, unsigned n) {
        require(live && ready && !open && token.epoch==generation &&
                token.serial==layout && token.values==log.used && n==log.used &&
                (n==0 || replacements));
        if (n) std::memcpy(values.ptr, replacements, n*sizeof(I));
        open=reuse=true;
    }
    void append(unsigned slot,unsigned mask,const I* data,unsigned n) {
        require(open && !reuse && log.append(slot,mask,data,n));
    }
    size_t upload_bytes() const {
        return (reuse ? 0 : sizeof(Edit)*log.device) + sizeof(I)*log.device_values;
    }
    unsigned device_jobs() const { return log.device; }
    // Output is the caller's previous complete result array. No published
    // slot changes before both producers finish and the generation is checked.
    void commit(Result* output,unsigned n,int threads,const U& epoch) {
        require(live && open && output && n==count && threads>=1 && threads<=64 &&
                log.ok && epoch==generation);
        open=live=false;
        try {
            if (log.device) {
                if (!reuse) {
                    check(cudaMemcpyAsync(dev_edits.ptr,edits.ptr,sizeof(Edit)*log.device,
                                          cudaMemcpyHostToDevice,stream));
                }
                check(cudaMemcpyAsync(dev_values.ptr,values.ptr,sizeof(I)*log.device_values,
                                      cudaMemcpyHostToDevice,stream));
                apply_edits<<<(log.device+127)/128,128,0,stream>>>(
                    gpu.ptr,dev_edits.ptr,dev_values.ptr,dev_output.ptr,log.device);
                check(cudaGetLastError());
                check(cudaMemcpyAsync(staging.ptr,dev_output.ptr,sizeof(Result)*log.device,
                                      cudaMemcpyDeviceToHost,stream));
            }
            cpu_part(threads);
            if (log.device) check(cudaStreamSynchronize(stream));
        } catch (...) {
            cudaStreamSynchronize(stream);
            throw;
        }
        require(epoch==generation);
        for (unsigned i=0;i<log.size;++i) output[log.edits[i].slot]=staging.ptr[i];
        live=ready=true;
    }
};
} // namespace v3::cuda_market
