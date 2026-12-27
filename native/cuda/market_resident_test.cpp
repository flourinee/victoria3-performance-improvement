#include "market_resident.hpp"
#include <cassert>
#include <cstdio>
#include <random>

using namespace v3::cuda_market;
int main() {
    std::mt19937_64 rng(775377);
    for (unsigned test=0; test<4096; ++test) {
        Request q{};
        q.divisor = test%13 ? 200000 : 0;
        q.count = 1 + test%16;
        for(unsigned j=0; j<q.count; ++j) {
            auto& r=q.rows[j];
            r.original = test%7 ? I(rng()%100000) : I(rng());
            r.state = I(rng()%30000);
            r.delta = -200000;
            r.weight = test%3 ? 100000 : I(rng());
            r.minimum = 700;
            r.maximum = 90000;
            r.price = short(rng());
            r.target = j%3 == 0;
        }
        Resident s{};
        assert(s.bind(q));
        for (int round=0; round<32; ++round) {
            unsigned mask = round ? unsigned(rng()) & ((1u<<q.count)-1) : 0;
            I changes[max_rows]{};
            unsigned k=0;
            for (unsigned j=0;j<q.count;j++) if (mask & (1u<<j)) {
                changes[k++] = q.rows[j].delta = round%5 ? I(rng()%100000) : I(rng());
            }
            auto got=s.apply(mask,changes);
            auto expected=evaluate(q);
            assert(!std::memcmp(&got,&expected,sizeof(Result)));
        }
        q.count = max_rows+1;
        assert(!s.bind(q) && s.count == 0);
    }
    Edit entries[3]{};
    I values[3*max_rows]{}, input[2]={3,-1};
    unsigned widths[]={2,1,16};
    Journal j{entries,values,widths,3,2,1};
    assert(j.append(0,3,input,2));
    assert(j.append(2,32768,input,1));
    assert(j.used==3 && j.device==1 && j.device_values==2);
    assert(!j.append(2,1,input,1) && !j.ok);
    for (unsigned mask : {0u,2u,3u,65536u}) {
        Journal bad{entries,values,widths,3,2,1};
        assert(!bad.append(1,mask,input,1));
    }
    Journal error{entries,values,widths,3,2,1};
    assert(!error.append(0,1,input,2) && !error.append(0,1,input,1));
    std::puts("PASS 131072 resident market updates, wrap, masks and order");
}
