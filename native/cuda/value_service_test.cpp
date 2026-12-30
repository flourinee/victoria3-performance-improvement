#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "value_service.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>

int main(int argc,char** argv) {
    using namespace v3::value_study;
    auto d=std::make_unique<Service>();
    unsigned device=argc>1?std::strtoul(argv[1],nullptr,10):0;
    if(!d->init(device)){std::printf("device init failed %d\n",d->dev.d.error);return 1;}
    for(unsigned pass=0;pass<3;++pass){
        for(unsigned i=0;i<batch;++i){
            Row r{};
            r.definition={I((i%64+1)*100000),i%64,unsigned(i%4==0)};
            auto& b=r.base;
            b.kind=i%3;b.good=i%64;b.owner=i%457;b.route=19;
            b.state={I(i*5027),I(i*9281)}; b.market={310000,220000};
            b.access=pass==2 && (i%32==1)?I(80000):I(67220);
            r.delta={I(i)-32768,I(10000+pass)};
            r.native=evaluate(r.definition,b,r.delta);
            d->work[i]=r;
        }
        if(!d->compare(batch)){std::printf("device submission failed %d\n",d->dev.d.error);return 2;}
        if(pass==1)assert(d->bank.writes==0);
    }
    for(unsigned i=0;i<Kinds;++i){
        assert(d->stats.compared[i] && !d->stats.errors[i] && !d->stats.full_errors[i] && !d->stats.cpu_errors[i]);
        assert(d->bank.retained[i]);
    }
    assert(d->stats.up<d->stats.full_up);
    std::printf("PASS 3 waves x 4096 rows, changed bases and deltas, full and resident GPU versus CPU; luid=%llx\n",d->stats.luid);
}
