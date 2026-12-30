#include "hot_batch.hpp"
#include "hot_index.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <random>
#ifdef V3_DRIVER_TEST
#include "hot_driver.hpp"
#endif

using namespace v3::hot;
namespace {
Input input{};
Results expected{};
Row rows[limit]{};
I words[capacity]{};
#ifdef V3_DRIVER_TEST
Results actual{};
v3::cuda_market::live::Driver driver;
DeviceBatch mapped,copy;
#endif
void run(){
    assert(valid_layout(input));
    reference(input,expected);
#ifdef V3_DRIVER_TEST
    for(auto device:{&mapped,&copy}){
        std::fill_n(actual.y,capacity,I(-1));
        assert(device->run(input,actual));
        assert(!std::memcmp(actual.y,expected.y,input.outputs*sizeof(I)));
    }
#endif
}
void score_test(){
    static_assert(bucket(511)==0 && bucket(512)==1 && bucket(1024)==2 &&
                  bucket(2048)==3 && bucket(4096)==4);
    const Query q{0,0,100,F/10,F*100,F*3/4};
    std::fill_n(rows,limit,Row{0,0,1});
    assert(reduce(q,rows,0).index==-1);
    assert(reduce(q,rows,limit).index==-1);
    rows[3]=rows[4096]={0,0,100};
    assert(reduce(q,rows,limit).index==3);
    rows[3].amount=-100;
    assert(reduce(q,rows,limit).index==4096);
    std::swap(rows[0],rows[4096]);
    assert(reduce(q,rows,limit).index==0);
    std::mt19937_64 gen(39);
    for(unsigned n:{1u,255u,256u,257u,4095u,4096u,4097u,8192u}){
        clear(input);
        for(unsigned i=0;i<n;i++){
            const auto amount=I(gen()%200)+1;
            const I x=I(gen()%4000001)-2000000,y=I(gen()%4000001)-2000000;
            rows[i]={x,y,(gen()&1)?amount:-amount};
            const I a=std::min<I>(amount,100)*F/std::max<I>(amount,100);
            const I dist=(x*x/F+y*y/F)/100;
            I v=a*F/std::max<I>(dist,F);
            if(rows[i].amount<0)v=v*3/4;
            assert(choose(q,rows[i],i).score==(amount<10?INT64_MIN:v));
        }
        assert(append(input,Score,n,0,reinterpret_cast<I*>(rows),&q));
        run();
        auto b=winner(expected,0,n),a=reduce(q,rows,n);
        assert(a.score==b.score && a.index==b.index);
    }
}
void mixed(){
    clear(input);
    Query q{10,-1,9,0,0,F};
    auto add=[&](Family k,unsigned n,unsigned cols=0){
        assert(append(input,k,n,cols,words,k==Score?&q:nullptr));
    };
    for(unsigned j=0;j<capacity;j++)words[j]=j%11+1;
    for(unsigned t=0;t<16;t++){
        add(Score,120);add(Population,128);add(Factor,128);add(Contribution,64);add(Demand,20,15);
    }
    assert(input.rows==7360 && input.mask==all && input.count==80);
    ++input.parts[3].out;assert(!valid_layout(input));--input.parts[3].out;
    input.mask^=Demand;assert(!valid_layout(input));input.mask^=Demand;
    ++input.parts[2].first;assert(!valid_layout(input));--input.parts[2].first;
    unsigned previous=input.words;
    assert(!append(input,Demand,1000,1,words) && input.words==previous);
    assert(!append(input,Family(3),1,1,words));
    assert(!append(input,Demand,1,257,words));
    assert(!append(input,Population,0,0,words));
    assert(!append(input,Score,limit+1,0,words,&q));
    run();
    for(unsigned i=0;i<15;i++){
        I sum=0;for(unsigned j=0;j<20;j++)sum+=words[15*j+i];
        assert(expected.y[input.outputs-15+i]==sum);
    }
    clear(input);
    add(Population,6553);
    assert(!append(input,Population,1,0,words));
    run();
    clear(input);
    for(unsigned i=0;i<descriptors;i++)add(Demand,1,1);
    assert(!append(input,Demand,1,1,words));
    run();
}
void index_test(){
    static_assert(empty_source(0,0x2b4434e,true));
    static_assert(!empty_source(0,0x2b4434e,false));
    static_assert(!empty_source(1,0x2b4434e,true));
    static_assert(!empty_source(0,0x2b44386,true));
    Index index{};
    Index::Entry data[]={{10,3,{11,11,12}},{15,1,{12}},{10,1,{11}}};
    auto fetch=[&](unsigned i,Index::Entry& e){e=data[i];return true;};
    assert(index.assign(3,1,fetch) && index.same(3,1,fetch) && !index.same(3,2,fetch));
    unsigned n=0;
    auto a=index.list(11,n);
    assert(n==2 && a[0]==10 && a[1]==10);
    a=index.list(12,n);assert(n==2 && a[0]==10 && a[1]==15);
    assert(!index.list(99,n) && !n);
    data[0].keys[2]=13;
    assert(!index.same(3,1,fetch));
    assert(!index.assign(129,1,fetch));
    Source s{};s.count=1;s.epoch=2;s.address=42;s.items[0]={77,5};
    auto z=s;assert(s.same(z));z.items[0].value++;assert(!s.same(z));
    z=s;z.epoch++;assert(!s.same(z));
}
}
int main(){
#ifdef V3_DRIVER_TEST
    assert(driver.init(0) && mapped.init(driver,false) && copy.init(driver,true));
    assert(!copy.mapped);
#endif
    index_test();score_test();mixed();
    std::puts("PASS action 39, stable index, 7360 rows / 80 segments / 5 masks, limits and epochs");
}
