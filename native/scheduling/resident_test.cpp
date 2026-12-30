#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "resident_columns.hpp"
#include "resident_dirty.hpp"
#include <thread>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#ifdef V3_DRIVER_TEST
#include "../cuda/resident_driver.hpp"
#endif
using namespace v3::resident;
static Mirror shadow;
static DirtyPeople pending;
static Store store;
static Result expected;
#ifdef V3_DRIVER_TEST
static Driver d;
#else
static Packet p;
#endif
static void run(Packet& input){
    assert(input.valid());
    cpu(input,store,expected);
#ifdef V3_DRIVER_TEST
    assert(d.run());
    assert(!std::memcmp(&d.result(),&expected,input.result_bytes()));
#endif
}
int main(int argc,char** argv){
#ifdef V3_DRIVER_TEST
    if(argc!=2 || !d.init(unsigned(std::atoi(argv[1]))))return 2;
    auto& p=d.packet();
    std::printf("CUDA LUID %016llx\n",d.gpu.luid);
#else
    (void)argc;(void)argv;
#endif
    p.reset(People);shadow.next();
    assert(shadow.put(p,factor,50000,false) && shadow.put(p,divisor,100000,false));
    for(unsigned i=0;i<27000;i++){
        assert(shadow.put(p,2*i,i,false));assert(shadow.put(p,2*i+1,4,false));
        assert(pending.add(i));
    }
    assert(pending.append(p));assert(!p.patch(0,0));
    run(p);
    assert(expected.value[0]==200000 && expected.value[1]==4 && expected.value[2]==300000);
    p.reset(People);shadow.next();
    assert(shadow.put(p,0,0,false) && shadow.put(p,1,4,false) && p.changes==0);
    assert(p.job(0));run(p);assert(expected.value[0]==200000);
    p.reset(Economy);shadow.next();
    assert(shadow.put(p,local,5,false));assert(shadow.put(p,local+width,20,false));
    assert(shadow.put(p,membership,0,false) && shadow.put(p,membership+1,1,false));
    assert(shadow.put(p,membership+2,0,false));assert(shadow.put(p,access,50000,false));
    assert(p.job(0,3) && p.job(0,0,true));run(p);
    assert(expected.value[0]==30 && expected.value[1]==17);
    p.reset(Economy);shadow.next();
    assert(shadow.put(p,access,100000,false) && p.changes==1 && p.job(0,0,true));
    run(p);assert(expected.value[0]==30);
    p.reset(Economy);shadow.next();
    assert(shadow.put(p,membership+1,0,false) && p.job(0,3) && p.job(0,0,true));
    run(p);assert(expected.value[0]==15 && expected.value[1]==15);
    p.reset(Economy);shadow.next();shadow.reset();
    assert(shadow.put(p,local,5,false) && p.changes==1);
    assert(!shadow.put(p,local,7,false));
    assert(!shadow.put(p,world,0,false));
    assert(p.job(0,members+1) && !p.valid());
    p.reset(People);assert(p.job(pops) && !p.valid());
    p.reset(Economy);assert(p.job(0,1,true) && !p.valid());
    WriteSet<130> writes;
    assert(!writes.mark(130));
    assert(writes.mark(64) && !writes.mark(64));
    assert(writes.mark(129));
    unsigned sequence=0;
    assert(writes.drain([&](unsigned k){
        assert(k==(sequence++?129u:64u));
        if(k==64)assert(writes.mark(64));
    })==2);
    assert(writes.drain([](unsigned k){assert(k==64);})==1);
    auto mark=[&]{for(unsigned j=0;j<1300;++j)writes.mark(j%130);};
    std::thread one(mark),two(mark);mark();one.join();two.join();
    sequence=0;
    assert(writes.drain([&](unsigned k){assert(k==sequence++);})==130);
    assert(p.delta(0,50000,100000) && p.valid() && !p.patch(0,0) && !p.job(0));
    assert(!p.delta(pops+1,1,1));
    assert(p.delta(2,50000,100000));
    assert(p.row(0,7,4,6) && p.row(1,7,9,8) && !p.valid());
    for(unsigned n:{1u,3u,4u,5u,26661u,pops}){
        assert(p.delta(n,50000,100000));
        for(unsigned i=0;i<n;++i)assert(p.row(i,i,i,4));
        assert(!p.row(n,0,0,0) && !p.row(0,pops,0,0));
        assert(p.bytes()==32+16*(n+(n+3)/4));
        run(p);
        for(unsigned i=0;i<n;++i){
            assert(store.data[2*i]==i && store.data[2*i+1]==4);
            assert(expected.value[2*i]==(I(i)+2)*100000 && expected.value[2*i+1]==i+4);
        }
    }
    assert(p.delta(1,50000,100000) && p.row(0,pops-1,6,8));
    run(p);
    p.reset(People);assert(p.job(77) && p.job(pops-1));run(p);
    assert(expected.value[1]==81 && expected.value[3]==14);
    std::puts("PASS write coalescing, concurrent dirty slots, fused resident deltas, duplicate membership and AI reuse");
}
