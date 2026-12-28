#include "ordered_values.hpp"
#ifdef V3_DRIVER_TEST
#include "ordered_driver.hpp"
#endif
#include <cassert>
#include <cstdio>
#include <random>

using namespace v3::cuda_market;
using namespace v3::cuda_market::ordered;
int main(){
    Confidence c;
    assert(c.predict());c.train(false);assert(!c.predict());
    for(int i=0;i<9;++i)c.train(false);
    c.train(true);assert(!c.predict());
    c.train(true);assert(c.predict());
    for(int i=0;i<9;++i)c.train(true);
    c.train(false);assert(c.predict());
    const unsigned good[]={19,18,1,9};
    Order order;
    using Stage=Order::Stage;
    assert(order.first(good,4,18) && order.index==1);
    assert(order.consume(Stage::second,18,18,true));
    assert(order.consume(Stage::demand,18,18,true));
    assert(order.first(good,4,9) && order.index==3);
    assert(order.consume(Stage::second,9,9,false));
    assert(!order.first(good,4,1));
    assert(!order.first(good,4,19));
    order={};assert(!order.consume(Stage::demand,0,0,true));
    order={};assert(!order.first(good,width+1,0));
    order={};assert(order.first(good,4,19) && !order.consume(Stage::second,19,18,false));
    Item x{};
    x.price.local={5,2};x.price.extra[1]={1,1};
    auto ans=compute(x);
    assert(ans.before==250000 && ans.after==200000 && ans.delta==0);
    x.price.extra[0].den=-2;assert(compute(x).before==100000);
    x.price.access=100000;
    x.price.world={300000,200000};x.price.extra[0]={};
    assert(compute(x).before==150000);
    // Only two active rows. A price-only neighbor occupies one header.
    Item items[2]{x,x};
    auto& demand=items[1].demand;
    demand.price=100000;demand.count=1;demand.local=1;demand.limit=300000;
    auto& need=demand.rows[0];need.local=400000;
    auto& q=need.input;
    q.divisor=100000;q.count=2;
    q.rows[0]={100000,0,200000,100000,0,100000,1,1,0};
    q.rows[1]={100000,0,0,100000,0,100000,1,0,0};
    assert(compute(items[1]).delta==100000);
    alignas(Item) unsigned char bytes[sizeof(items)]{};
    assert(pack(bytes,items,2)==2*sizeof(ordered::Header)+2*sizeof(Row));
    const auto* headers=reinterpret_cast<const ordered::Header*>(bytes);
    assert(project(headers,2,0).delta==0 && project(headers,2,1).delta==100000);
    demand.limit=11;
    assert(compute(items[1]).delta==11);
    q.count=max_rows+1;assert(!pack(bytes,items,2));
    demand.count=needs+1;assert(!pack(bytes,items,2));
    assert(!pack(bytes,items,batch_size+1) && !pack(bytes,nullptr,2));
#ifdef V3_DRIVER_TEST
    live::Driver d;
    live::pipe::Api api;
    assert(d.init(0) && api.init(d,false));
    Stream a(d,api),b(d,api),e(d,api);
    Stream* channels[]={&a,&b,&e};
    assert(a.init(false) && b.init(true) && e.init(true,true));
    std::mt19937_64 rng(0x167f6b0);
    // Identical prices collide here by design (the bucket excludes the
    // default order). A second batch should still see the first price.
    for(auto* s:channels){
        auto& t=s->keys[0];
        t=items[1];t.demand.count=1;t.demand.rows[0].input.count=2;
        t.demand.limit=100000;
        s->keys[1]=t;
        ++s->keys[1].price.extra[0].num;
        assert(s->submit(2,1) && s->poll(true)==2);
        for(unsigned i=0;i<2;++i){
            const auto expected=compute(s->keys[i]);
            assert(!std::memcmp(&expected,s->results+i,sizeof(expected)));
        }
        t.price.extra[1].num=123456;
        t.demand.rows[0].input.rows[1].target=1;
        t.demand.rows[0].input.rows[1].delta=-31000;
        assert(s->submit(1,1) && s->poll(true)==1);
        const auto expected=compute(t);
        assert(!std::memcmp(&expected,s->results,sizeof(expected)));
        if(s->directory){
            assert(s->directory->delta_only==1 && s->directory->warm_needs==1);
            assert(s->upload<sizeof(ordered::Header));
        }
        assert(s->submit(1,2) && s->poll(true)==1);
        assert(!s->directory || !s->directory->delta_only);
        assert(!std::memcmp(&expected,s->results,sizeof(expected)));
    }
    for(unsigned round=0;round<96;++round){
        for(auto* s:channels){
            unsigned n=round==0?batch_size:unsigned(rng()%batch_size)+1;
            for(unsigned i=0;i<n;++i){
                auto& t=s->keys[i];t={};
                t.price={{I(rng()),I(rng())},{I(rng()),I(rng())},
                         {{I(rng()),I(rng())},{I(rng()),I(rng())}},I(rng()%100001)};
                auto& m=t.demand;
                m.count=i%3;m.local=i%2;m.access=m.local?0:I(rng()%100001);
                m.price=I(1+rng()%32767)*100000;m.limit=I(rng());
                for(unsigned j=0;j<m.count;++j){
                    auto& v=m.rows[j];v.local=I(rng());v.world=I(rng());
                    v.input.divisor=round%3?200000:I(rng());
                    v.input.count=unsigned(rng()%max_rows)+1;
                    for(unsigned k=0;k<v.input.count;++k)
                        v.input.rows[k]={I(rng()),I(rng()),I(rng()),I(rng()),I(rng()),I(rng()),
                                        std::int16_t(rng()),std::uint16_t(rng()%2),0};
                }
            }
            assert(!s->submit(0) && !s->submit(batch_size+1));
            assert(s->submit(n) && !s->submit(n));
        }
        for(int k=2;k>=0;--k){
            auto* s=channels[k];
            const auto n=s->size;
            assert(s->poll(true)==int(n));
            for(unsigned j=0;j<n;++j){
                const auto cpu=compute(s->keys[j]);
                assert(!std::memcmp(&cpu,&s->results[j],sizeof(cpu)));
                if(s->export_quotes){
                    auto price=split::quote(split::key(s->keys[j].price));
                    assert(!std::memcmp(&price,s->quotes()+j,sizeof(price)));
                }
            }
            if(s->directory){
                for(unsigned i=0;i<n;++i){
                    auto& t=s->keys[i];
                    t.price.extra[1]={I(rng()),I(rng())};
                    for(unsigned j=0;j<t.demand.count;++j){
                        auto& r=t.demand.rows[j].input;
                        for(unsigned k=0;k<r.count;++k){
                            r.rows[k].target^=1;
                            r.rows[k].delta=(rng()%3)?0:I(rng());
                        }
                    }
                }
                assert(s->submit(n) && s->poll(true)==int(n));
                for(unsigned j=0;j<n;++j){
                    const auto expected=compute(s->keys[j]);
                    assert(!std::memcmp(&expected,s->results+j,sizeof(expected)));
                }
            }
        }
    }
#endif
    std::puts("PASS ordered price and market projection, skipped goods, stale order, confidence");
}
