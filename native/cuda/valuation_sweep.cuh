#pragma once
#include "market_sweep.cuh"
#include <random>
#include <chrono>
#include <algorithm>
#include <cstdio>

namespace v3::cuda_market {
// Controlled counterfactual for a batch of investment estimates. The market
// and state inputs must be invariant across the whole sweep. Only the two
// order deltas change. No real-time callback is implied by this model.
struct Valuation {
    I den,num;
    __host__ __device__ I with(Valuation extra)const noexcept {
        const I d=I(U(den)+U(extra.den));
        return d<=0 ? market::kFixedScale : market::fixed_div_100k(I(U(num)+U(extra.num)),d);
    }
};
static __global__ void price_changes(const Valuation* base,const Valuation* changes,I* ratios,unsigned n){
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if(i<n)ratios[i]=base[i].with(changes[i]);
}

inline void valuation_sweep(unsigned n,int threads){
    using Clock=std::chrono::steady_clock;
    std::mt19937_64 random(1878);
    std::vector<Valuation> base(n);
    Buffer<Valuation> inputs(n,true),delta(n),resident(n);
    Buffer<I> results(n),out(n,true);
    std::vector<I> oracle(n),cpu(n);
    for(unsigned i=0;i<n;++i) {
        const I share=I(random()%100001);
        const auto component=[&]{
            const I local=I(random()%5000000),market_value=I(random()%20000000);
            if(i%9==0)return local;
            return I(U(market::fixed_mul_100k(share,market_value))+
                     U(market::fixed_mul_100k(market::kFixedScale-share,local)));
        };
        base[i]={component(),component()};
        if(i%17==0)base[i].den=0;
        if(i%31==0)base[i].num=I(random());
    }
    const auto start=Clock::now();
    check(cudaMemcpy(resident.ptr,base.data(),n*sizeof(Valuation),cudaMemcpyHostToDevice));
    std::array<SweepShard,3> shards;
    for(unsigned k=0;k<3;++k) {
        shards[k].capture(n,k,inputs.ptr,delta.ptr,results.ptr,out.ptr,
            [&](unsigned i,unsigned len,cudaStream_t stream){
                price_changes<<<(len+127)/128,128,0,stream>>>(
                    resident.ptr+i,delta.ptr+i,results.ptr+i,len);
            });
    }
    const auto bind=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
    std::array<std::array<double,15>,2> times{};
    for(int pass=0;pass<17;++pass) {
        for(unsigned i=0;i<n;++i){
            const Valuation v{I(random()%500000)-100000,I(random()%500000)-100000};
            inputs.ptr[i]=v;
            const I d=I(U(base[i].den)+U(v.den));
            oracle[i]=d>0 ? market::fixed_div_100k(I(U(base[i].num)+U(v.num)),d) : market::kFixedScale;
        }
        for(int p=0;p<2;++p){
            const int device=(p+pass)%2;
            const auto t=Clock::now();
            if(device){
                for(auto& s:shards)s.submit();
                for(auto& s:shards)s.complete();
            }else{
                #pragma omp parallel for schedule(static) num_threads(threads) if(n>=128)
                for(int i=0;i<int(n);++i)cpu[i]=base[i].with(inputs.ptr[i]);
            }
            const auto us=std::chrono::duration<double,std::micro>(Clock::now()-t).count();
            if(std::memcmp(oracle.data(),device ? out.ptr : cpu.data(),sizeof(I)*n))
                throw std::runtime_error("valuation sweep mismatch");
            if(pass>=2)times[device][pass-2]=us;
        }
    }
    for(auto& t:times)std::sort(t.begin(),t.end());
    std::printf("valuation n=%u bind_us=%.3f cpu_us=%.3f graph3_us=%.3f bytes=%zu mismatches=0\n",
                n,bind,times[0][7],times[1][7],n*(sizeof(Valuation)+sizeof(I)));
}
} // namespace v3::cuda_market
