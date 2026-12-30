#pragma once
#include "need_columns.hpp"

#ifdef __CUDACC__
#define PH_HD __host__ __device__
#else
#define PH_HD
#endif

namespace v3::phase {
using dual::I;
using dual::U;
constexpr unsigned states=2048, markets=1024, countries=1024, cols=32, scalars=21;
constexpr unsigned rows=65536, items=524288, members=8192, ring=4096, channels=16;
constexpr unsigned phases=600, actions=16, limit=64, none=~0u;
static_assert(ring%channels==0 && !(ring&(ring-1)) && scalars==dual::scalar_count);
enum Mode:unsigned {Check=44,Host=45,Gpu=46};
enum Kind:unsigned {Demand,Market,Refresh,Census,Country,Action,Kinds};
struct Job {unsigned kind,index;};
struct alignas(16) Message {unsigned ticket; Job job; unsigned pad;};
struct Span {unsigned first,count;};
struct Region {needs::Rules rules; unsigned row,count,item,width;};
struct Member {unsigned slot,pad; I weight;};
struct Values {I x[cols];};
struct Figures {I x[scalars];};
struct Sizes {I a,b;unsigned row,pad;};
struct Periods {unsigned char normal[limit],other[limit];};
struct Masks {U normal,other;};
// The first page is the original ABI storage. Extra pages are populated
// by the service thread between kernel slices. The phase owner snapshots
// published capacity before admitting producers. No game pointers here.
constexpr unsigned page_count=(1u<<24)/rows;
template<class T,unsigned N> struct Paged {
    struct Pair {T* host;T* device;};
    T base[N];
    Pair extra[page_count-1];
    PH_HD T& operator[](unsigned i){
        if(i<N)return base[i];
#ifdef __CUDA_ARCH__
        return extra[i/N-1].device[i%N];
#else
        return extra[i/N-1].host[i%N];
#endif
    }
    PH_HD const T& operator[](unsigned i)const{return const_cast<Paged*>(this)->operator[](i);}
    void copy(unsigned first,const T* src,unsigned n){
        while(n){
            const unsigned room=N-first%N;
            const unsigned take=room<n?room:n;
            std::memcpy(&(*this)[first],src,size_t(take)*sizeof(T));
            first+=take;src+=take;n-=take;
        }
    }
};
struct In {
    Message work[ring];
    Region state[states];
    Paged<needs::Row,rows> row;
    Paged<needs::Item,items> item;
    Span market[markets],country[countries],changed[states];
    Member member[members];
    unsigned province[members];
    Figures stats[states];
    Paged<Sizes,rows> delta;
    Periods period[actions];
};
struct Receipt {unsigned ack,serial;};
struct Out {
    unsigned cursor[channels];
    Receipt done[ring];
    Values state[states],market[markets],blend[members];
    Paged<I,rows> total;
    Figures prefix[members];
    Masks table[actions][phases];
};
// Device-only, written before the producing job's system-scope release.
// Consumers are admitted by the host only after that release is acquired.
struct Bank {Values state[states];Figures stats[states];};
static_assert(sizeof(In)+sizeof(Out)+sizeof(Bank)<32*1024*1024);
PH_HD inline void follow(const In& in,Bank& bank,Out& out,Job cmd,unsigned t,unsigned step){
    const unsigned index=cmd.index;
    if(cmd.kind==Market){
        const auto m=in.market[index];
        for(unsigned k=t;k<cols;k+=step){
            U sum=0;
            for(unsigned j=0;j<m.count;++j)sum+=U(bank.state[in.member[m.first+j].slot].x[k]);
            out.market[index].x[k]=I(sum);
            for(unsigned j=0;j<m.count;++j){
                const auto member=in.member[m.first+j];
                out.blend[m.first+j].x[k]=resident::weighted(bank.state[member.slot].x[k],I(sum),member.weight);
            }
        }
    }else if(cmd.kind==Refresh){
        const auto group=in.changed[index];
        for(unsigned i=t;i<group.count;i+=step){
            const auto& d=in.delta[group.first+i];
            out.total[d.row]=dual::plus(d.a,d.b);
        }
    }else if(cmd.kind==Census){
        for(unsigned k=t;k<scalars;k+=step)bank.stats[index].x[k]=in.stats[index].x[k];
    }else if(cmd.kind==Country){
        const auto group=in.country[index];
        for(unsigned k=t;k<scalars;k+=step){
            U sum=0;
            for(unsigned i=0;i<group.count;++i){
                const auto member=group.first+i;
                sum+=U(bank.stats[in.province[member]].x[k]);
                out.prefix[member].x[k]=I(sum);
            }
        }
    }else if(cmd.kind==Action){
        const auto& p=in.period[index];
        for(unsigned n=t;n<phases;n+=step){
            Masks result{};
            for(unsigned j=0;j<limit && p.normal[j];++j){
                if((n+j)%p.normal[j]==0)result.normal|=U(1)<<j;
                if((n+j)%p.other[j]==0)result.other|=U(1)<<j;
            }
            out.table[index][n]=result;
        }
    }
}
inline void cpu(const In& in,Bank& bank,Out& out,Job job){
    if(job.kind!=Demand){follow(in,bank,out,job,0,1);return;}
    const auto& s=in.state[job.index];
    Values result{};
    for(unsigned i=0;i<s.count;++i){
        const auto& row=in.row[s.row+i];
        const I value=needs::coefficient(s.rules,row);
        out.total[s.row+i]=dual::plus(row.a,row.b);
        for(unsigned j=0;j<row.count();++j){
            const auto& term=in.item[s.item+row.first+j];
            auto& sum=result.x[term.key];
            sum=dual::plus(sum,market_delta_fast::fixed_mul_100k(value,term.weight));
        }
    }
    bank.state[job.index]=out.state[job.index]=result;
}
} // namespace v3::phase
#undef PH_HD
