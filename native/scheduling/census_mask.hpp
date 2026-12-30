#pragma once
#include "census.hpp"
#include <atomic>
#include <bit>
#include <new>

namespace v3::census::sparse {
// A previous eligibility result is a packing hint only. Generation
// changes clear the hints. Full handles prevent collisions becoming hits.
inline U bits(unsigned n){return n>=64?~U(0):(U(1)<<n)-1;}
inline bool nonzero(I raw){return U(raw)+49999>=99999;}
inline unsigned count(U m){return unsigned(std::popcount(m));}
inline unsigned take(U& m){
    unsigned i=unsigned(std::countr_zero(m));m&=m-1;return i;
}
// The low 24 bits address a lazily populated engine page. The complete
// handle guards reuse. A failed allocation merely loses a prediction.
struct Hints {
    static constexpr unsigned span=1024;
    struct Page {
        std::atomic<U> entries[span];
        Page(){for(auto& e:entries)e.store(~U(0),std::memory_order_relaxed);}
    };
    std::atomic<Page*> pages[(1u<<24)/span]{};
    ~Hints(){clear();}
    // Called only by the writer after all lease readers have retired.
    void clear(){
        for(auto& p:pages)delete p.exchange(nullptr);
    }
    void remember(unsigned id,U mask){
        auto key=id&0xffffff;
        auto& slot=pages[key/span];
        auto p=slot.load(std::memory_order_acquire);
        if(!p){
            auto fresh=new(std::nothrow) Page;
            if(!fresh)return;
            if(slot.compare_exchange_strong(p,fresh))p=fresh;
            else delete fresh;
        }
        p->entries[key%span].store((U(id)<<32)|unsigned(mask),std::memory_order_relaxed);
    }
    U candidates(unsigned id,unsigned n,bool excluded)const{
        if(excluded)return 0;
        auto key=id&0xffffff;
        auto p=pages[key/span].load(std::memory_order_acquire);
        if(!p)return bits(n);
        auto v=p->entries[key%span].load(std::memory_order_relaxed);
        return bits(n)&(unsigned(v>>32)==id?(U(unsigned(v))|0xffffffff00000000ULL):~U(0));
    }
};

// A generation-tagged countdown prevents late shards claiming a new round.
// The last completed chunk makes the entire disjoint write set visible.
struct Work {
    static constexpr unsigned chunk=8;
    std::atomic<U> available{};
    std::atomic<unsigned> left{},values{},builders{};
    void open(unsigned id,unsigned states){
        unsigned n=(states+chunk-1)/chunk;
        left=n;values=0;builders=0;
        available.store((U(id)<<32)|n,std::memory_order_release);
    }
    bool claim(unsigned id,unsigned& first){
        auto a=available.load(std::memory_order_acquire);
        while(unsigned(a>>32)==id && unsigned(a)){
            if(available.compare_exchange_weak(a,a-1)){
                first=(unsigned(a)-1)*chunk;return true;
            }
        }
        return false;
    }
    bool finish(){return left.fetch_sub(1)==1;}
    bool reserve(unsigned n,unsigned& start){
        start=values.load();
        while(n<=max_values-start){
            if(values.compare_exchange_weak(start,start+n))return true;
        }
        return false;
    }
};

// Fixed directory, then only the used rows and selected values. No object
// identities or masks cross the bus. Return exact 64-bit prefix components.
struct Range {unsigned first,count,columns;};
struct Packet {
    unsigned states,rows,values;
    Range ranges[max_states];
    I x[3*max_rows+max_values];
    size_t directory_bytes()const{return offsetof(Packet,ranges)+states*sizeof(Range);}
    size_t bytes()const{return directory_bytes()+(3*rows+values)*sizeof(I);}
    unsigned blocks()const{return states+(values+threads-1)/threads;}
    bool valid()const{
        if(!states || states>max_states || !rows || rows>max_rows || values>max_values)return false;
        unsigned end=0;
        for(unsigned i=0;i<states;i++){
            auto s=ranges[i];
            if(s.first<end || s.first>rows || s.count>rows-s.first || s.columns>types)return false;
            end=s.first+s.count;
        }
        return true;
    }
};
struct Reply {
    I x[4*max_rows+max_values];
    static size_t bytes(const Packet& p){return (4*p.rows+p.values)*sizeof(I);}
    Prefix prefix(unsigned i)const{return {x[4*i],x[4*i+1],x[4*i+2],x[4*i+3]};}
};
static_assert(sizeof(Packet)+sizeof(Reply)<32*1024*1024);
inline void encode(Packet& p,unsigned i,const Row& r){
    p.x[3*i]=plus(r.workers,r.dependents);p.x[3*i+1]=r.balance;
    p.x[3*i+2]=I((r.type<<8)|r.category);
}
inline bool use_delta(const Packet& p,const Reply& out,unsigned pos,I raw,I& delta){
    if(pos>=p.values || raw!=p.x[3*p.rows+pos])return false;
    delta=out.x[4*p.rows+pos];return true;
}
#ifdef __CUDACC__
__host__ __device__
#endif
inline void column(const Packet& p,Reply& out,unsigned block,unsigned lane){
    if(block>=p.states){
        unsigned i=(block-p.states)*threads+lane;
        if(i<p.values)out.x[4*p.rows+i]=round_100k(p.x[3*p.rows+i]);
        return;
    }
    auto s=p.ranges[block];
    if(lane>=s.columns+5)return;
    I acc=0;
    for(unsigned i=s.first;i<s.first+s.count;i++){
        auto key=unsigned(p.x[3*i+2]);auto v=p.x[3*i+1];
        if(lane<3 && lane==(key&255)){
            acc=plus(acc,p.x[3*i]);out.x[4*i]=acc;
        }else if(lane==3){
            I a=I(0-U(v));acc=plus(acc,a>0?a:0);out.x[4*i+1]=acc;
        }else if(lane==4){
            acc=plus(acc,v>0?v:0);out.x[4*i+2]=acc;
        }else if(lane==(key>>8)+5){
            acc=plus(acc,p.x[3*i]);out.x[4*i+3]=acc;
        }
    }
}
// CPU workers compute their own state in one traversal, without a CUDA
// queue or a second job. Also used as the independent shadow reference.
inline void state(const Packet& p,Reply& out,unsigned j){
    I cat[3]{},by_type[types]{},neg=0,pos=0;
    auto s=p.ranges[j];
    for(unsigned i=s.first;i<s.first+s.count;i++){
        auto key=unsigned(p.x[3*i+2]);I v=p.x[3*i+1],size=p.x[3*i];
        auto& a=cat[key&255];auto& b=by_type[key>>8];
        a=plus(a,size);b=plus(b,size);
        if(v>0)pos=plus(pos,v);
        if(v<0 && v!=INT64_MIN)neg=I(U(neg)-U(v));
        out.x[4*i]=a;out.x[4*i+1]=neg;out.x[4*i+2]=pos;out.x[4*i+3]=b;
    }
}
inline void round_range(const Packet& p,Reply& out,unsigned start,unsigned length){
    for(unsigned j=start;j<start+length;j++)out.x[4*p.rows+j]=round_100k(p.x[3*p.rows+j]);
}
} // namespace v3::census::sparse
