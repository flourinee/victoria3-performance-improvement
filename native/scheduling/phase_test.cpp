#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "phase_columns.hpp"
#include "phase_pages.hpp"
#include "../ai/action_batch.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#ifdef V3_DRIVER_TEST
#include "../cuda/phase_driver.hpp"
#endif
using namespace v3::phase;
static Bank mirror;
static Out expected;
#ifndef V3_DRIVER_TEST
static In storage;
#endif
int main(int argc,char** argv){
#ifdef V3_DRIVER_TEST
    Driver driver;
    if(argc!=2 || !driver.init(unsigned(std::atoi(argv[1]))))return 2;
    auto& src=*driver.src;
    auto& dst=*driver.dst;
    unsigned ticket=0,finished=0;
#else
    (void)argc;(void)argv;
    auto& src=storage;
    auto& dst=expected;
#endif
    auto send=[&](Kind kind,unsigned key){
        Job cmd{kind,key};
        cpu(src,mirror,expected,cmd);
#ifdef V3_DRIVER_TEST
        issue(src,++ticket,cmd);
#endif
    };
    auto flush=[&]{
#ifdef V3_DRIVER_TEST
        for(int i=0;i<6 && finished<ticket;++i){
            assert(driver.run());
            while(finished<ticket && ready(dst,finished+1))++finished;
        }
        assert(finished==ticket);
#endif
    };
    for(unsigned week=0;week<3;++week){
        for(unsigned j=0;j<states;++j){
            src.state[j]={{50000,100000,50000},j*16,16,j*3,2};
            for(unsigned n=0;n<16;++n)
                src.row[16*j+n]={I(week+j),4,100000,0,0,3};
            src.item[j*3]={100000,0,0};src.item[j*3+1]={-10000,1,0};src.item[j*3+2]={50000,0,0};
            send(Demand,j);
        }
        flush();
        for(unsigned i=0;i<states;++i){
            assert(!std::memcmp(&expected.state[i],&dst.state[i],sizeof(Values)));
            assert(dst.total[i*16]==i+week+4);
            assert(dst.state[i].x[0]==16*150000*I(week+i+2));
        }
        // Poison host replies. The market can only be correct if it
        // consumes the device-resident state pages, preserving duplicates.
#ifdef V3_DRIVER_TEST
        std::memset(dst.state,0,sizeof(dst.state));
#endif
        for(unsigned i=0;i<markets;++i){
            src.market[i]={i*3,3};
            src.member[i*3]={i*2,0,50000};
            src.member[i*3+1]={i*2+1,0,100000};
            src.member[i*3+2]={i*2,0,0};
            send(Market,i);
        }
        src.delta[0]={-5,1,16,0};src.changed[0]={0,1};send(Refresh,0);
        for(unsigned i=0;i<states;++i){
            for(unsigned k=0;k<scalars;++k)src.stats[i].x[k]=I(week+i+k);
            send(Census,i);
        }
        flush();
        assert(!std::memcmp(expected.market,dst.market,sizeof(expected.market)));
        assert(!std::memcmp(expected.blend,dst.blend,sizeof(expected.blend)));
        assert(dst.total[16]==-4);
        for(unsigned i=0;i<countries;++i){
            src.country[i]={2*i,2};src.province[2*i]=2*i;src.province[2*i+1]=2*i+1;
            send(Country,i);
        }
        v3::action_batch::Layout a;
        for(unsigned i=0;i<v3::action_batch::kinds;++i)assert(a.append(i));
        std::memcpy(&src.period[0],&a.input,sizeof(Periods));send(Action,0);
        flush();
        assert(!std::memcmp(expected.prefix,dst.prefix,sizeof(expected.prefix)));
        assert(dst.prefix[1].x[1]==I(2*week+3));
        v3::action_batch::Table ref;
        v3::action_batch::cpu_table(a.input,ref);
        assert(!std::memcmp(&ref,&dst.table[0],sizeof(ref)));
    }
    static PagePool pool;
    pool.request(rows+1,items+2);
    assert(!pool.grow(src,dst,expected,[](auto&,auto*&,auto*&){return false;}));
    assert(pool.nrows==rows && pool.nitems==items);
#ifdef V3_DRIVER_TEST
    assert(driver.grow(pool,expected));
#else
    assert(pool.grow_host(src,dst));
#endif
    assert(pool.nrows==2*rows && pool.nitems==2*items);
    v3::needs::Row crossing[]={{7,2,100000,0,0,2},{11,4,100000,0,0,2}};
    v3::needs::Item weights[]={{100000,0,0},{-50000,1,0}};
    src.row.copy(rows-1,crossing,2);src.item.copy(items-1,weights,2);
    src.state[0]={{100000,100000,100000},rows-1,2,items-1,2};
    send(Demand,0);flush();
    assert(dst.state[0].x[0]==2400000 && dst.state[0].x[1]==-1200000);
    assert(dst.total[rows-1]==9 && dst.total[rows]==15);
    src.delta[rows]={100,100,rows,0};src.changed[0]={rows,1};
    send(Refresh,0);flush();
    assert(dst.total[rows]==200 && dst.total[rows-1]==9);
    std::puts("PASS failed reservation, add pages and cross-page demand / population refresh");
    std::puts("PASS asynchronous phases: 2048 states, 32768 pops, device-only markets, refreshed totals, country prefixes, AI masks, ring reuse");
}
