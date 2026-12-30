#pragma once
#include "resident_columns.hpp"

#ifdef __CUDACC__
#define NEED_HD __host__ __device__
#else
#define NEED_HD
#endif

namespace v3::needs {
using dual::U;
using dual::I;
constexpr unsigned lanes=32, max_rows=512, max_items=8192, width=128;
enum Mode : unsigned { Check=39, Host=40, Device=41, StreamCheck=42, StreamGPU=43 };
struct Rules { I scale,div,building; };
struct Row {
    I a,b,base,modifier;
    unsigned first,count_flags;
    NEED_HD unsigned count()const{return count_flags&0x7fffffffu;}
    NEED_HD bool adjusted()const{return count_flags>>31;}
};
struct Item { I weight; unsigned key; unsigned reserved; };
struct Answer { I x[width]; };
struct Input {
    Rules rules;
    unsigned cols,rows,items,terms;
    Row row[max_rows];
    Item item[max_items];
    void reset(Rules r,unsigned n){rules=r;cols=n;rows=items=terms=0;}
    bool add(I weight,unsigned key){
        if(items==max_items || key>=cols)return false;
        item[items++]={weight,key,0};
        return true;
    }
    bool append(I a,I b,I base,I modifier,bool adjusted,unsigned first,unsigned count){
        if(rows==max_rows || first>items || count>items-first)return false;
        row[rows++]={a,b,base,modifier,first,count|(adjusted?0x80000000u:0u)};
        terms+=count;
        return true;
    }
    bool valid()const{
        if(!cols || cols>width || !rows || rows>max_rows || items>max_items || !terms)return false;
        unsigned n=0;
        for(unsigned i=0;i<rows;++i){
            const Row& r=row[i];
            if(r.first>items || r.count()>items-r.first)return false;
            n+=r.count();
        }
        for(unsigned i=0;i<items;++i)if(item[i].key>=cols)return false;
        return n==terms;
    }
};
// A channel is owned by one CPU producer and one GPU block. The two
// naturally aligned sequence words have one writer each. No cross-PCIe
// read-modify-write, and no game pointer in either buffer.
constexpr unsigned channels=16;
constexpr unsigned slice_ns=8000000;
struct alignas(64) Request { unsigned ticket; Input payload; };
struct alignas(64) Reply { unsigned ack,serial; Answer answer; };
struct Requests { Request slot[channels]; };
struct Replies { Reply slot[channels]; };
static_assert(offsetof(Request,ticket)==0 && offsetof(Reply,ack)==0);
static_assert(alignof(Request)>=4 && alignof(Reply)>=4 && offsetof(Input,row)==40);
// Preserve each truncation, including the building branch. A sum of
// coefficients multiplied by a shared weight would change the low digits.
NEED_HD inline I coefficient(const Rules& rules,const Row& r){
    using market_delta_fast::fixed_mul_100k;
    const I base=r.adjusted()?fixed_mul_100k(r.base,rules.building):r.base;
    const I q=resident::consumption(r.a,r.b,rules.scale,rules.div);
    return fixed_mul_100k(q,dual::plus(base,r.modifier));
}
inline void cpu(const Input& in,Answer& result){
    for(unsigned k=0;k<in.cols;++k)result.x[k]=0;
    for(unsigned i=0;i<in.rows;++i){
        const auto& r=in.row[i];
        const auto value=coefficient(in.rules,r);
        for(unsigned j=0;j<r.count();++j){
            const auto& item=in.item[r.first+j];
            result.x[item.key]=dual::plus(result.x[item.key],
                market_delta_fast::fixed_mul_100k(value,item.weight));
        }
    }
}
// The wire has no object addresses. Descriptors point to private rows and
// per-state dictionaries of (need ID, weight) pairs. Only final columns
// have output addresses. One state owns one block and one output interval.
struct Job { Rules rules; unsigned row,items,rows,cols,out,pad; };
struct Wire {
    Job jobs[lanes];
    U words[lanes*(5*max_rows+2*max_items)];
};
struct Results { I value[lanes*width]; };
static_assert(sizeof(Row)==40 && sizeof(Item)==16 && sizeof(Job)==48);
struct Batch {
    unsigned states{},used{},returned{},rows{},terms{};
    bool append(Wire& w,const Input& x){
        if(states==lanes || !x.valid())return false;
        const unsigned items=used+5*x.rows;
        w.jobs[states++]={x.rules,used,items,x.rows,x.cols,returned,0};
        std::memcpy(w.words+used,x.row,x.rows*sizeof(Row));
        std::memcpy(w.words+items,x.item,x.items*sizeof(Item));
        used=items+2*x.items;
        returned+=x.cols;rows+=x.rows;terms+=x.terms;
        return true;
    }
    size_t upload()const{return offsetof(Wire,words)+sizeof(U)*used;}
    size_t download()const{return sizeof(I)*returned;}
};
} // namespace v3::needs
#undef NEED_HD
