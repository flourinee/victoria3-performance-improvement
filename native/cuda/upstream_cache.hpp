#pragma once
#include "upstream.hpp"
#include <atomic>
#include <cstring>

namespace v3::upstream {
// Exact mirror of the most recently consumed state vectors. Tags include the
// session, complete state handle and width. Row indices preserve multiplicity.
struct StatePages {
    struct Page { U epoch; unsigned id,width; I values[stride]; };
    Page page[pages]{};
    U hits{};
    size_t pack(const Packet& p,Packet& wire,U epoch,const unsigned* ids){
        unsigned n=p.s.rows,c=p.s.cols;
        if(!ids || !epoch || p.s.kind!=Market || !valid(p) || c>stride ||
           n>pages || n*(1+c)>max_words)return 0;
        U touched[pages/64]{};
        for(unsigned i=0;i<n;i++){
            auto slot=ids[i]&(pages-1);
            U bit=U(1)<<(slot%64);
            if(touched[slot/64]&bit)return 0; // dense fallback before mutating any tag
            touched[slot/64]|=bit;
        }
        unsigned changes=0;
        for(unsigned i=0;i<n;i++){
            auto slot=ids[i]&(pages-1);
            auto& a=page[slot];
            auto* src=p.x+i*c;
            wire.x[i]=slot;
            if(a.epoch==epoch && a.id==ids[i] && a.width==c && !std::memcmp(a.values,src,c*8)){
                ++hits;continue;
            }
            a.epoch=epoch;a.id=ids[i];a.width=c;
            std::memcpy(a.values,src,c*8);
            std::memcpy(wire.x+n+changes*c,src,c*8);
            wire.x[i]|=I(++changes)<<32;
        }
        wire.s={Market,n,c,changes+1};
        return offsetof(Packet,x)+8*(n+changes*c);
    }
};

// One mirror per worker. A second distinct key in a bucket uses a private
// overflow slot for this batch. Stale generation numbers cannot alias.
constexpr unsigned resident_size=2048;
struct Factors {
    struct Value { I type,state; U epoch,stamp; };
    Value values[resident_size]{};
    U token{},hit{};
    static unsigned bucket(I b,I h){
        return unsigned((U(b)*0x9e3779b97f4a7c15ULL+U(h)*0xbf58476d1ce4e5b9ULL)>>53);
    }
    size_t pack(const Packet& p,Packet& wire,U generation){
        if(!generation || p.s.kind!=Modifier || !valid(p))return 0;
        const unsigned n=p.s.rows;
        ++token;
        unsigned changes=0;
        for(unsigned i=0;i<n;i++){
            auto* src=p.x+3*i;
            I b=src[1],h=src[2];
            unsigned slot=bucket(b,h);
            auto& a=values[slot];
            if(a.epoch==generation && a.type==b && a.state==h){
                ++hit;
                a.stamp=token;
            }else{
                if(a.stamp==token)slot=resident_size+i;
                else a={b,h,generation,token};
                auto* dst=wire.x+2*n+3*changes++;
                dst[0]=slot;dst[1]=b;dst[2]=h;
            }
            wire.x[2*i]=src[0];wire.x[2*i+1]=slot;
        }
        wire.s={Modifier,n,0,changes};
        return offsetof(Packet,x)+8*(2*n+3*changes);
    }
};

// A cache hit is usable only when ALL numeric inputs and the generation
// match. A miss never delays the simulation to await a scalar GPU result.
struct Replies {
    struct alignas(64) Row {
        std::atomic_flag busy=ATOMIC_FLAG_INIT;
        I words[10]{},answer[6]{};
        U epoch{};
    };
    Row rows[8192]{};
    static unsigned bucket(const I* x,unsigned n){
        U h=U(x[0])*0xbf58476d1ce4e5b9ULL;
        for(unsigned i=1;i<n;i++)h=(h^U(x[i]))*0x94d049bb133111ebULL;
        return unsigned(h>>51);
    }
    bool read(const I* x,I* output,unsigned n,unsigned out,U epoch){
        auto& r=rows[bucket(x,n)];
        if(r.busy.test_and_set(std::memory_order_acquire))return false;
        bool same=epoch && r.epoch==epoch && !std::memcmp(r.words,x,n*sizeof(I));
        if(same)std::memcpy(output,r.answer,out*sizeof(I));
        r.busy.clear(std::memory_order_release);
        return same;
    }
    void remember(const I* x,const I* answer,unsigned n,unsigned o,U generation){
        auto& r=rows[bucket(x,n)];
        if(r.busy.test_and_set(std::memory_order_acquire))return;
        std::memcpy(r.words,x,n*sizeof(I));
        std::memcpy(r.answer,answer,o*sizeof(I));
        r.epoch=generation;
        r.busy.clear(std::memory_order_release);
    }
    void publish(const Packet& p,const Output& result,U generation){
        const unsigned n=p.s.kind==Growth?10:3,o=p.s.kind==Growth?6:1;
        for(unsigned i=0;i<p.s.rows;i++){
            const I* x=p.x+i*n;
            remember(x,result.y+i*o,n,o,generation);
        }
    }
};
}
