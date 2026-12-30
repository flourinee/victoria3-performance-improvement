#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "need_columns.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#ifdef V3_DRIVER_TEST
#include "../cuda/need_driver.hpp"
#include <thread>
#endif
using namespace v3::needs;
static Input input;
#ifndef V3_DRIVER_TEST
static Wire local_wire;
#endif
static Answer expected[lanes];
int main(int argc,char** argv){
#ifdef V3_DRIVER_TEST
    Driver d;
    if(argc!=3 || !d.init(unsigned(std::atoi(argv[1])),std::atoi(argv[2])!=0))return 2;
    auto& wire=d.input();
    std::printf("CUDA %016llx mapped=%d\n",d.gpu.luid,int(d.gpu.mapped));
#else
    (void)argc;(void)argv;
    auto& wire=local_wire;
#endif
    Batch batch;
    // Independent per-item truncation: two 0.5 products cannot be
    // collapsed into a single whole unit. Include negative weights.
    input.reset({50000,100000,50000},4);
    assert(input.add(50000,1) && input.add(50000,1) && input.add(-100000,3));
    assert(input.append(1,0,1,0,false,0,3));
    assert(!input.append(1,0,0,0,false,2,2) && !input.add(1,4));
    cpu(input,expected[0]);
    assert(expected[0].x[1]==0 && expected[0].x[3]==-1);
    assert(batch.append(wire,input));
    input.reset({50000,100000,50000},2);
    assert(input.add(100000,0) && input.add(-200000,1));
    assert(input.append(2,4,200000,50000,true,0,2));
    cpu(input,expected[1]);
    assert(expected[1].x[0]==600000 && expected[1].x[1]==-1200000);
    assert(batch.append(wire,input));
    for(unsigned j=2;j<lanes;++j){
        input.reset({73000,j==2?0:123456,-250000},width);
        for(unsigned k=0;k<width;++k)assert(input.add((I(k)-16)*10235,k));
        for(unsigned i=0;i<max_rows;++i)
            assert(input.append(500000+i,j,212345,(I(i)-100)*1000,i%2,0,width));
        assert(!input.append(0,0,0,0,false,0,0));
        cpu(input,expected[j]);assert(batch.append(wire,input));
    }
    assert(!batch.append(wire,input) && batch.upload()<=sizeof(wire));
    assert(batch.download()==(6+(lanes-2)*width)*sizeof(I));
#ifdef V3_DRIVER_TEST
    assert(d.run(batch));
    for(unsigned i=0;i<batch.states;++i)
        assert(!std::memcmp(expected[i].x,d.output().value+wire.jobs[i].out,wire.jobs[i].cols*sizeof(I)));
    if(!d.gpu.mapped)std::puts("ordinary explicit-copy test");
    else {
        StreamDriver stream;
        assert(stream.init(unsigned(std::atoi(argv[1]))));
        assert(!stream.run(0) && !stream.run(slice_ns+1));
        // Exercise both a completed dispatch and live request/ack handoff.
        auto& req=stream.send->slot[0];
        auto& res=stream.receive->slot[0];
        const auto first=post(req,input);
        assert(stream.run() && sequence(res.ack)==first);
        assert(!std::memcmp(res.answer.x,expected[lanes-1].x,width*sizeof(I)));
        unsigned repeated=0;
        input.reset({50000,100000,50000},2);
        assert(input.add(100000,0) && input.add(-200000,1));
        assert(input.append(2,4,200000,50000,true,0,2));
        for(unsigned pass=0;pass<4;++pass){
            unsigned ticket[channels]{};
            for(unsigned k=0;k<channels;++k){
                auto& r=stream.send->slot[k];
                assert(sequence(r.ticket)==sequence(stream.receive->slot[k].ack));
                input.row[0].a=100*pass+k;
                cpu(input,expected[k]);
                ticket[k]=post(r,input);
            }
            std::atomic<bool> closed{};
            std::thread producer([&]{
                for(unsigned i=0;i<1000;++i){
                    while(sequence(res.ack)!=ticket[0])if(closed.load())return;
                    assert(!std::memcmp(res.answer.x,expected[0].x,2*sizeof(I)));
                    if(res.serial>1)++repeated;
                    input.row[0].a=i+pass;
                    cpu(input,expected[0]);
                    ticket[0]=post(req,input);
                }
            });
            assert(stream.run());
            closed=true;producer.join();
            // A request at the end of the previous slice must still be consumed.
            assert(stream.run());
            for(unsigned k=0;k<channels;++k){
                auto& reply=stream.receive->slot[k];
                assert(sequence(reply.ack)==ticket[k]);
                assert(!std::memcmp(reply.answer.x,expected[k].x,2*sizeof(I)));
            }
        }
        assert(repeated);
        std::printf("PASS persistent replies in same warp: %u, %u channels, slice rollover\n",repeated,channels);
    }
#endif
    input.item[0].key=width;assert(!input.valid());
    input.reset({},width);assert(!input.valid());
    std::printf("PASS task 21: %u states, %u rows, %u products, %u final cells\n",
                batch.states,batch.rows,batch.terms,batch.returned);
}
