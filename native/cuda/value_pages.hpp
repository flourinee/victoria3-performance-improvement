#pragma once
#include "ordered_values.hpp"

// Study only. Every row is a numeric snapshot, including an independent
// native answer on the host. The device cannot publish to simulation state.
namespace v3::value_study {
using cuda_market::I;
using cuda_market::U;
using cuda_market::ordered::Pair;
enum Kind : unsigned { Trade, World, Investment, Kinds };
constexpr unsigned goods = 128, slots = 65536, batch = 4096;
struct Good {
    I base;
    unsigned id, local;
};
struct Basis {
    Pair state, market;
    I access;
    unsigned owner, good, kind, route;
};
struct Row {
    Basis base;
    Good definition;
    Pair delta;
    I native;
};
struct Job { Pair delta; unsigned index, good; };
struct Patch { Basis base; unsigned index, reserved; };
struct Book { Good definitions[goods]; Basis bases[slots]; };
#ifdef __CUDACC__
#define VALUE_HD __host__ __device__
#else
#define VALUE_HD
#endif
VALUE_HD inline I evaluate(const Good& g, const Basis& b, Pair delta) {
    using namespace cuda_market::ordered;
    if (b.kind == Trade)
        return market_delta_fast::fixed_mul_100k(g.base, I(U(b.access)+100000));
    if (b.kind == World) return I(U(b.state.num)+U(delta.num));
    const I access = g.local ? 0 : b.access;
    return ratio({blend(b.state.num,b.market.num,access),blend(b.state.den,b.market.den,access)},delta);
}
#undef VALUE_HD
static_assert(sizeof(Good)==16 && sizeof(Basis)==56 && sizeof(Job)==24 && sizeof(Patch)==64);
} // namespace v3::value_study
