#include "live_basis.hpp"
#ifdef V3_VALUE_STUDY
#include "value_pages.hpp"
#include "producer_columns.hpp"
extern "C" __global__ void producer_eval(const long long* x, const long long* y,
                                         long long* out, unsigned n, unsigned lane) {
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if(i<n)out[i]=v3::producer_columns::evaluate(lane,x[i],y[i]);
}
// Ordered on one stream. Only the controller updates the shared directory.
extern "C" __global__ void value_patch(const v3::value_study::Patch* changes,
                                      v3::value_study::Book* book, unsigned n) {
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if (i<n) book->bases[changes[i].index]=changes[i].base;
}
extern "C" __global__ void value_query(const v3::value_study::Job* jobs,
                                      const v3::value_study::Book* book, long long* out, unsigned n) {
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if (i>=n) return;
    const auto& j=jobs[i];
    const auto& b=book->bases[j.index];
    const auto& g=book->definitions[j.good];
    out[i]=g.id==b.good ? v3::value_study::evaluate(g,b,j.delta) : 0;
}
#endif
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
#include "../scheduling/resident_columns.hpp"
#include "../scheduling/need_columns.hpp"
#include "../scheduling/phase_columns.hpp"
namespace {
__device__ __forceinline__ unsigned poll_need(unsigned* ptr){
    unsigned value;
    asm volatile("ld.acquire.sys.global.u32 %0, [%1];" : "=r"(value) : "l"(ptr) : "memory");
    return value;
}
__device__ __forceinline__ void finish_need(unsigned* ptr,unsigned value){
    asm volatile("st.release.sys.global.u32 [%0], %1;" :: "l"(ptr),"r"(value) : "memory");
}
__device__ __forceinline__ unsigned long long need_time(){
    unsigned long long value;
    asm volatile("mov.u64 %0, %%globaltimer;" : "=l"(value));
    return value;
}
}

// Striped task queue. A warp takes its next ticket without waiting for
// the previous state's caller. Bank is never mapped to the game process.
extern "C" __global__ void phase_service(v3::phase::In* src,v3::phase::Bank* bank,
                                        v3::phase::Out* dst,unsigned duration){
    using namespace v3::phase;
    const unsigned t=threadIdx.x,ch=blockIdx.x;
    const auto stop=need_time()+duration;
    __shared__ unsigned long long sum[cols];
    unsigned ticket=0,serial=0;
    if(!t)ticket=dst->cursor[ch]+ch+1;
    for(;;){
        unsigned quit=0;
        if(!t){
            unsigned delay=64;
            auto* flag=&src->work[(ticket-1)&(ring-1)].ticket;
            while(poll_need(flag)!=ticket){
                if(need_time()>=stop)break;
                __nanosleep(delay);
                if(delay<2048)delay*=2;
            }
            quit=need_time()>=stop;
        }
        if(__shfl_sync(0xffffffffu,quit,0))return;
        const auto id=(__shfl_sync(0xffffffffu,ticket,0)-1)&(ring-1);
        __syncwarp();
        const auto job=src->work[id].job;
        if(job.kind==Demand){
            const auto& s=src->state[job.index];
            sum[t]=0;
            __syncwarp();
            for(unsigned i=t;i<s.count;i+=32){
                const auto& r=src->row[s.row+i];
                dst->total[s.row+i]=v3::dual::plus(r.a,r.b);
                const auto value=v3::needs::coefficient(s.rules,r);
                for(unsigned j=0;j<r.count();++j){
                    const auto& term=src->item[s.item+r.first+j];
                    atomicAdd(sum+term.key,static_cast<unsigned long long>(
                        v3::market_delta_fast::fixed_mul_100k(value,term.weight)));
                }
            }
            __syncwarp();
            bank->state[job.index].x[t]=dst->state[job.index].x[t]=I(sum[t]);
        }else follow(*src,*bank,*dst,job,t,32);
        __syncwarp();
        if(!t){
            auto& receipt=dst->done[id];
            dst->cursor[ch]+=channels;
            receipt.serial=++serial;
            finish_need(&receipt.ack,ticket);
            ticket+=channels;
        }
        __syncwarp();
    }
}

// One warp per channel. The service immediately queues another bounded
// dispatch on the same stream. Outstanding tickets survive the handoff.
extern "C" __global__ void persistent_needs(v3::needs::Requests* send,
                                            v3::needs::Replies* receive,unsigned lifetime){
    using namespace v3::needs;
    auto& request=send->slot[blockIdx.x];
    auto& reply=receive->slot[blockIdx.x];
    __shared__ unsigned long long sums[width];
    const unsigned t=threadIdx.x;
    unsigned done=0,serial=0;
    const auto end=need_time()+lifetime;
    if(!t)done=poll_need(&reply.ack);
    for(;;){
        unsigned ticket=0,quit=0;
        if(!t){
            unsigned delay=64;
            while((ticket=poll_need(&request.ticket))==done){
                if(need_time()>=end)break;
                __nanosleep(delay);
                if(delay<2048)delay*=2;
            }
            quit=need_time()>=end;
        }
        if(__shfl_sync(0xffffffffu,quit,0))return;
        __syncwarp();
        const auto& in=request.payload;
        for(unsigned k=t;k<in.cols;k+=32)sums[k]=0;
        __syncwarp();
        for(unsigned i=t;i<in.rows;i+=32){
            const auto& r=in.row[i];
            const auto coefficient_value=coefficient(in.rules,r);
            for(unsigned j=0;j<r.count();++j){
                const auto& item=in.item[r.first+j];
                const auto term=v3::market_delta_fast::fixed_mul_100k(coefficient_value,item.weight);
                atomicAdd(sums+item.key,static_cast<unsigned long long>(term));
            }
        }
        __syncwarp();
        for(unsigned k=t;k<in.cols;k+=32)reply.answer.x[k]=I(sums[k]);
        __syncwarp();
        if(!t){
            done=ticket;
            reply.serial=++serial;
            finish_need(&reply.ack,done);
        }
        __syncwarp();
    }
}
// Each add is modulo 2^64, exactly as the state accumulator. Rounding
// happens before the reduction. No partial result crosses the PCIe link.
extern "C" __global__ void state_needs(const v3::needs::Wire* wire,void*,v3::needs::Results* out){
    using namespace v3::needs;
    const auto& job=wire->jobs[blockIdx.x];
    __shared__ unsigned long long sums[width];
    const unsigned t=threadIdx.x;
    if(t<job.cols)sums[t]=0;
    __syncthreads();
    for(unsigned i=t;i<job.rows;i+=blockDim.x){
        const U* a=wire->words+job.row+5*i;
        const Row row{I(a[0]),I(a[1]),I(a[2]),I(a[3]),unsigned(a[4]),unsigned(a[4]>>32)};
        const I k=coefficient(job.rules,row);
        for(unsigned j=0;j<row.count();++j){
            const auto* item=wire->words+job.items+2*(row.first+j);
            const I term=v3::market_delta_fast::fixed_mul_100k(k,I(item[0]));
            atomicAdd(sums+unsigned(item[1]),static_cast<unsigned long long>(term));
        }
    }
    __syncthreads();
    if(t<job.cols)out->value[job.out+t]=I(sums[t]);
}
namespace res=v3::resident;
extern "C" __global__ void resident_patch(const res::Packet* p,res::Store* s,res::Result*){
    res::apply(*p,*s,blockIdx.x*blockDim.x+threadIdx.x);
}
extern "C" __global__ void resident_main(const res::Packet* p,res::Store* s,res::Result* out){
    res::produce(*p,*s,*out,blockIdx.x*blockDim.x+threadIdx.x);
}
extern "C" __global__ void resident_score(const res::Packet* p,res::Store* s,res::Result* out){
    res::consume(*p,*s,*out,blockIdx.x*blockDim.x+threadIdx.x);
}
#include "../scheduling/census.hpp"
#include "../scheduling/census_mask.hpp"
#include "../scheduling/census_bank.hpp"
extern "C" __global__ void census_resident(const v3::census::bank::Job* jobs,
                                            const v3::census::I* input,
                                            v3::census::I* output){
    const auto job=jobs[blockIdx.x];
    v3::census::bank::patch(job,input,output,threadIdx.x,blockDim.x);
    __syncthreads();
    v3::census::bank::compute(job,threadIdx.x,blockDim.x);
    __syncthreads();
    v3::census::bank::emit(job,output,threadIdx.x,blockDim.x);
}
extern "C" __global__ void census_sparse(const v3::census::sparse::Packet* in,
                                         v3::census::sparse::Reply* out){
    v3::census::sparse::column(*in,*out,blockIdx.x,threadIdx.x);
}
extern "C" __global__ void census_columns(const v3::census::Input* in,v3::census::Output* out){
    v3::census::column(*in,*out,blockIdx.x,threadIdx.x);
}
#include "../scheduling/dual_columns.hpp"
extern "C" __global__ void dual_columns(const v3::dual::Wave* wave,v3::dual::I* pages,
                                       v3::dual::Output* result){
    for(unsigned i=threadIdx.x;i<wave->part[blockIdx.x].h.n;i+=blockDim.x)
        v3::dual::execute(*wave,blockIdx.x,i,pages,*result);
}
#include "upstream.hpp"
#include "hot_batch.hpp"
namespace hot=v3::hot;
extern "C" __global__ void hot_segments(const hot::Input* p, hot::Results* output) {
    const auto d=p->parts[blockIdx.x];
    const unsigned t=threadIdx.x, i=t+d.first;
    if(!(d.mask&p->mask))return;
    if(!(d.mask&hot::Score)){
        hot::other(*p,d,i,*output);
        return;
    }
    __shared__ hot::Best winners[hot::tile];
    winners[t]=i<d.rows?hot::value(*p,d,i):hot::none();
    __syncthreads();
    for(unsigned stride=hot::tile/2;stride;stride/=2){
        if(t<stride)winners[t]=hot::best(winners[t],winners[t+stride]);
        __syncthreads();
    }
    if(!t){
        auto out=output->y+d.out+2*(d.first/hot::tile);
        out[0]=winners[0].score;
        out[1]=winners[0].index;
    }
}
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
