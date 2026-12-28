#pragma once
#include "live_basis.hpp"

namespace v3::cuda_market::live::pipe {
constexpr unsigned lanes=3, batch_limit=256, row_limit=batch_limit*max_rows;
constexpr unsigned slots=8192; // per stream, never shared with another writer

struct Base {
    I original,state,weight,minimum,maximum,price;
};
struct Ref { I order; unsigned slot,reserved; };
struct Patch { Base data; unsigned slot,reserved; };
struct Packet { unsigned count,rows,updates,reserved; };
static_assert(sizeof(Base)==48 && sizeof(Ref)==16 && sizeof(Patch)==56 && sizeof(Packet)==16);
constexpr size_t input_limit=sizeof(Packet)+batch_limit*sizeof(PacketHeader)+
                             row_limit*(sizeof(Ref)+sizeof(Patch));
constexpr size_t result_limit=batch_limit*sizeof(Totals)+row_limit*sizeof(Pair);

#ifndef __CUDACC__
// Replacements are confined to the first use of a bucket within a submission.
// If two different rows collide in that submission, use a disjoint scratch ID.
struct Directory {
    struct Entry { Base data; U serial; };
    Entry entries[slots]{};
    U serial{},epoch{};
    static unsigned bucket(const Base& b) noexcept {
        U h=U(b.original)*0x9e3779b97f4a7c15ULL + U(b.state)*0x94d049bb133111ebULL;
        h^=U(b.price)+(U(b.weight)<<7)+(U(b.minimum)<<17)+(U(b.maximum)<<32);
        return unsigned((h^(h>>31))*0xbf58476d1ce4e5b9ULL>>51);
    }
    bool pack(const Key* keys,unsigned n,U generation,void* dst) noexcept {
        if(!keys || !dst || !n || n>batch_limit)return false;
        unsigned rows=0;
        for(unsigned i=0;i<n;++i) {
            if(!keys[i].count || keys[i].count>max_rows)return false;
            rows+=unsigned(keys[i].count);
        }
        if(generation!=epoch || serial==~U(0)) {
            for(auto& entry:entries)entry.serial=0;
            epoch=generation;
            serial=0;
        }
        ++serial;
        auto* p=static_cast<Packet*>(dst);
        *p={n,rows,0,0};
        auto* h=reinterpret_cast<PacketHeader*>(p+1);
        auto* refs=reinterpret_cast<Ref*>(h+n);
        auto* changes=reinterpret_cast<Patch*>(refs+rows);
        unsigned k=0;
        for(unsigned i=0;i<n;++i){
            const Key& key=keys[i];
            h[i]={key.divisor,k,unsigned(key.count)};
            for(unsigned j=0;j<key.count;++j,++k){
                const auto& r=key.rows[j];
                const Base b{r.original,r.state,r.weight,r.minimum,r.maximum,r.price};
                unsigned id=bucket(b);
                auto& e=entries[id];
                if(!e.serial || std::memcmp(&e.data,&b,sizeof(b))) {
                    if(e.serial==serial) id=slots+k;
                    else e.data=b;
                    changes[p->updates++]={b,id,0};
                }
                e.serial=serial;
                refs[k]={r.order,id,0};
            }
        }
        return true;
    }
};
constexpr size_t bytes_in(const Packet& p) noexcept {
    return sizeof(Packet)+p.count*sizeof(PacketHeader)+p.rows*sizeof(Ref)+p.updates*sizeof(Patch);
}
constexpr size_t bytes_out(const Packet& p) noexcept {
    return p.count*sizeof(Totals)+p.rows*sizeof(Pair);
}

// Online estimates by request count and row count. Periodic samples on both
// paths keep estimates current; the backend never affects the numeric key.
struct Scheduler {
    struct Sample {
        U cpu{}, gpu{}, visits{};
        void observe(bool device,U ticks) noexcept {
            U& estimate=device?gpu:cpu;
            if(!ticks)ticks=1;
            estimate=estimate ? estimate-(estimate>>3)+(ticks>>3) : ticks;
        }
        bool choose(unsigned queued,U budget) noexcept {
            ++visits;
            if(!cpu)return false;
            if(!gpu || visits%64==0)return true;
            if(visits%64==1 || queued>=lanes)return false;
            return gpu<cpu && gpu<=budget && queued<2;
        }
    };
    Sample bins[5][3]{};
    Sample& classify(unsigned n,unsigned rows) noexcept {
        unsigned size=n<=16?0:n<=32?1:n<=64?2:n<=128?3:4;
        return bins[size][rows<=3*n?0:rows<=6*n?1:2];
    }
};
#endif
} // namespace v3::cuda_market::live::pipe
