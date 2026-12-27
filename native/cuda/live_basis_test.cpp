// Independent CPU/GPU basis check, without running the game. Compile with
// V3_DRIVER_TEST only when the live PTX and CUDA headers are available.
#include "live_basis.hpp"
#ifdef V3_DRIVER_TEST
#include "live_driver.hpp"
#endif
#include <cassert>
#include <cstdio>
#include <fstream>
#include <random>

using namespace v3::cuda_market;
using namespace v3::cuda_market::live;
namespace {
constexpr unsigned size=256;
Request input[size];
Result expected[size];
Key keys[size];
Basis actual[size];

void check(unsigned n, bool full
#ifdef V3_DRIVER_TEST
           ,Driver& gpu
#endif
) {
    for(unsigned i=0;i<n;i++) {
        Probe p{};
        assert(p.from_request(input[i]));
        if(full)p.include_orders();
        keys[i]=p.key;
#ifdef V3_DRIVER_TEST
        gpu.host[i]=p.key;
#else
        actual[i].prepare(p.key);
#endif
    }
#ifdef V3_DRIVER_TEST
    assert(gpu.run(n,full));
    size_t rows=0;
    for(unsigned i=0;i<n;i++) rows+=keys[i].count;
    assert(gpu.upload==(full ? n*sizeof(PacketHeader)+rows*sizeof(Fixed) : n*sizeof(Key)));
    assert(gpu.download==(full ? n*sizeof(Totals)+rows*sizeof(Pair) : n*sizeof(Basis)));
    std::memcpy(actual,gpu.results,n*sizeof(Basis));
#endif
    for(unsigned i=0;i<n;i++) {
        Probe p{};
        assert(p.from_request(input[i]));
        Basis cpu{};
        cpu.prepare(keys[i]);
        if(full) assert(cpu.same_orders(actual[i],unsigned(p.key.count)));
        else assert(!std::memcmp(&cpu,actual+i,offsetof(Basis,rows)+sizeof(Basis::Value)*p.key.count));
        const auto res=full ? actual[i].select(p.changes.target) : actual[i].finish(p.key,p.changes);
        assert(!std::memcmp(&res,expected+i,sizeof(Result)));
        // Rotate target membership and reuse the same table. Keep orders
        // fixed for full mode. In base mode replace every order as well.
        auto q=input[i];
        for(unsigned j=0;j<q.count;j++){
            q.rows[j].target = j%2;
            if(!full)q.rows[j].delta=I(U(q.rows[j].delta)+U(i+j+1));
        }
        assert(p.from_request(q));
        if(full)p.include_orders();
        assert(keys[i].matches(p.key));
        const auto oracle=evaluate(q);
        const auto changed=full ? actual[i].select(p.changes.target) : actual[i].finish(p.key,p.changes);
        assert(!std::memcmp(&oracle,&changed,sizeof(Result)));
        p.key.rows[0].maximum^=1;
        assert(keys[i].hash()==p.key.hash() && !keys[i].matches(p.key));
    }
}
}
int main(int argc,char** argv){
    std::mt19937_64 random(1836);
    unsigned count=max_calls;
    std::ifstream file;
    if(argc>1){
        file.open(argv[1],std::ios::binary);
        Header h{};
        assert(file.read(reinterpret_cast<char*>(&h),sizeof(h)) && h.format==magic &&
               h.capacity==max_calls && h.stride==sizeof(Sample) && h.completed>0 &&
               h.completed<=int(max_calls));
        count=unsigned(h.completed);
    }
#ifdef V3_DRIVER_TEST
    Driver gpu;
    assert(gpu.init(0));
    assert(!gpu.run(0,true) && !gpu.run(size+1,true));
    gpu.host[0]={};
    assert(!gpu.run(1,true));
#endif
    for(unsigned first=0; first<count;first+=size){
        const unsigned n=count-first<size ? count-first : size;
        for(unsigned i=0;i<n;i++){
            if(argc>1){
                Sample sample{};
                assert(file.read(reinterpret_cast<char*>(&sample),sizeof(sample)));
                input[i]=sample.input;expected[i]=sample.expected;
                continue;
            }
            auto& q=input[i];
            q={};
            q.count=1+i%max_rows;
            q.divisor=i%7?200000:0;
            for(unsigned j=0;j<q.count;j++){
                auto& r=q.rows[j];
                r.original=i%3?I(random()%1000000):I(random());
                r.state=i%3?I(random()%100000):I(random());
                r.delta=i%4==0?0:I(random());
                r.weight=I(random());
                r.minimum=I(random());
                r.maximum=I(random());
                r.price=std::int16_t(random());
                r.target=j%3==0;
            }
            expected[i]=evaluate(q);
        }
        for(bool full:{false,true})check(n,full
#ifdef V3_DRIVER_TEST
            ,gpu
#endif
        );
    }
    std::printf("PASS %u requests, base + full, changed targets, orders and collisions\n",count);
}
