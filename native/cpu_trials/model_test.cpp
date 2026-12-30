#include "model.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <random>

int main(){
    using namespace v3::cpu_trials;
    std::mt19937_64 gen(4121);
    for(int i=0;i<120000;i++){
        I x=I(gen()),y=I(gen()),r{};
        if(i%2==0)x=I(int(x));
        if(i%3==0)y=I(int(y));
        if(i%7==0)y=i%17-8;
        if(product(x,y,r))assert(r==fixed_mul_100k(x,y));
        assert(rate(x,scale(x),y)==fixed_mul_100k(scale(x),y));
        assert(nonzero(x)==(v3::census::round_100k(x)!=0));
        const I t=I(gen()%100001);
        v3::upstream::GrowthInput g{I(gen()%5000000),I(gen()%3000000),x,I(gen()%200000),y,
                                     I(gen()%200000),t,F-t,i%2?F:0,i%5?F:0};
        if(i%11==0)g.p0=INT64_MAX;
        auto a=v3::upstream::grow(g),b=v3::cpu_trials::grow(g);
        assert(!std::memcmp(&a,&b,sizeof a));
    }
    assert(nonzero(-50000) && !nonzero(-49999) && nonzero(50000) && !nonzero(49999));
    std::puts("PASS 120000 CPU growth and product cases, wrap and signed rounding");
}
