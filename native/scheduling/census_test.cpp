#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "census.hpp"
#include "census_mask.hpp"
#include "census_frame.hpp"
#include "need_index.hpp"
#include <algorithm>
#include <thread>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#ifdef V3_DRIVER_TEST
#include "../cuda/census_driver.hpp"
#include "../cuda/census_bank_driver.hpp"
#endif

using namespace v3::census;
static Output expected;
static sparse::Work work;
static sparse::Hints hints;
static sparse::Packet packed;
static sparse::Reply reply;
static void sparse_test(){
    using namespace sparse;
    assert(!nonzero(-49999) && !nonzero(49999) && nonzero(-50000) && nonzero(50000));
    assert(nonzero(INT64_MIN) && nonzero(INT64_MAX));
    hints.clear();
    hints.remember(37,3);
    assert(hints.candidates(37,6,false)==3 && !hints.candidates(37,6,true));
    assert(hints.candidates(37+131072,6,false)==63);
    hints.remember(37+131072,5);
    assert(hints.candidates(37+131072,6,false)==5 && hints.candidates(37,6,false)==3);
    assert(hints.candidates((1u<<24)+37,6,false)==63);
    assert(hints.candidates(37,64,false)==0xffffffff00000003ULL);
    work.open(17,2048);
    std::atomic<unsigned> last{},visited[256]{};
    auto help=[&]{
        unsigned pos,start;
        while(work.claim(17,pos)){
            ++visited[pos/Work::chunk];
            assert(work.reserve(4096,start));
            if(work.finish())++last;
        }
    };
    std::thread a(help),b(help);help();a.join();b.join();
    assert(last==1 && work.values==max_values);
    for(auto& seen:visited)assert(seen==1);
    unsigned pos{};
    assert(!work.reserve(1,pos));work.open(18,4);
    assert(!work.claim(17,pos) && work.claim(18,pos) && !pos && work.finish());
    packed.rows=4097;packed.values=217;packed.states=3;
    packed.ranges[0]={0,1234,5};packed.ranges[1]={1234,0,0};packed.ranges[2]={1234,2863,5};
    for(unsigned i=0;i<packed.rows;i++)
        encode(packed,i,Row{INT64_MAX,11,i%13?I(i):INT64_MIN,i,i%5,i%3,0,0});
    for(unsigned i=0;i<packed.values;i++)packed.x[3*packed.rows+i]=(I(i)-110)*50000;
    assert(packed.valid());
    for(unsigned i=0;i<packed.states;i++)state(packed,reply,i);
    round_range(packed,reply,0,packed.values);
    I x{};
    assert(use_delta(packed,reply,111,50000,x) && x==1);
    assert(!use_delta(packed,reply,111,49999,x) && !use_delta(packed,reply,217,1,x));
    assert(packed.bytes()==12+12*packed.states+24*packed.rows+8*packed.values);
    assert(Reply::bytes(packed)==32*packed.rows+8*packed.values);
}
#ifdef V3_DRIVER_TEST
static Adapter gpu;
#else
static Input input;
static Output output;
#endif
static void repeated_groups(){
    v3::needs::WeightIndex dict;
    unsigned keys[129]{};
    for(unsigned k=0;k<std::size(keys);++k)for(unsigned l=1;l<=71;++l){
        auto& e=dict.lookup(keys+k,l);assert(!e.group);
        dict.insert(e,keys+k,l,k*71+l,2*l);
    }
    for(unsigned k=0;k<std::size(keys);++k)for(unsigned l=71;l;--l){
        auto& e=dict.lookup(keys+k,l);assert(e.first==k*71+l && e.count==2*l);
    }
}
static void bank_test(int ordinal,bool copy){
    using namespace bank;
    struct Node {Part part;};
    std::vector<Node> parts(2113);
    auto fill=[](Part& p,unsigned id,unsigned n,unsigned cols,unsigned values){
        p.reset(id,n);
        for(unsigned i=0;i<n;++i)
            p.encode(i,Row{I(i)+10,I(i%5),i%13?I(i)-42:INT64_MIN,i,i%cols,i%3,0,0});
        for(unsigned k=0;k<values;++k)p.append((I(k)-54)*11111);
        assert(p.seal() && p.valid());
    };
    for(unsigned i=0;i<parts.size();++i)fill(parts[i].part,i,41+i%71,19,501);
    fill(parts[0].part,0,23,11,0);
    fill(parts[5].part,5,1201,159,9000);
#ifdef V3_DRIVER_TEST
    Resident adapter;
    assert(adapter.init(ordinal,copy));
    auto run=[&](U gen){
        assert(adapter.run(parts,gen));
        return adapter.stats.jobs;
    };
#else
    (void)ordinal;(void)copy;
    std::vector<Image> old(parts.size());
    std::vector<std::vector<I>> pages(parts.size());
    auto run=[&](U gen){
        unsigned jobs=0;
        for(size_t i=parts.size();i<old.size();++i)old[i].epoch=0;
        for(unsigned id=0;id<parts.size();++id){
            auto& p=parts[id].part;
            Job job{};
            auto cost=old[id].plan(p,gen,job);
            if(!job.dirty){old[id].publish(p,gen);continue;}
            ++jobs;
            auto& page=pages[id];page.resize(p.words());
            job.page=page.data();
            std::vector<I> src(cost.up),dst(cost.down);
            pack(p,job,src.data());
            for(unsigned k=0;k<threads;++k)bank::patch(job,src.data(),dst.data(),k,threads);
            for(unsigned k=0;k<threads;++k)compute(job,k,threads);
            for(unsigned k=0;k<threads;++k)emit(job,dst.data(),k,threads);
            readback(p,job,dst.data());old[id].publish(p,gen);
        }
        return jobs;
    };
#endif
    auto compare=[&]{
        for(auto& node:parts){
            auto& p=node.part;
            std::vector<Prefix> expected;
            std::vector<I> rounded;
            p.calculate(expected,rounded);
            assert(!std::memcmp(expected.data(),p.prefix.data(),sizeof(Prefix)*p.rows));
            assert(std::equal(rounded.begin(),rounded.end(),p.rounded.begin()));
        }
    };
    assert(run(1)==parts.size());compare();
    assert(run(1)==0);compare();
#ifdef V3_DRIVER_TEST
    assert(!adapter.stats.bytes_in && !adapter.stats.bytes_out && adapter.stats.allocated);
#endif
    auto& p=parts[3].part;
    auto replay=[&](Part& x,unsigned step){
        x.reset(x.id,x.rows);
        for(unsigned i=0;i<x.rows;++i)
            x.encode(i,Row{I(i)+10+(step>=1 && i==2),I(i%5),
                step>=1 && i==6?-999999:(i%13?I(i)-42:INT64_MIN),i,
                unsigned(step>=3 && i==1?0:i%19),i%3,0,0});
        for(unsigned k=0;k<501;++k)x.append((I(k)-54)*11111+(step>=2 && k==7?100000:0));
        assert(x.seal());
    };
    replay(p,1);assert(run(1)==1);compare();
#ifdef V3_DRIVER_TEST
    assert(adapter.stats.patched==2 && adapter.stats.runs==2);
    assert(adapter.stats.bytes_out==8*(p.rows-2)+16*(p.rows-6));
#endif
    replay(p,2);assert(run(1)==1);compare();
#ifdef V3_DRIVER_TEST
    assert(adapter.stats.patched==1 && adapter.stats.runs==1 && adapter.stats.bytes_out==8);
#endif
    replay(p,3);assert(run(1)==1);compare();
    replay(p,3);assert(run(1)==0);compare();
    fill(p,800,817,13,6701);assert(run(1)==1);compare();
    fill(p,800,817,13,0);run(1);compare();
    fill(p,800,817,13,7050);assert(run(1)==1);compare();
    assert(run(2)==parts.size());compare();
    // Signed limits, odd tails, prefix overflow of int32 but not uint64,
    // very large raw values and the signed wrap in the original rounder.
    p.reset(321,5);
    const I nums[]={INT32_MAX,1,INT32_MIN,INT64_MAX,INT64_MIN};
    for(unsigned i=0;i<5;++i){
        p.encode(i,Row{nums[i],0,nums[4-i],i,i%2,i%3,0,0});
        p.append(nums[i]);
    }
    assert(p.seal() && !(p.narrow&(small_size|small_money|small_result)));
    assert(run(2)==1);compare();
    p.reset(321,3);
    for(unsigned i=0;i<3;++i){
        p.encode(i,Row{INT32_MAX,0,-17,i,0,0,0,0});
        p.append(i==0?INT32_MIN:INT32_MAX);
    }
    assert(p.seal() && !(p.narrow&small_size) && (p.narrow&small_result));
    assert(run(2)==1);compare();
    parts.resize(1);run(2);compare();
    parts.resize(2);fill(parts.back().part,1,42,19,501);assert(run(2)==1);compare();
    auto& second=parts[1].part;
    replay(second,1);assert(run(2)==1);compare();
    // Independent full reference vs both incremental paths, including
    // shrinking/regrowing spans, scattered edits and new identities.
    parts.resize(1);
    Part cpu;
    for(unsigned pass=0;pass<73;++pass){
        auto n=unsigned(140+pass%3);
        for(auto* cur:{&parts[0].part,&cpu}){
            cur->reset(pass/37,n);
            for(unsigned i=0;i<n;++i){
                auto change=(i%43==0 || i>120) && pass%4;
                cur->encode(i,{I(change?pass:i),I(i/3),i%11?I(i)-81:INT64_MIN,i,
                               (change?pass:i)%11,i%3,0,0});
            }
            for(unsigned i=0;i<300+pass%7;++i)
                cur->append(i==181?INT64_MAX:((i%37==0 || (i>=160 && i<190))?I(pass):I(i))*111111);
            assert(cur->seal());
        }
        cpu.cpu();run(2);compare();
        auto& g=parts[0].part;
        assert(!std::memcmp(g.prefix.data(),cpu.prefix.data(),n*sizeof(Prefix)));
        assert(!std::memcmp(g.rounded.data(),cpu.rounded.data(),g.values*sizeof(I)));
    }
    std::puts("PASS row/interval updates, changed suffixes and independent CPU/GPU differential tests");
    std::puts("PASS resident states, >65536 rows / >1M qualifications, wide types, partial patches, grow and session reset");
}
int main(int argc,char** argv){
    repeated_groups();
#ifdef V3_DRIVER_TEST
    if(argc<2)return 2;
    bank_test(std::atoi(argv[1]),argc>2);
#else
    bank_test(0,false);
#endif
    sparse_test();
    {
#ifdef V3_DRIVER_TEST
        Adapter sparse_gpu;
        if(argc<2 || !sparse_gpu.init_sparse(unsigned(std::atoi(argv[1])),argc>2))return 3;
        std::memcpy(&sparse_gpu.packet(),&packed,packed.directory_bytes());
        std::memcpy(sparse_gpu.packet().x,packed.x,packed.bytes()-packed.directory_bytes());
        assert(sparse_gpu.run_sparse());
        auto& result=sparse_gpu.reply();
#else
        static sparse::Reply result;
        for(unsigned b=packed.blocks();b--;)for(unsigned i=threads;i--;)sparse::column(packed,result,b,i);
#endif
        assert(!std::memcmp(result.x,reply.x,sparse::Reply::bytes(packed)));
        std::puts("PASS sparse prefixes, zero and changed lanes, parallel claims and epoch turnover");
    }
#ifdef V3_DRIVER_TEST
    if(argc<2 || !gpu.init(unsigned(std::atoi(argv[1])),argc>2))return 2;
    auto& input=gpu.input();auto& output=gpu.output();
    std::printf("CUDA LUID %016llx mapped %u\n",gpu.device.luid,unsigned(gpu.device.mapped));
#else
    (void)argc;(void)argv;
#endif
    assert(round_100k(49999)==0 && round_100k(-49999)==0);
    assert(round_100k(50000)==1 && round_100k(-50000)==-1);
    assert(allowed(true,true,41,40) && !allowed(true,false,40,41));
    assert(allowed(false,false,42,42) && !allowed(false,true,42,41));
    assert(threshold(-1,3,45)==45 && threshold(7,0,87)==87 && threshold(1,3,100000)==33333);
    for(unsigned n:{1u,4096u,4097u,27123u,max_rows}){
        input.states=input.rows=input.values=0;
        while(input.rows<n){
            auto& s=input.state[input.states++];
            s={input.states,input.rows,0,16};
            while(input.rows<n && s.count<417){
                const unsigned i=input.rows++;
                auto& r=input.row[i];
                r={I(i+1),I(i%7),i%13==0?INT64_MIN:I(i%19)-9,i,i%16,i%3,input.values,16};
                if(i%37==0)r.workers=INT64_MAX;
                for(unsigned j=0;j<r.length;j++)input.x[input.values++]=(I(i)-30000)*73331+j;
                ++s.count;
            }
        }
        assert(input.valid());cpu(input,expected);
        assert(input.bytes()==12+16*input.states+48*input.rows+8*input.values);
        assert(Output::bytes(input)==32*input.rows+8*input.values);
#ifdef V3_DRIVER_TEST
        assert(gpu.run());
#else
        for(unsigned b=input.blocks();b--;)for(unsigned i=threads;i--;)column(input,output,b,i);
#endif
        assert(!std::memcmp(output.sum,expected.sum,input.rows*sizeof(Prefix)));
        assert(!std::memcmp(output.rounded,expected.rounded,input.values*sizeof(I)));
        auto& r=input.row[0];assert(matches(r,r.id,r.type,r.category,plus(r.workers,r.dependents),r.balance));
        assert(!matches(r,r.id+1,r.type,r.category,plus(r.workers,r.dependents),r.balance));
        ++r.first;assert(!input.valid());--r.first;
        ++input.state[0].count;assert(!input.valid());
    }
    input.values=max_values+1;assert(!input.valid());
    std::puts("PASS ordered state prefixes, repeated keys, signed rounding, 4097/65536 rows and stale identities");
}
