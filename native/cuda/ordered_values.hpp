#pragma once
#include "market_batch.hpp"
#include <cstring>

namespace v3::cuda_market::ordered {
constexpr unsigned width=8, needs=2, batch_size=128;
#ifdef __CUDACC__
#define ORDER_HD __host__ __device__
#else
#define ORDER_HD
#endif
struct Pair { I num,den; };
struct Price {
    Pair local,world,extra[2];
    I access;
};
struct Need { Request input; I local,world; };
struct Demand {
    Need rows[needs];
    I access,price,limit;
    unsigned count,local;
};
struct Item { Price price; Demand demand; };
struct Answer { I before,after,delta; };
static_assert(sizeof(Price)==72 && sizeof(Answer)==24 && sizeof(Item)==1960);

ORDER_HD inline I blend(I local,I world,I access) noexcept {
    const I inverse=I(U(market::kFixedScale)-U(access));
    return I(U(market::fixed_mul_100k(inverse,local))+U(market::fixed_mul_100k(access,world)));
}
ORDER_HD inline I ratio(Pair p,Pair extra) noexcept {
    const I den=I(U(p.den)+U(extra.den));
    return den<=0 ? market::kFixedScale : market::fixed_div_100k(I(U(p.num)+U(extra.num)),den);
}
ORDER_HD inline I projected(I amount,I target,I total,I price) noexcept {
    using namespace market;
    const I portion=fixed_div_100k(target,total);
    return fixed_div_100k(fixed_mul_100k(amount,portion),price);
}
// Arithmetic only. The original caller owns all state, score folds and RNG.
template<class Input>
ORDER_HD inline Answer compute(const Input& x) noexcept {
    const Price& v=x.price;
    const Pair p{blend(v.local.num,v.world.num,v.access),blend(v.local.den,v.world.den,v.access)};
    Answer a{ratio(p,v.extra[0]),ratio(p,v.extra[1]),0};
    const auto& d=x.demand;
    U sum=0;
    for(unsigned j=0;j<d.count && j<needs;++j) {
        const auto& r=d.rows[j];
        const Result m=evaluate_rows(r.input);
        if(m.sum_orig_clamped<=0 || m.sum_new_clamped<=0)continue;
        const I amount=blend(r.local,r.world,d.access);
        const I old=projected(amount,m.target_orig_clamped,m.sum_orig_clamped,d.price);
        const I fresh=projected(amount,m.target_new_clamped,m.sum_new_clamped,d.price);
        sum+=U(fresh)-U(old);
    }
    a.delta=I(sum);
    if(d.local)a.delta=d.limit<0 ? market::clamp_exact(a.delta,d.limit,0)
                                : market::clamp_exact(a.delta,0,d.limit);
    return a;
}
// One DMA transfer. Headers precede a dense row array. Offset units are
// rows; only the GPU creates device pointers, never the game thread.
struct Ref { I local,world,divisor; unsigned first,count; };
struct Header { Price price; I access,unit,limit; unsigned count,local; Ref refs[needs]; };
static_assert(sizeof(Header)==168 && sizeof(Header)+needs*max_rows*sizeof(Row)==sizeof(Item));
inline size_t pack(void* buffer,const Item* items,unsigned n) noexcept {
    if(!buffer || !items || !n || n>batch_size)return 0;
    auto* out=static_cast<unsigned char*>(buffer);
    auto* rows=out+n*sizeof(Header);
    unsigned offset=0;
    for(unsigned i=0;i<n;++i){
        const auto& d=items[i].demand;
        if(d.count>needs)return 0;
        Header h{items[i].price,d.access,d.price,d.limit,d.count,d.local,{}};
        for(unsigned j=0;j<d.count;++j){
            const auto& r=d.rows[j];
            if(r.input.count>max_rows)return 0;
            h.refs[j]={r.local,r.world,r.input.divisor,offset,r.input.count};
            std::memcpy(rows+offset*sizeof(Row),r.input.rows,r.input.count*sizeof(Row));
            offset+=r.input.count;
        }
        std::memcpy(out+i*sizeof(Header),&h,sizeof(h));
    }
    return n*sizeof(Header)+offset*sizeof(Row);
}
ORDER_HD inline Answer project(const Header* headers,unsigned n,unsigned i) noexcept {
    struct Rows { I divisor; unsigned count; const Row* rows; };
    struct NeedView { Rows input; I local,world; };
    struct DemandView { I access,price,limit; unsigned count,local; NeedView rows[needs]; };
    struct View { const Price& price; DemandView demand; };
    const auto& h=headers[i];
    const auto* rows=reinterpret_cast<const Row*>(headers+n);
    View v{h.price,{h.access,h.unit,h.limit,h.count,h.local,{}}};
    for(unsigned j=0;j<h.count && j<needs;++j){
        const auto& ref=h.refs[j];
        v.demand.rows[j]={{ref.divisor,ref.count,rows+ref.first},ref.local,ref.world};
    }
    return compute(v);
}
#undef ORDER_HD

// A counter controls speculation only. Neither a tag nor an address authorizes
// a result; the consumer must compare all of its current numerical inputs.
struct Confidence {
    unsigned score=2;
    bool predict()const noexcept {return score>=2;}
    void train(bool right) noexcept {
        if(right){if(score<3)++score;}
        else if(score)--score;
    }
};

struct Order {
    enum class Stage { first, second, demand, invalid };
    Stage stage=Stage::first;
    unsigned next{},index{};
    // The engine can skip goods whose net quantities are both zero.
    bool first(const unsigned* ids,unsigned count,unsigned id) noexcept {
        if(stage!=Stage::first || count>width || !ids)return stop();
        while(next<count && ids[next]!=id)++next;
        if(next==count)return stop();
        index=next++;
        stage=Stage::second;
        return true;
    }
    bool consume(Stage required,unsigned expected,unsigned id,bool has_market) noexcept {
        if(required==Stage::first || required==Stage::invalid || stage!=required || expected!=id)
            return stop();
        stage=required==Stage::second && has_market ? Stage::demand : Stage::first;
        return true;
    }
    bool stop() noexcept {stage=Stage::invalid;return false;}
};

inline U fingerprint(const Item& x) noexcept {
    // Cheap distribution only. Compare the full input even on a hash hit.
    U h=U(x.price.extra[1].num)^(U(x.price.extra[1].den)<<13);
    h^=U(x.price.local.num)+U(x.price.world.num)*0x9e3779b97f4a7c15ULL;
    h^=U(x.price.local.den)*37+U(x.price.world.den)*131+U(x.price.access);
    for(unsigned j=0;j<x.demand.count && j<needs;++j) {
        const auto& m=x.demand.rows[j];
        h^=U(m.local)*7+U(m.world)*317;
        for(unsigned i=0;i<m.input.count && i<max_rows;++i) {
            const auto& r=m.input.rows[i];
            h=(h^(U(r.delta)+U(r.state)*11+U(r.original)*23+r.target))*0xbf58476d1ce4e5b9ULL;
        }
    }
    h=(h^(h>>30))*0x94d049bb133111ebULL;
    return h^(h>>31);
}
} // namespace v3::cuda_market::ordered
