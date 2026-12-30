#pragma once
#include "dual_columns.hpp"

// One state owns a contiguous, ordered row range. Nothing on the wire
// points at an engine object, including when the CUDA buffer is mapped.
#ifdef __CUDACC__
#define CENSUS_HD __host__ __device__
#else
#define CENSUS_HD
#endif
namespace v3::census {
using dual::I;
using dual::U;
using dual::plus;
constexpr unsigned max_states=2048, max_rows=65536, max_values=1<<20;
constexpr unsigned types=64, threads=128;
enum Mode:unsigned { Check=25, Cpu, Gpu, Local, MaskCheck, MaskCpu, MaskGpu };
struct State {unsigned id,first,count,columns;};
struct Row {
    I workers,dependents,balance;
    unsigned id,type,category,first,length;
};
struct Prefix {I category,negative,positive,type;};
struct Input {
    unsigned states,rows,values;
    State state[max_states];
    Row row[max_rows];
    I x[max_values];
    size_t directory_bytes()const{return offsetof(Input,state)+states*sizeof(State);}
    size_t bytes()const{return directory_bytes()+rows*sizeof(Row)+values*sizeof(I);}
    unsigned blocks()const{return states+(values+threads-1)/threads;}
    bool valid()const{
        if(!states || !rows || states>max_states || rows>max_rows || values>max_values)return false;
        unsigned pos=0,index=0;
        for(unsigned j=0;j<states;j++){
            auto s=state[j];
            if(s.first!=pos || s.count>rows-pos || s.columns>types)return false;
            for(unsigned i=0;i<s.count;i++){
                const auto& r=row[pos++];
                if(r.type>=s.columns || r.category>2 || r.first!=index ||
                   r.length>types || r.length>values-index)return false;
                index+=r.length;
            }
        }
        return pos==rows && index==values;
    }
};
struct Output {
    Prefix sum[max_rows];
    I rounded[max_values];
    static size_t bytes(const Input& in){return in.rows*sizeof(Prefix)+in.values*sizeof(I);}
};
CENSUS_HD inline I round_100k(I x){
    return plus(x,x<0?-50000:50000)/100000;
}
// A column advances in native population order. At each row retain the
// prefix that is visible to the next lookup, not just the state total.
CENSUS_HD inline void column(const Input& in,Output& out,unsigned block,unsigned lane){
    if(block>=in.states){
        unsigned i=(block-in.states)*threads+lane;
        if(i<in.values)out.rounded[i]=round_100k(in.x[i]);
        return;
    }
    State s=in.state[block];
    if(lane>=5+s.columns)return;
    I acc=0;
    for(unsigned i=s.first;i<s.first+s.count;i++){
        const Row& r=in.row[i];
        if(lane<3 && r.category==lane){
            acc=plus(acc,plus(r.workers,r.dependents));out.sum[i].category=acc;
        }else if(lane==3){
            I v=I(0-U(r.balance));
            acc=plus(acc,v>0?v:0);out.sum[i].negative=acc;
        }else if(lane==4){
            acc=plus(acc,r.balance>0?r.balance:0);out.sum[i].positive=acc;
        }else if(lane==r.type+5){
            acc=plus(acc,plus(r.workers,r.dependents));out.sum[i].type=acc;
        }
    }
}
inline void cpu(const Input& in,Output& out){
    for(unsigned j=0;j<in.states;j++){
        I categories[3]{},by_type[types]{},neg=0,pos=0;
        const auto& s=in.state[j];
        for(unsigned i=s.first;i<s.first+s.count;i++){
            const auto& r=in.row[i];
            auto total=plus(r.workers,r.dependents);
            auto& cat=categories[r.category];auto& type=by_type[r.type];
            cat=plus(cat,total);type=plus(type,total);
            if(r.balance>0)pos=plus(pos,r.balance);
            if(r.balance<0 && r.balance!=INT64_MIN)neg=I(U(neg)-U(r.balance));
            out.sum[i]={cat,neg,pos,type};
        }
    }
    for(unsigned i=0;i<in.values;i++)out.rounded[i]=round_100k(in.x[i]);
}
inline bool matches(const Row& a,unsigned id,unsigned type,unsigned category,I size,I balance){
    return a.id==id && a.type==type && a.category==category &&
           plus(a.workers,a.dependents)==size && a.balance==balance;
}
// 0xe80780 resolves the same two objects for every other type. The
// non-positive case uses factor one. Same-type eligibility has its own bit.
inline I threshold(I numerator,I denominator,I coefficient){
    I ratio=(numerator>0 && denominator>0)?
        market_delta_fast::fixed_div_100k(numerator,denominator):100000;
    return market_delta_fast::fixed_mul_100k(ratio,coefficient);
}
inline bool allowed(bool same,bool bit6,I cutoff,I score){return same?bit6:cutoff<=score;}
static_assert(sizeof(Input)+sizeof(Output)<32*1024*1024);
} // namespace v3::census
#undef CENSUS_HD
