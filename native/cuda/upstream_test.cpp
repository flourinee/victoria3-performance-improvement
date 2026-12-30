#include "upstream.hpp"
#include "upstream_cache.hpp"
#include <cassert>
#include <cstdio>
#include <random>
#ifdef V3_DRIVER_TEST
#include "upstream_driver.hpp"
#endif

using namespace v3::upstream;
namespace {
Packet p;
Packet wire;
Factors factors;
StatePages directory;
Replies replies;
Output cpu_out, gpu_out;
First basis[max_words];
unsigned batches{};
#ifdef V3_DRIVER_TEST
Device gpu;
struct Fixture {Packet p;Output result;};
alignas(4096) Fixture batch[max_group];
void groups(bool force_copy){
    Group map;
    assert(map.init(gpu.d,batch,sizeof batch,force_copy));
    if(force_copy)assert(!map.mapped);
    Work w{};
    for(unsigned i=0;i<max_group;i++){
        auto& b=batch[i];
        b.p.s=i%3==0?Shape{Stats,2,72,0}:i%3==1?Shape{Modifier,scalar_batch,0,0}:Shape{Navy,5,9,2};
        for(unsigned j=0;j<b.p.s.words();j++)b.p.x[j]=I((i+1)*(j+1))*F;
        if(b.p.s.kind==Navy){
            for(unsigned j=0;j<5;j++)b.p.x[19+3*j]=j%2;
        }
        w.parts[i]={&b.p,&b.result,head_size(b.p.s)};
        assert(w.parts[i].input && w.parts[i].output && valid(b.p));
    }
    assert(!map.address(&p));
    for(bool poll:{false,true}){
        for(auto& b:batch)std::memset(&b.result,0,sizeof(Output));
        assert(map.submit(gpu.d,w,max_group,poll));
        for(auto& b:batch){
            assert(cpu(b.p,basis,cpu_out));
            assert(!std::memcmp(b.result.y,cpu_out.y,8*head_size(b.p.s)));
            if(b.p.s.kind==Stats)assert(b.result.y[54]==0);
        }
    }
}
#endif
void check(){
    assert(valid(p) && cpu(p,basis,cpu_out));
    ++batches;
#ifdef V3_DRIVER_TEST
    assert(gpu.run(p,gpu_out));
    for(unsigned i=0;i<p.s.outputs();i++)assert(cpu_out.y[i]==gpu_out.y[i]);
#endif
}
}
int main(){
#ifdef V3_DRIVER_TEST
    if(!gpu.init()){std::printf("CUDA initialization failed %d\n",gpu.d.error);return 1;}
    groups(false);groups(true);
#else
    (void)gpu_out;
#endif
    static_assert(sizeof(Shape)==16);
    {
        I totals[]={INT64_MAX,30,70};
        I state[]={1,-5,8,100};
        auto bytes=reinterpret_cast<const unsigned char*>(state);
        assert(fold_state(totals,3,nullptr,0) && fold_state(totals,3,bytes,2));
        assert(totals[0]==INT64_MIN && totals[1]==25 && totals[2]==70);
        assert(fold_state(totals,3,bytes,4) && totals[1]==20 && totals[2]==78);
        assert(!fold_state(totals,129,bytes,1) && !fold_state(totals,3,nullptr,1));
        assert(!fold_state(totals,3,bytes,129) && totals[2]==78);
    }
    p.s={Market,0,1,0};assert(!valid(p));
    p.s={Stats,max_words,2,0};assert(!valid(p));
    p.s={Navy,256,256,256};assert(!valid(p));
    p.s={Navy,1,2,1};p.x[5]=1;assert(!valid(p));
    p.s={Growth,scalar_batch+1,0,0};assert(!valid(p));
    p.s={Modifier,scalar_batch,0,0};
    for(unsigned i=0;i<scalar_batch;i++){
        p.x[3*i]=100000+i;p.x[3*i+1]=100000;p.x[3*i+2]=42;
    }
    check();
    const auto cold=factors.pack(p,wire,1);
    assert(wire.s.keys==1 && factors.hit==scalar_batch-1);
    check();
    assert(factors.pack(p,wire,1)<cold && wire.s.keys==0);
    assert(factors.pack(p,wire,2)==cold && wire.s.keys==1);
    replies.publish(p,cpu_out,1);
    I v=0;
    assert(replies.read(p.x,&v,3,1,1) && v==100042);
    assert(!replies.read(p.x,&v,3,1,2));
    ++p.x[2];
    assert(!replies.read(p.x,&v,3,1,1));
    replies.remember(p.x,&v,3,1,9);
    I copy{};
    assert(replies.read(p.x,&copy,3,1,9) && copy==v);
    assert(!replies.read(p.x,&copy,3,1,1));
    // Force conflicting keys in the same submission and then change order.
    while(Factors::bucket(F,p.x[2])!=Factors::bucket(F,42))++p.x[2];
    check();
    std::swap(p.x[2],p.x[5]);check();
    factors.pack(p,wire,2);
    assert(wire.x[1]!=wire.x[3] && wire.s.keys>=1);
    assert(!device_worthwhile({Navy,3,2,0},Adaptive));
    assert(head_size({Stats,2,72,0})==54);
    assert(head_size({Navy,64,16,4})==64);
    assert(mappable({Stats,2,72,0}) && !mappable({World,302,108,0}));
    assert(!admit(Stats,2,72,10000,false) && !admit(Navy,128,128,1000,true));
    assert(admit(Navy,128,128,15000,false));
    p.s={Market,3,4,0};
    unsigned ids[]={99,1,12};
    for(unsigned i=0;i<12;i++)p.x[i]=i;
    for(unsigned i=0;i<6;i++){
        if(i==2)p.x[8]++;
        if(i==3)ids[2]+=1u<<24;
        if(i==5)ids[2]=ids[1];
        const auto bytes=directory.pack(p,wire,i<4?1:2,ids);
        if(i==5)assert(!bytes);
        else assert(wire.s.keys==(i==1?1u:i==2 || i==3?2u:4u));
#ifdef V3_DRIVER_TEST
        assert(cpu(p,basis,cpu_out));
        assert(gpu.run(p,gpu_out,i<4?1:2,ids));
        assert(!std::memcmp(cpu_out.y,gpu_out.y,32));
#endif
    }
    assert(!device_worthwhile({Growth,1,0,0},Gpu));
    assert(device_worthwhile({Navy,128,64,1},Adaptive));
    std::mt19937_64 gen(0x16a0750);
    for(auto kind:{Market,World,Stats}){
        for(unsigned cols:{1u,21u,64u,128u,256u,1024u}){
            const auto n=max_words/cols;
            p.s={kind,n,cols,0};
            U sums[max_out]{};
            for(unsigned j=0;j<n*cols;j++){
                p.x[j]=I(gen());sums[j%cols]+=U(p.x[j]);
            }
            check();
            for(unsigned i=0;i<cols;i++)assert(cpu_out.y[i]==I(sums[i]));
        }
    }
    // Strict maximum, old candidate on threshold, negative penalties and sentinel.
    p.s={Navy,4,3,1};
    const I example[]={2*F,10,9,11,9,12,5, -1,F,-1, 0,F,-1, 0,F,12, 0,0,11, -1,0,0};
    std::memcpy(p.x,example,sizeof(example));
    check();assert(cpu_out.y[0]==10 && cpu_out.y[1]==11 && cpu_out.y[2]==12 && cpu_out.y[3]==11);
    p.x[1]=p.x[3]=p.x[5]=-1;check();assert(cpu_out.y[0]==-1 && cpu_out.y[2]==12);
    for(unsigned round=0;round<36;round++){
        p.s={Navy,73,117,1+round};
        p.x[0]=120000;
        for(unsigned j=0;j<p.s.cols;j++){
            p.x[1+2*j]=I(j);p.x[2+2*j]=I(gen()%100000000)-50000000;
        }
        for(unsigned i=0;i<p.s.rows;i++){
            I* t=p.x+1+2*p.s.cols+3*i;
            t[0]=i%7?I(i%p.s.keys):-1;t[1]=I(gen()%200000);t[2]=I(gen()%p.s.cols);
        }
        for(unsigned k=p.s.matrix();k<p.s.words();k++)p.x[k]=I(gen()%300000)-10000;
        check();
        for(unsigned i=0;i<p.s.rows;i++){
            const auto* t=p.x+1+2*p.s.cols+3*i;
            I best=-1,old=-1,highest=0,last=0;
            for(unsigned j=0;j<p.s.cols;j++){
                I v=p.x[2+2*j];
                if(t[0]!=-1){
                    I h=p.x[p.s.matrix()+t[0]*p.s.cols+j];
                    if(h<0)continue;
                    I q=(v*F)/(h+F);
                    v=t[1]?q*F/t[1]:4294967295LL;
                }
                if(best<0 || highest<v){best=j;highest=v;}
                if(t[2]==I(j)){old=j;last=v;}
            }
            if(best<0 || (old>=0 && highest<=last*p.x[0]/F))best=t[2];
            assert(cpu_out.y[i]==best);
        }
    }
    const auto a=grow({100,50,1000,500,500,0,60000,40000,F,F});
    assert(a.x0==90000 && a.x1==60000 && a.y0==45000 && a.y1==30000 && !a.da && !a.db);
    const auto b=grow({0,10,0,0,F,0,60000,40000,1,F});
    assert(!b.x0 && !b.x1 && !b.y0 && b.y1==400000 && b.db==10);
    for(unsigned round=0;round<88;round++){
        p.s={Growth,scalar_batch,0,0};
        for(unsigned i=0;i<scalar_batch;i++){
            auto* t=p.x+10*i;
            t[0]=I(gen()%10000000);t[1]=I(gen()%10000000);
            for(unsigned j=2;j<6;j++)t[j]=I(gen()%100000)-30000;
            t[6]=gen()%F;t[7]=F-t[6];t[8]=gen()%(2*F);t[9]=(i%19)?gen()%(2*F):0;
        }
        check();
        p.s={Modifier,scalar_batch,0,0};
        for(unsigned j=0;j<p.s.words();j++)p.x[j]=I(gen());
        check();
    }
    std::printf("PASS upstream %u batches, market/AI/stats/world/growth/modifier",batches);
#ifdef V3_DRIVER_TEST
    std::printf(", CUDA device 0 matches CPU");
#endif
    std::puts("");
}
