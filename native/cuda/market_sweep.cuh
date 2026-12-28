#pragma once
#include "market_hybrid.cuh"
#include <array>

namespace v3::cuda_market {

// A producer may submit multiple independent valuations against the same
// snapshot. Exactly one known order per request varies; all other inputs,
// including the target set, are immutable until the next binding.
struct SweepChange { I target,total,sum; };
struct SweepBase { I target,total,sum; };
struct SweepSeed {
    U sum;
    unsigned width, column;
    bool positive;
};

static __global__ void project_sweep(const ResidentRow* rows,const SweepSeed* seeds,
                                     const I* orders,SweepChange* out,unsigned n,unsigned length){
    const auto i=blockIdx.x*blockDim.x+threadIdx.x;
    if(i>=length)return;
    const auto seed=seeds[i];
    const auto& changed=rows[seed.column*n+i];
    const auto next=Resident::price(changed,orders[i]);
    const I sum=I(seed.sum-U(changed.current)+U(next));
    U total=0,target=0;
    if(seed.positive && sum>0) {
        for(unsigned j=0;j<seed.width;++j){
            const auto& row=rows[j*n+i];
            const U value=U(Resident::contribution(row,j==seed.column?next:row.current,sum));
            total+=value;
            if(row.target)target+=value;
        }
    }
    out[i]={I(target),I(total),sum};
}

// One graph per independent range. Buffers outlive the graph and completion
// event. Flags, sizes and addresses remain fixed for the whole binding.
struct SweepShard {
    cudaStream_t stream{};
    cudaEvent_t ready{};
    cudaGraphExec_t plan{};
    unsigned offset{},n{};
    SweepShard()=default;
    SweepShard(const SweepShard&)=delete;
    SweepShard& operator=(const SweepShard&)=delete;
    ~SweepShard(){
        if(stream)cudaStreamSynchronize(stream);
        if(plan)cudaGraphExecDestroy(plan);
        if(ready)cudaEventDestroy(ready);
        if(stream)cudaStreamDestroy(stream);
    }
    template<class Input,class Output,class Kernel>
    void capture(unsigned count,unsigned part,Input* host,Input* device,Output* result,
                 Output* staging,Kernel launch) {
        offset=count*part/3;
        n=count*(part+1)/3-offset;
        if(!n)return;
        check(cudaStreamCreateWithFlags(&stream,cudaStreamNonBlocking));
        check(cudaEventCreateWithFlags(&ready,cudaEventDisableTiming));
        check(cudaStreamBeginCapture(stream,cudaStreamCaptureModeThreadLocal));
        cudaGraph_t graph{};
        auto status=cudaMemcpyAsync(device+offset,host+offset,n*sizeof(Input),cudaMemcpyHostToDevice,stream);
        if(status==cudaSuccess){
            launch(offset,n,stream);
            status=cudaGetLastError();
        }
        if(status==cudaSuccess)
            status=cudaMemcpyAsync(staging+offset,result+offset,n*sizeof(Output),cudaMemcpyDeviceToHost,stream);
        const auto ended=cudaStreamEndCapture(stream,&graph);
        if(status==cudaSuccess && ended==cudaSuccess)
            status=cudaGraphInstantiate(&plan,graph,0);
        if(graph)cudaGraphDestroy(graph);
        check(ended);
        check(status);
    }
    void submit()const{
        if(!n)return;
        check(cudaGraphLaunch(plan,stream));
        check(cudaEventRecord(ready,stream));
    }
    void complete()const{if(n)check(cudaEventSynchronize(ready));}
};

// No mutable shared device slots. A distinct pinned input, output and
// captured graph per shard lets CPU extraction overlap earlier transfers.
class Sweep {
    unsigned count;
    U generation;
    std::vector<SweepBase> bases;
    std::vector<unsigned> columns;
    Buffer<ResidentRow> rows;
    Buffer<SweepSeed> seeds;
    Buffer<I> host, orders;
    Buffer<SweepChange> result, staging;
    std::array<SweepShard,3> shards{};
    bool active=true;
    static unsigned checked(unsigned n,U epoch){
        if(!n || n>max_calls || !epoch)throw std::invalid_argument("invalid sweep binding");
        return n;
    }
public:
    Sweep(const Request* src, const unsigned* edited,unsigned n,U epoch):
        count(checked(n,epoch)),generation(epoch),bases(n),columns(n),
        rows(size_t(n)*max_rows),seeds(n),host(n,true),orders(n),result(n),staging(n,true) {
        if(!src || !edited)throw std::invalid_argument("missing sweep inputs");
        std::vector<ResidentRow> transposed(size_t(n)*max_rows);
        std::vector<SweepSeed> initial(n);
        for(unsigned i=0;i<n;++i){
            Resident slot{};
            if(!slot.bind(src[i]) || edited[i]>=slot.count)
                throw std::invalid_argument("invalid sweep column");
            columns[i]=edited[i];
            bases[i]={I(slot.original_target),I(slot.original_total),I(slot.original_sum)};
            initial[i]={slot.current_sum,slot.count,edited[i],I(slot.original_sum)>0};
            for(unsigned j=0;j<slot.count;++j)transposed[j*n+i]=slot.row[j];
        }
        check(cudaMemcpy(rows.ptr,transposed.data(),transposed.size()*sizeof(ResidentRow),cudaMemcpyHostToDevice));
        check(cudaMemcpy(seeds.ptr,initial.data(),n*sizeof(SweepSeed),cudaMemcpyHostToDevice));
        for(unsigned k=0;k<3;++k){
            shards[k].capture(n,k,host.ptr,orders.ptr,result.ptr,staging.ptr,
                [&](unsigned i,unsigned len,cudaStream_t stream){
                    project_sweep<<<(len+127)/128,128,0,stream>>>(
                        rows.ptr+i,seeds.ptr+i,orders.ptr+i,result.ptr+i,n,len);
                });
        }
    }
    Sweep(const Sweep&)=delete;
    Sweep& operator=(const Sweep&)=delete;

    // Pass the current generation, not a cached value. The owner alone
    // advances it. Do not write any caller output on a stale or failed batch.
    void run(const Request* input,Result* output,unsigned n,int threads,const U& epoch){
        if(!active || !input || !output || n!=count || threads<1 || threads>64 || epoch!=generation)
            throw std::invalid_argument("invalid or stale sweep");
        active=false;
        for(auto& s:shards){
            if(!s.n)continue;
            const int last=int(s.offset+s.n);
            #pragma omp parallel for schedule(static) num_threads(threads) if(s.n>=128)
            for(int i=int(s.offset);i<last;++i)
                host.ptr[i]=input[i].rows[columns[i]].delta;
            s.submit();
        }
        for(auto& s:shards)s.complete();
        if(epoch!=generation)throw std::invalid_argument("sweep expired before publication");
        #pragma omp parallel for schedule(static) num_threads(threads) if(n>=128)
        for(int i=0;i<int(n);++i){
            const auto& b=bases[i];
            const auto& change=staging.ptr[i];
            const bool ok=b.sum>0 && change.sum>0;
            output[i]={ok?b.target:0,change.target,ok?b.total:0,change.total,b.sum,change.sum};
        }
        active=true;
    }
};
} // namespace v3::cuda_market
