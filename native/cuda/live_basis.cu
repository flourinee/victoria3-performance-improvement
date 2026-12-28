#include "live_basis.hpp"
using namespace v3::cuda_market::live;

extern "C" __global__ void prepare_market(const Key* input, Basis* output, unsigned n) {
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if(i<n)output[i].prepare(input[i]);
}

// Full-order hits only consume two values per row and four totals.
// The sorted index is immutable until the worker's stream completes.
extern "C" __global__ void prepare_orders(const PacketHeader* header, Totals* sums, unsigned n) {
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if(i>=n) return;
    const PacketHeader h=header[i];
    const auto rows=reinterpret_cast<const Fixed*>(header+n);
    auto pairs=reinterpret_cast<Pair*>(sums+n);
    Basis b;
    b.prepare(KeyView{h.divisor,h.count,rows+h.first});
    sums[i]={b.sum,b.total,b.next_sum,b.next_total};
    for(unsigned j=0;j<h.count;j++) pairs[h.first+j]={b.rows[j].clamped,b.rows[j].next};
}


// Population jobs use the same device buffers and stream as the market.
// The caller batches a single kind per launch.
#include "pop_jobs.hpp"
extern "C" __global__ void population_values(const v3::pop_jobs::Input* in,
                                             v3::pop_jobs::Output* out,unsigned count) {
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if(i<count) out[i]=v3::pop_jobs::compute(in[i]);
}

#include "market_packet.hpp"
namespace mp = v3::cuda_market::live::pipe;

// One dependency edge for the entire batch: every changed static row is
// available before any order reads it, including duplicates within this batch.
extern "C" __global__ void update_market_rows(const mp::Packet* p,mp::Base* resident) {
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if(i>=p->updates)return;
    const auto* h=reinterpret_cast<const PacketHeader*>(p+1);
    const auto* refs=reinterpret_cast<const mp::Ref*>(h+p->count);
    const auto* updates=reinterpret_cast<const mp::Patch*>(refs+p->rows);
    resident[updates[i].slot]=updates[i].data;
}

struct ResidentView {
    const mp::Base* base;
    const mp::Ref* ref;
    __host__ __device__ Fixed operator[](unsigned i) const noexcept {
        const auto& b=base[ref[i].slot];
        return {b.original,b.state,b.weight,b.minimum,b.maximum,b.price,ref[i].order};
    }
};
struct OrderView { v3::cuda_market::I divisor; unsigned count; ResidentView rows; };

extern "C" __global__ void project_market_orders(const mp::Packet* p,const mp::Base* resident,Totals* out) {
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if(i>=p->count)return;
    const auto* headers=reinterpret_cast<const PacketHeader*>(p+1);
    const auto& h=headers[i];
    const auto* refs=reinterpret_cast<const mp::Ref*>(headers+p->count);
    Basis b;
    b.prepare(OrderView{h.divisor,h.count,{resident,refs+h.first}});
    out[i]={b.sum,b.total,b.next_sum,b.next_total};
    auto* pairs=reinterpret_cast<Pair*>(out+p->count);
    for(unsigned j=0;j<h.count;++j)pairs[h.first+j]={b.rows[j].clamped,b.rows[j].next};
}

#ifdef V3_ORDERED_BATCH
#include "upstream.hpp"
namespace up=v3::upstream;
// One independent packet per CTA, one dispatch for a wave of already offered
// slots. Only numeric buffers registered by the worker are device-visible.
extern "C" __global__ void upstream_group(up::Work wave) {
    const auto part=wave.parts[blockIdx.x];
    const auto& p=*part.input;
    __shared__ up::First factors[up::group_pairs];
    if(p.s.kind==up::Navy){
        for(unsigned i=threadIdx.x;i<p.s.keys*p.s.cols;i+=blockDim.x)
            factors[i]=up::first(p,i);
        __syncthreads();
    }
    for(unsigned i=threadIdx.x;i<part.jobs;i+=blockDim.x)
        up::calculate(p,factors,*part.output,i);
}
extern "C" __global__ void upstream_basis(const up::Packet* p,up::First* basis,up::I* states) {
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if(p->s.kind==up::Market){
        if(i<p->s.rows*p->s.cols){
            const auto index=up::U(p->x[i/p->s.cols]);
            const unsigned change=unsigned(index>>32), j=i%p->s.cols;
            if(change)states[unsigned(index)*up::stride+j]=p->x[p->s.rows+(change-1)*p->s.cols+j];
        }
        return;
    }
    if(p->s.kind==up::Modifier){
        if(i<p->s.keys){
            const auto* update=p->x+2*p->s.rows+3*i;
            basis[up::max_words+update[0]].value=up::plus(update[1],update[2]);
        }
        return;
    }
    if(i<p->s.keys*p->s.cols)basis[i]=up::first(*p,i);
}
extern "C" __global__ void upstream_compute(const up::Packet* p,const up::First* basis,up::I* states,up::Output* out) {
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if(p->s.kind==up::Market && p->s.keys){
        if(i<p->s.cols){
            up::I sum=0;
            for(unsigned row=0;row<p->s.rows;row++)
                sum=up::plus(sum,states[unsigned(p->x[row])*up::stride+i]);
            out->y[i]=sum;
        }
        return;
    }
    if(p->s.kind==up::Modifier){
        if(i<p->s.rows)
            out->y[i]=up::fixed_mul_100k(p->x[2*i],basis[up::max_words+p->x[2*i+1]].value);
        return;
    }
    if(i<p->s.jobs())up::calculate(*p,basis,*out,i);
}
#include "ordered_values.hpp"
namespace ordered=v3::cuda_market::ordered;
extern "C" __global__ void score_orders(const ordered::Header* input,ordered::Answer* output,unsigned count) {
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if(i<count)output[i]=ordered::project(input,count,i);
}
#include "ordered_resident.hpp"
namespace split=ordered::split;
extern "C" __global__ void build_order_bases(const split::Packet* p,split::Device* table) {
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    split::prepare(*p,*table,i);
}
extern "C" __global__ void apply_order_deltas(const split::Packet* p,const split::Device* table,
                                               ordered::Answer* output,split::Quote* spare) {
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if(i<p->size){
        output[i]=split::finish(*p,*table,i);
        if(spare)spare[i]=table->price[p->orders()[i].price];
    }
}
#endif
