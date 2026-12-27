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
