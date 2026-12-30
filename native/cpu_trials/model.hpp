#pragma once
#include "../cuda/upstream.hpp"  // portable integer reference, no CUDA dependency
#include "../scheduling/census.hpp"

namespace v3::cpu_trials {
using upstream::I;
using upstream::U;
using upstream::F;
using upstream::plus;
using upstream::minus;
using upstream::scale;
using upstream::fixed_mul_100k;
using upstream::fixed_div_100k;

enum Option:unsigned { AI=1, Mod=2, Population=4, Growth=8, Consumption=16, All=31 };
inline bool product(I x,I y,I& answer){
    I raw;
    if(__builtin_mul_overflow(x,y,&raw))return false;
    answer=raw/F;
    return true;
}
// When the larger operand is an exact multiple of F, the native split
// multiply has a zero remainder. Keep the wrapped product of the quotient.
inline I rate(I total,I scaled,I factor){
    if(total>=0 && total<=INT64_MAX/F && scaled>=factor)
        return I(U(total)*U(factor));
    return fixed_mul_100k(scaled,factor);
}
inline upstream::Change grow(upstream::GrowthInput g){
    I total=plus(g.p0,g.p1),n=scale(total);
    I x=rate(total,n,g.a0),y=rate(total,n,g.b0);
    upstream::Change z{};
    z.da=minus(x,rate(total,n,g.a1))/F;
    z.db=minus(y,rate(total,n,g.b1))/F;
    if(g.u>=F){
        z.x0=fixed_div_100k(fixed_mul_100k(x,g.t),g.u);
        z.x1=minus(x,z.x0);
        z.y1=fixed_div_100k(fixed_mul_100k(y,g.c),g.u);
        z.y0=minus(y,z.y1);
    }else{
        z.x1=fixed_div_100k(fixed_mul_100k(x,g.c),g.v);
        z.x0=minus(x,z.x1);
        z.y0=fixed_div_100k(fixed_mul_100k(y,g.t),g.v);
        z.y1=minus(y,z.y0);
    }
    auto d=plus(minus(scale(g.p0),z.y0),z.x0);
    if(d<0)z.y0=plus(z.y0,d);
    d=plus(minus(scale(g.p1),z.y1),z.x1);
    if(d<0)z.y1=plus(z.y1,d);
    return z;
}
inline bool nonzero(I raw){return U(raw)+49999>=99999;}
} // namespace v3::cpu_trials
