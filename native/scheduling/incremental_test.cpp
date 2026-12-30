#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "demand_delta.hpp"
#include "weight_sum.hpp"
#include "phase_reservation.hpp"
#include "resident_dirty.hpp"
#include <cassert>
#include <cstdio>
#include <random>
#include <thread>

using namespace v3;
using namespace v3::needs;
static void test_demand(){
    delta::State state;
    delta::Frame input;
    std::mt19937 rng(314159);
    auto check=[&](unsigned epoch,unsigned id,unsigned n,unsigned width,unsigned edit,unsigned rule){
        input.reset({I(rule),250000,96000},width);
        std::vector<U> full(width);
        for(unsigned i=0;i<n;++i){
            input.ids.push_back(i==edit?i|0x2000000:i);
            const unsigned start=input.items, count=i%9;
            I a=I(i)+1,b=I(i%13),base=I(170000+i%73),mod=I(i%19)-25;
            bool adjusted=i%2;
            for(unsigned k=0;k<count;++k){
                auto value=I((i+3)*k%310001)-10000;
                assert(input.add(value,(k+i)%width));
            }
            assert(input.append(a,b,base,mod,adjusted,start,count));
            auto q=coefficient(input.rules,input.row[i]);
            for(unsigned j=0;j<count;++j){
                auto t=input.item[start+j];
                full[t.key]+=U(market_delta_fast::fixed_mul_100k(q,t.weight));
            }
        }
        delta::Counts counts;
        assert(state.update(epoch,id,input,counts));
        assert(counts.kept+counts.inserted==state.old.terms);
        for(unsigned i=0;i<width;++i)assert(U(state.values[i])==full[i]);
        return counts;
    };
    for(unsigned n:{0u,1u,511u,512u,513u,4097u,65537u,220001u}){
        assert(check(1,55,n,97,~0u,90000).changed || !n);
        assert(check(1,55,n,97,~0u,90000).unchanged==n);
        if(n>0)assert(check(1,55,n,97,n/2,90000).changed==2);
        assert(check(1,55,n,97,n/2,80000).changed==n);
        assert(check(2,55,n,97,n/2,80000).changed==n);
        assert(check(2,56,n,97,n/2,80000).changed==n);
    }
    for(int i=0;i<100;++i)check(2,56,rng()%850,rng()%5+1,rng()%900,50000);
    input.reset({100000,100000,50000},1);
    input.ids.push_back(31);assert(input.add(-100003,0));
    assert(input.append(12,18,93455,0,true,0,1));
    delta::Counts counts;
    assert(state.update(5,31,input,counts));
    auto old=state.values[0];
    input=state.old;input.item[0].weight=100003;counts={};
    assert(state.update(5,31,input,counts) && state.values[0]==-old);
    assert(counts.removed==1 && counts.inserted==1);
    input=state.old;
    input.ids.push_back(32);assert(input.append(4,3,93455,0,true,0,1));
    assert(state.update(5,31,input,counts) && counts.kept==1 && counts.rebuilt==0);
    input=state.old;std::swap(input.ids[0],input.ids[1]);std::swap(input.row[0],input.row[1]);
    assert(state.update(5,31,input,counts) && counts.moved==2 && counts.changed==0);
    input=state.old;input.row[0].first=1;assert(!state.update(5,31,input,counts));
}
static void test_sparse(){
    static resident::WriteSet<1048579> s;
    assert(!s.mark(1048579));
    for(auto pos:{0u,64u,65u,4096u,1048578u})assert(s.mark(pos));
    unsigned prev=0;
    assert(s.drain([&](unsigned i){assert(!i || i>prev);prev=i;if(!i)s.mark(0);})==5);
    assert(s.drain([](unsigned i){assert(!i);})==1);
    assert(!s.drain([](unsigned){assert(false);}));
    std::atomic<unsigned> writers{4};
    std::thread tasks[4];std::vector<bool> seen(1048579);
    for(unsigned i=0;i<4;++i)tasks[i]=std::thread([&,i]{
        for(unsigned k=i;k<seen.size();k+=4)s.mark(k);
        --writers;
    });
    auto visit=[&](unsigned i){assert(!seen[i]);seen[i]=true;};
    while(writers.load())s.drain(visit);
    for(auto& t:tasks)t.join();
    s.drain(visit);
    assert(std::all_of(seen.begin(),seen.end(),[](bool b){return b;}));
}
static void test_arena(){
    phase::Reservation a;
    unsigned r=0,k=0;
    assert(!a.take(3,12,10,10,r,k));
    assert(a.take(3,8,10,10,r,k) && !r && !k);
    assert(!a.take(~0u,0,10,10,r,k));
    assert(!a.take(2,3,10,10,r,k));
    assert(a.take(7,2,10,10,r,k) && r==3 && k==8 && a.used()==10);
    a.reset();
    std::thread jobs[8];std::atomic<unsigned> used[1000]{};
    for(auto& job:jobs)job=std::thread([&]{
        unsigned i,j;
        while(a.take(1,2,1000,2000,i,j)){assert(j==i*2);++used[i];}
    });
    for(auto& job:jobs)job.join();
    for(auto& n:used)assert(n==1);
}
static void test_weights(){
    std::mt19937 rng(7123);
    for(unsigned width:{1u,7u,63u,64u,65u,89u,129u,510u}){
        std::vector<U> active((width+63)/64);
        std::vector<U> values(width);
        std::vector<int> ids(300);
        for(unsigned loop=0;loop<90;++loop){
            for(auto& w:active)w=loop?U(rng())<<32|rng():0;
            for(auto& v:values)v=U(rng())<<32|rng();
            U expected=0,selected=0;
            for(auto& id:ids){
                id=int(rng()%(width+3))-1;
                if(id>=0 && unsigned(id)<width && (active[id/64]&(U(1)<<(id%64)))){
                    expected+=values[id];++selected;
                }
            }
            U sum,visited,present;
            assert(weights::sum(width,unsigned(ids.size()),
                [&](unsigned i,int& k){k=ids.at(i);return true;},
                [&](unsigned word){return active.at(word);},
                [&](unsigned k,U& v){v=values.at(k);return true;},sum,visited,present));
            assert(sum==expected && present==selected);
            if(width<=64 && !active[0])assert(!visited);
            weights::Dependencies group;
            active[0]|=1;
            for(unsigned level=0;level<4;++level){
                values[0]=rng();active[0]^=U(2);
                U shared=0,ref=0;
                for(auto k:ids)if(k>=0 && unsigned(k)<width && (active[k/64]&(U(1)<<(k%64))))ref+=values[k];
                assert(group.evaluate(&ids,ids.data(),&values,width,unsigned(ids.size()),
                    [&](unsigned i,int& k){k=ids.at(i);return true;},
                    [&](unsigned i){return active.at(i);},
                    [&](unsigned i,U& v){v=values.at(i);return true;},sum,visited,present,shared));
                assert(sum==ref && visited+shared==ids.size());
                assert(level?shared==ids.size():!shared);
            }
        }
    }
}
int main(){
    test_weights();
    test_sparse();test_arena();test_demand();
    std::puts("PASS sparse concurrent journal, transactional reservations, dynamic demand deltas and full recompute");
}
