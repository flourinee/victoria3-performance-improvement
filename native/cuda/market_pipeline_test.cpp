#include "market_packet.hpp"
#include <cassert>
#include <cstdio>
#include <memory>
#ifdef V3_DRIVER_TEST
#include "live_pipeline.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <random>
#include <vector>
#endif
using namespace v3::cuda_market;
using namespace v3::cuda_market::live;
namespace mp=v3::cuda_market::live::pipe;

static void packet_test(){
    auto map=std::make_unique<mp::Directory>();
    auto buf=std::make_unique<U[]>((mp::input_limit+7)/8);
    auto* p=reinterpret_cast<mp::Packet*>(buf.get());
    Key k{};
    assert(!map->pack(&k,1,0,p));
    k.count=2;
    assert(!map->pack(&k,0,0,p) && !map->pack(&k,257,0,p));
    k.rows[0].minimum=12;k.rows[1]=k.rows[0];
    assert(map->pack(&k,1,0,p) && p->updates==1);
    k.rows[1].order=-400;
    assert(map->pack(&k,1,0,p) && p->updates==0);
    assert(map->pack(&k,1,1,p) && p->updates==1);
    // minimum differs, but changing bit 47 leaves its bucket unchanged.
    k.rows[1].minimum+=I(1)<<47;
    assert(map->pack(&k,1,1,p) && p->updates==1);
    auto* refs=reinterpret_cast<mp::Ref*>(reinterpret_cast<PacketHeader*>(p+1)+1);
    assert(refs[0].slot<mp::slots && refs[1].slot>=mp::slots);
    assert(refs[1].order==-400);
    auto batch=std::make_unique<Key[]>(mp::batch_limit);
    for(unsigned i=0;i<mp::batch_limit;++i){
        batch[i].count=max_rows;
        for(unsigned j=0;j<max_rows;++j)batch[i].rows[j].original=I(i*max_rows+j);
    }
    assert(map->pack(batch.get(),mp::batch_limit,2,p));
    assert(mp::bytes_in(*p)==mp::input_limit && mp::bytes_out(*p)==mp::result_limit);
    mp::Scheduler scheduler;
    auto& cost=scheduler.classify(128,512);
    assert(!cost.choose(0,100));
    cost.observe(false,50);
    assert(cost.choose(0,100));
    cost.observe(true,18);
    assert(cost.choose(0,100) && !cost.choose(0,10) && !cost.choose(mp::lanes,100));
}
#ifdef V3_DRIVER_TEST
struct Data {
    Key key;
    unsigned target;
    Result expected;
};
static std::vector<Data> inputs(const char* path){
    std::ifstream file;
    unsigned n=max_calls;
    if(path){
        file.open(path,std::ios::binary);
        Header h{};
        assert(file.read(reinterpret_cast<char*>(&h),sizeof(h)) && h.format==magic &&
               h.stride==sizeof(Sample) && h.capacity==max_calls && h.completed>0 &&
               h.completed<=int(max_calls) && h.skipped>=0);
        n=unsigned(h.completed);
    }
    std::vector<Data> data(n);
    std::mt19937_64 rng(1836);
    for(unsigned i=0;i<n;++i){
        Sample sample{};
        if(path)assert(file.read(reinterpret_cast<char*>(&sample),sizeof(sample)));
        else {
            auto& q=sample.input;
            q.count=i%max_rows+1;
            q.divisor=i%8?200000:0;
            for(unsigned j=0;j<q.count;++j) {
                auto& r=q.rows[j];
                r.original=I(rng());r.state=I(rng());r.delta=I(rng());
                r.weight=I(rng());r.minimum=I(rng());r.maximum=I(rng());
                r.price=std::int16_t(rng());r.target=j%3==0;
                if(j==1 && i%5==0){r=q.rows[0];r.minimum=I(U(r.minimum)^(U(1)<<47));}
            }
            sample.expected=evaluate(q);
        }
        Probe p{};
        assert(p.from_request(sample.input));
        p.include_orders();
        data[i]={p.key,p.changes.target,sample.expected};
    }
    return data;
}
static void replay(const std::vector<Data>& data){
    Driver driver;
    assert(driver.init(0));
    mp::Pipeline raw(driver),graph(driver);
    assert(raw.init(false) && graph.init(true));
    using Clock=std::chrono::steady_clock;
    const unsigned count=unsigned(data.size());
    std::vector<Result> out(count);
    const char* labels[]={"serial","stream3","graph3","cpu1"};
    for(unsigned width:{32u,128u,256u}){
        std::array<std::vector<double>,4> timings;
        size_t up[4]{},down[4]{},patches[4]{},rows[4]{};
        for(int turn=0;turn<10;++turn)for(int step=0;step<4;++step) {
            const int mode=(step+turn)%4;
            auto& pipe=mode==2?graph:raw;
            unsigned starts[mp::lanes]{},sizes[mp::lanes]{};
            unsigned sequence=0;
            up[mode]=down[mode]=patches[mode]=rows[mode]=0;
            auto finish=[&](unsigned idx){
                auto& lane=pipe.buffers[idx];
                if(!lane.busy)return;
                auto status=lane.poll(driver,pipe.api);
                if(status==mp::Lane::Poll::pending)status=lane.poll(driver,pipe.api,true);
                assert(status==mp::Lane::Poll::complete);
                for(unsigned i=0;i<sizes[idx];++i)
                    out[starts[idx]+i]=lane.results[i].select(data[starts[idx]+i].target);
            };
            auto t=Clock::now();
            for(unsigned start=0;start<count;){
                const auto batch=(turn==0 ? 1+(start*13+sequence)%width : width);
                const auto n=std::min(batch,count-start);
                if(mode==3){
                    for(unsigned i=start;i<start+n;++i){
                        Basis b{};
                        b.prepare(data[i].key);out[i]=b.select(data[i].target);
                    }
                } else if(mode==0) {
                    for(unsigned i=0;i<n;++i)driver.host[i]=data[start+i].key;
                    assert(driver.run(n,true));
                    for(unsigned i=0;i<n;++i)out[start+i]=driver.results[i].select(data[start+i].target);
                    up[mode]+=driver.upload;down[mode]+=driver.download;
                } else {
                    const auto idx=sequence%mp::lanes;
                    finish(idx);
                    auto& lane=pipe.buffers[idx];
                    starts[idx]=start;sizes[idx]=n;
                    for(unsigned i=0;i<n;++i)lane.host[i]=data[start+i].key;
                    assert(lane.submit(driver,pipe.api,n,turn<2?turn:2));
                    assert(!lane.submit(driver,pipe.api,n,turn));
                    up[mode]+=lane.upload;down[mode]+=lane.download;
                    patches[mode]+=lane.packet->updates;rows[mode]+=lane.packet->rows;
                }
                start+=n;++sequence;
            }
            for(unsigned i=0;i<mp::lanes;++i)finish((sequence+i)%mp::lanes);
            auto us=std::chrono::duration<double,std::micro>(Clock::now()-t).count();
            for(unsigned j=0;j<count;++j)assert(!std::memcmp(&out[j],&data[j].expected,sizeof(Result)));
            if(turn>=3)timings[mode].push_back(us);
        }
        for(int k=0;k<4;++k){
            auto& times=timings[k];std::sort(times.begin(),times.end());
            std::printf("n=%u width=%u mode=%s median_us=%.2f upload=%zu download=%zu updates=%zu rows=%zu\n",
                    count,width,labels[k],times[times.size()/2],up[k],down[k],patches[k],rows[k]);
        }
    }
    for(unsigned i=0;i<mp::lanes;++i)assert(graph.buffers[i].created && graph.buffers[i].replayed);
}
int main(int argc,char** argv){
    packet_test();
    if(argc==1)replay(inputs(nullptr));
    for(int i=1;i<argc;++i)replay(inputs(argv[i]));
    std::puts("PASS pipeline: three lanes, changed epochs, all six output fields");
}
#else
int main(){packet_test();std::puts("PASS resident market packet and scheduler");}
#endif
