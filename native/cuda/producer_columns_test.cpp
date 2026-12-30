#include "producer_columns.hpp"
#include <cassert>
#include <thread>
#include <vector>
#ifdef V3_DRIVER_TEST
#include "producer_columns_driver.hpp"
#endif
using namespace v3::producer_columns;
int main(int argc,char** argv) {
    Ring<16> q;
    U i{},j{};
    assert(!q.reserve(1,i));
    I data[32]{};
    q.bind(data);
    assert(q.reserve(6,i) && q.reserve(8,j));
    q.publish(j,8);
    assert(!q.available(16,14));
    assert(!q.reserve(3,j) && q.dropped==3);
    q.publish(i,6);
    assert(q.available(10,14)==6 && q.available(16,14)==14);
    q.release(14);
    assert(q.reserve(8,i) && i==14);
    q.publish(i,8);
    assert(q.available(8,22)==8);
    q.release(8);
    assert(q.reserve(2,i));
    q.cancel(i,2);
    assert(!q.available(16,24) && q.skip() && q.tail.load()==24 && !q.skip());
    assert(evaluate(StateMerge,INT64_MAX,1)==INT64_MIN);
    assert(evaluate(Orders,-55555,30000)==-16666);
    assert(evaluate(Potential,200000,150000)==300000);
    std::vector<std::thread> workers;
    for(unsigned n=0;n<4;++n)workers.emplace_back([&,n]{
        U at{};
        assert(q.reserve(4,at));
        for(unsigned z=0;z<4;++z)q.x[(at+z)&15]=n+1;
        q.publish(at,4);
    });
    for(auto& t:workers)t.join();
    assert(q.available(16,q.head)==16);
    I sum=0;for(int n=0;n<16;++n)sum+=q.x[n];
    assert(sum==40);
#ifdef V3_DRIVER_TEST
    auto ctrl=std::make_unique<Controller>();
    if(!ctrl->init(argc==2?unsigned(std::atoi(argv[1])):0))return 2;
    for(unsigned pass=0;pass<3;++pass){
        for(unsigned lane=0;lane<Lanes;++lane){
            auto& page=ctrl->pages[lane];
            for(unsigned n=0;n<1000;++n){
                U pos{};
                assert(page.reserve(127,pos));
                for(unsigned z=0;z<127;++z){
                    auto idx=(pos+z)&Page::mask;
                    page.x[idx]=I(z*54763)-100000;
                    page.y[idx]=z==2?INT64_MAX:I(n)*197;
                    page.meta[idx].expected=evaluate(lane,page.x[idx],page.y[idx]);
                }
                page.publish(pos,127);
            }
        }
        if(!ctrl->drain())return 3;
    }
    for(auto& s:ctrl->stats)assert(s.rows==381000 && s.splits && !s.cpu_diff && !s.direct_diff && !s.copy_diff);
    std::printf("PASS 3 lanes x 381000 rows, direct, staged, CPU, wrap; luid=%llx\n",ctrl->dev.luid);
#else
    (void)argc;(void)argv;
#endif
}
