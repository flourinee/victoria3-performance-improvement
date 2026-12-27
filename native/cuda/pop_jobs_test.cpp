#include "pop_jobs.hpp"
#include "../population/cnpm_fast.hpp"
#include "../population/migration_commit.hpp"
#include "../population/pop_fast.hpp"
#ifdef V3_DRIVER_TEST
#include "live_driver.hpp"
#endif
#include <cassert>
#include <cstdio>
#include <random>

namespace {
using namespace v3::pop_jobs;
namespace mig=v3::migration_commit;
namespace pol=v3::cnpm_fast;
namespace qual=v3::pop_fast::qualifications;
constexpr unsigned batch=256;
Input inputs[batch];
Output expected[batch], actual[batch];

Output reference(const Input& in) {
    const I* x=in.v;
    Output out{};
    if(in.kind==migration){
        mig::CommitGlobals g{};
        g.discrim_bonus=x[3];g.homeland_bonus=x[4];g.min_attr_diff=x[5];
        g.base_mig_mul=x[6];g.pop_mig_div=x[7];
        out.v[0]=mig::compute_pair_share_math(x[0],x[1],in.flags&1,in.flags&2,
                                             in.flags&4,in.flags&8,x[2],g);
    }else if(in.kind==support){
        pol::Accum6 a{};
        pol::accumulate_pop_exact(a,in.flags!=0,x[0],x[1],x[2],x[3],x[4],x[5]);
        out={{a.d_pop,a.d_wealth,a.d_pol,a.n_pop,a.n_wealth,a.n_pol}};
    }else{
        I zeros[lanes]{};
        int types[lanes+2]{};
        const void* ptrs[lanes];
        for(unsigned i=0;i<lanes;++i)ptrs[i]=types+i;
        qual::Result r{};
        // Choose source=scale to obtain precisely x[0] as the transfer rate.
        assert(qual::predict(r,{x+1,lanes,lanes},{zeros,lanes,lanes},{ptrs,lanes,lanes},
                             types+lanes,types+lanes+1,100000,qual::maximum,x[0]));
        for(unsigned i=0;i<lanes;i++)out.v[i]=r.right[i];
    }
    return out;
}
}
int main(){
    std::mt19937_64 rnd(529340);
#ifdef V3_DRIVER_TEST
    v3::cuda_market::live::Driver gpu;
    assert(gpu.init(0));
    assert(!gpu.run_population(0) && !gpu.run_population(batch+1));
#endif
    for(unsigned kind=0;kind<kinds;++kind){
        for(unsigned turn=0;turn<256;++turn){
            const unsigned n=turn==0?1:(turn==1?255:batch);
            for(unsigned i=0;i<n;i++){
                Input job{};
                job.kind=Kind(kind);
                if(kind==qualification){
                    job.v[0]=i<3?I(i)*50000:I(rnd()%100001);
                    for(unsigned j=1;j<=lanes;j++)
                        job.v[j]=j==1?qual::maximum*qual::scale:j==2?0:I(rnd()%(qual::maximum*qual::scale));
                }else{
                    job.flags=i%(kind==support?2u:16u);
                    for(unsigned j=0;j<(kind==support?6u:8u);j++)
                        job.v[j]=(turn&1)?I(rnd()):I(rnd()%5000000)-100000;
                    if(kind==migration && i%13==0)job.v[7]=0;
                    if(kind==support && i%7==0)job.v[3]=0;
                }
                inputs[i]=job;
                expected[i]=reference(job);
                actual[i]=compute(job);
                assert(!std::memcmp(actual+i,expected+i,sizeof(Output)));
                auto other=job;other.v[1]^=1;
                assert(job.equal(inputs[i]) && !job.equal(other));
            }
#ifdef V3_DRIVER_TEST
            std::memcpy(static_cast<void*>(gpu.host),inputs,n*sizeof(Input));
            assert(gpu.run_population(n));
            std::memcpy(actual,static_cast<void*>(gpu.results),n*sizeof(Output));
            assert(!std::memcmp(actual,expected,n*sizeof(Output)));
#endif
        }
    }
    std::puts("PASS three population jobs against qualifications, movement and migration references");
}
