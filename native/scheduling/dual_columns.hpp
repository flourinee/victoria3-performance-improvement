#pragma once
#include "../economy/market_delta_fast.hpp"
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <limits>

#ifdef __CUDACC__
#define DUAL_HD __host__ __device__
#else
#define DUAL_HD
#endif

namespace v3::dual {
using I=std::int64_t;
using U=std::uint64_t;
constexpr unsigned states=2048, needs=128, statistics=512;
constexpr unsigned cells=states*(needs+statistics), none=0xffffffffu;
constexpr unsigned max_columns=1024,max_terms=32768,max_jobs=24;
enum Task:unsigned { StateNeeds, MarketNeeds, StateStats, CountryStats, Tasks };
enum Mode:unsigned { Trace=18, Cpu=19, Check=20, Prefer=21, Auto=22, Immediate=23, Short=24 };
constexpr bool producer(Task t){return t==StateNeeds || t==StateStats;}
constexpr unsigned width(Task t){return t<StateStats?needs:statistics;}
constexpr unsigned page_start(Task t,unsigned id){
    return (t<StateStats?0:states*needs)+(id%states)*width(t);
}
constexpr unsigned scalar_offsets[]={8,16,24,32,40,48,112,120,160,176,128,168,56,64,72,96,104,80,88,152,136};
constexpr unsigned vectors[]={208,232,256,184,280};
constexpr unsigned scalar_count=sizeof(scalar_offsets)/sizeof(unsigned);
constexpr unsigned vector_count=sizeof(vectors)/sizeof(unsigned);
constexpr unsigned lane(unsigned vector,unsigned index){
    return vector<vector_count && index<96?scalar_count+96*vector+index:none;
}
constexpr unsigned scalar(unsigned off){
    for(unsigned i=0;i<scalar_count;i++)if(scalar_offsets[i]==off)return i;
    return none;
}
DUAL_HD inline I plus(I x,I y){return I(U(x)+U(y));}

// An immutable numeric request. No object addresses, CUDA types or queue
// ownership on the wire. Each market member is a distinct ordered row.
struct Header {
    Task kind;
    unsigned n,rows,write_page;
    I coefficient;
};
struct Answer {I x[max_columns];};
struct Request {
    Header h;
    I base[max_columns],value[max_terms];
    unsigned key[max_terms];
    unsigned reused;
    void reset(Task t,unsigned n,unsigned rows=1){
        h={t,n,rows,none,0};reused=0;
    }
    bool shape()const{
        return h.kind<Tasks && h.n && h.n<=max_columns && h.rows &&
            h.rows<=max_terms/h.n && (h.kind==MarketNeeds || h.rows==1) &&
            (h.kind>=StateStats || h.n<=needs);
    }
    bool valid()const{
        if(!shape())return false;
        if(producer(h.kind)){
            const unsigned end=h.kind==StateNeeds?states*needs:cells;
            if(h.write_page!=none && (h.write_page%width(h.kind) ||
               h.write_page<page_start(h.kind,0) || h.write_page>end-width(h.kind)))return false;
        }else if(h.write_page!=none)return false;
        unsigned count=0;
        for(unsigned i=0;i<h.n*h.rows;i++){
            auto k=key[i];
            if(producer(h.kind)){
                if(k>=width(h.kind))return false;
                if(h.kind==StateStats)for(unsigned j=0;j<i;j++)if(key[j]==k)return false;
            }else if(k!=none){
                if(k<page_start(h.kind,0) || k>=(h.kind==MarketNeeds?states*needs:cells))return false;
                ++count;
            }
        }
        return count==reused;
    }
    void source(unsigned i,I v,unsigned ref=none){
        value[i]=v;key[i]=ref;reused+=ref!=none;
    }
};
// Each repeated destination sees all its earlier contributions. Never add
// the weights first: every multiplication truncates independently.
inline void cpu(const Request& r,Answer& out){
    for(unsigned i=0;i<r.h.n;i++){
        I v=r.base[i];
        if(r.h.kind==StateNeeds){
            for(unsigned j=i;j>0;j--)if(r.key[j-1]==r.key[i]){v=out.x[j-1];break;}
            v=plus(v,market_delta_fast::fixed_mul_100k(r.h.coefficient,r.value[i]));
        }else for(unsigned j=0;j<r.h.rows;j++)v=plus(v,r.value[j*r.h.n+i]);
        out.x[i]=v;
    }
}

// Packed column layout: base, two 32-bit indices per word, then only the
// values not already resident. References do not trigger another upload.
struct Dispatch {Header h;unsigned input,output;};
constexpr unsigned max_input=max_terms+(max_terms+1)/2+max_columns;
constexpr unsigned wave_words=2*max_input;
struct Wave {
    unsigned count,used,returned;
    Dispatch part[max_jobs];
    I x[wave_words];
    void reset(){count=used=returned=0;}
    bool append(const Request& r){
        if(count>=max_jobs || !r.valid())return false;
        const unsigned n=r.h.n,terms=n*r.h.rows,refs=(terms+1)/2;
        const unsigned words=n+refs+terms-r.reused;
        if(words>wave_words-used)return false;
        part[count++]={r.h,used,returned};
        I* a=x+used;
        std::memcpy(a,r.base,n*sizeof(I));
        I* idx=a+n;I* values=idx+refs; unsigned dense=0;
        for(unsigned j=0;j<terms;j++){
            auto k=r.key[j];
            if(producer(r.h.kind))values[dense++]=r.value[j];
            else if(k==none){k=cells+dense;values[dense++]=r.value[j];}
            if(j&1)idx[j/2]=I(U(idx[j/2])|(U(k)<<32));else idx[j/2]=I(k);
        }
        used+=words;returned+=n;
        return true;
    }
};
struct Output {I x[max_jobs*max_columns];};
DUAL_HD inline unsigned unpack(const I* idx,unsigned i){
    return unsigned(U(idx[i/2])>>((i&1)*32));
}
DUAL_HD inline void execute(const Wave& wave,unsigned block,unsigned col,I* pages,Output& result){
    const auto d=wave.part[block];const auto h=d.h;
    if(col>=h.n)return;
    const auto* a=wave.x+d.input;
    const auto* idx=a+h.n;
    const auto* values=idx+(h.n*h.rows+1)/2;
    I v=a[col];
    if(h.kind==StateNeeds || h.kind==StateStats){
        const auto k=unpack(idx,col);
        bool final=true;
        if(h.kind==StateNeeds){
            for(unsigned j=0;j<h.n;j++)if(unpack(idx,j)==k){
                if(j>col){final=false;break;}
                v=plus(v,market_delta_fast::fixed_mul_100k(h.coefficient,values[j]));
            }
        }else v=plus(v,values[col]);
        if(final && h.write_page!=none)pages[h.write_page+k]=v;
    }else{
        for(unsigned j=0;j<h.rows;j++){
            auto k=unpack(idx,j*h.n+col);
            v=plus(v,k<cells?pages[k]:values[k-cells]);
        }
    }
    result.x[d.output+col]=v;
}
} // namespace v3::dual
#undef DUAL_HD
