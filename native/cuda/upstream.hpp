#pragma once
#include "../economy/market_delta_fast.hpp"
#include <cstdint>
#include <cstddef>

namespace v3::upstream {
#ifdef __CUDACC__
#define UP_HD __host__ __device__
#else
#define UP_HD
#endif

using I=std::int64_t;
using U=std::uint64_t;
using market_delta_fast::fixed_mul_100k;
using market_delta_fast::fixed_div_100k;
constexpr I F=100000;
constexpr unsigned max_words=32768, max_out=1024, scalar_batch=128;
constexpr unsigned max_targets=256, max_candidates=256;
constexpr unsigned pages=2048, stride=128;
enum Kind:unsigned { Market, Navy, Stats, World, Growth, Modifier, Count };
enum Mode:unsigned { Off, Verify, Cpu, Gpu, Adaptive, FusedVerify, Fused, Gated,
                     WideVerify, HotProfile, StanceIndex, ScoreCpu, ScoreGpu, ModProfile, ModEmpty,
                     ReadyBatch, ReplyCpu, NoWait };
UP_HD inline I plus(I a,I b){return I(U(a)+U(b));}
UP_HD inline I minus(I a,I b){return I(U(a)-U(b));}
UP_HD inline I scale(I a){return I(U(a)*U(F));}

// The consumer has no independent work between the hook and its first read.
// Keep the sum private until every member is known to be valid.
inline bool fold_state(I* sum,unsigned columns,const unsigned char* row,unsigned width){
    if(!sum || !columns || columns>128 || width>128 || (width && !row))return false;
    const unsigned n=width<columns?width:columns;
    for(unsigned j=0;j<n;j++)sum[j]=plus(sum[j],market_delta_fast::load_pod<I>(row+8*j));
    return true;
}

struct GrowthInput {I p0,p1,a0,a1,b0,b1,t,c,u,v;};
struct Change {I x0,x1,y0,y1,da,db;};
static_assert(sizeof(GrowthInput)==80 && sizeof(Change)==48);
UP_HD inline Change grow(GrowthInput g){
    const I n=scale(plus(g.p0,g.p1));
    const I x=fixed_mul_100k(n,g.a0), y=fixed_mul_100k(n,g.b0);
    Change z{};
    z.da=minus(x,fixed_mul_100k(n,g.a1))/F;
    z.db=minus(y,fixed_mul_100k(n,g.b1))/F;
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
    I d=plus(minus(scale(g.p0),z.y0),z.x0);
    if(d<0)z.y0=plus(z.y0,d);
    d=plus(minus(scale(g.p1),z.y1),z.x1);
    if(d<0)z.y1=plus(z.y1,d);
    return z;
}

// The packet is a bounded prefix of signed 64-bit values. Never transfer game addresses.
// Market, stats, world: row-major operands. Growth: ten words per row.
// Modifier: size factor, type term, published state term.
// Navy: threshold, (id,base) pairs, (key index,divisor,incumbent) triples,
// followed by a matrix of penalties indexed by distinct key and candidate.
struct Shape {
    Kind kind;
    unsigned rows,cols,keys;
    UP_HD unsigned words()const{
        if(!rows || rows>max_words || cols>max_out || keys>max_targets)return 0;
        if(kind==Growth || kind==Modifier)
            return rows<=scalar_batch && !cols && !keys ? rows*(kind==Growth?10:3):0;
        if(!cols)return 0;
        if(kind==Navy){
            if(rows>max_targets || cols>max_candidates || keys>rows)return 0;
            unsigned n=1+2*cols+3*rows+keys*cols;
            return n<=max_words?n:0;
        }
        return kind<Count && !keys && rows<=max_words/cols ? rows*cols:0;
    }
    UP_HD unsigned outputs()const{
        return kind==Growth?6*rows:kind==Modifier?rows:kind==Navy?rows:cols;
    }
    UP_HD unsigned jobs()const{return kind==Navy || kind==Growth || kind==Modifier ? rows:cols;}
    UP_HD unsigned matrix()const{return 1+2*cols+3*rows;}
};
struct Packet { Shape s; I x[max_words]; };
struct Output {I y[max_out];};
constexpr unsigned max_group=24, group_pairs=1024;
struct Work {
    struct Part { const Packet* input; Output* output; unsigned jobs; };
    Part parts[max_group];
};
static_assert(sizeof(Work)<=1024);
inline bool mappable(Shape s){
    return s.words() && s.words()<=4096 && (s.kind!=Navy || s.cols*s.keys<=group_pairs);
}
inline unsigned head_size(Shape s){
    // Numeric columns are independent. Never divide an ordered choice or a growth row.
    const unsigned n=s.jobs();
    return s.kind==Navy || s.kind>=Growth || n<8 ? n:n-n/4;
}
inline bool admit(Kind k,U rows,U cols,U nanoseconds,bool busy){
    if(busy || !cols || !rows || cols>max_out || rows>max_words || k>=Growth)return false;
    // Conservative packing-free estimates, in ns, from the headless cost probe.
    const U cpu_ns=k==Navy ? 8*rows*cols : (k==World ? rows*cols/2 : rows*cols);
    return cpu_ns>nanoseconds+nanoseconds*3/10;
}
static_assert(offsetof(Packet,x)==16 && scalar_batch*6<=max_out);
inline bool valid(const Packet& p){
    const auto s=p.s;
    if(!s.words())return false;
    if(s.kind==Navy){
        for(unsigned i=0;i<s.rows;i++){
            const I key=p.x[1+2*s.cols+3*i];
            if(key < -1 || key>=I(s.keys))return false;
        }
    }
    return true;
}
struct First {I value; U eligible;};
UP_HD inline First first(const Packet& p,unsigned i){
    const I h=p.x[p.s.matrix()+i];
    if(h<0)return {0,0};
    return {fixed_div_100k(p.x[2+2*(i%p.s.cols)],plus(F,h)),1};
}
UP_HD inline I navy(const Packet& p,const First* basis,unsigned row){
    const auto* t=p.x+1+2*p.s.cols+3*row;
    I high=0,previous=0;
    int win=-1,old=-1;
    for(unsigned j=0;j<p.s.cols;j++){
        const auto id=p.x[1+2*j];
        if(id<0)continue;
        I score=p.x[2+2*j];
        if(t[0]>=0){
            const auto& b=basis[unsigned(t[0])*p.s.cols+j];
            if(!b.eligible)continue;
            score=fixed_div_100k(b.value,t[1]);
        }
        if(win<0 || score>high){win=int(j);high=score;}
        if(t[2]==id){old=int(j);previous=score;}
    }
    if(win<0)return t[2];
    if(old>=0 && old!=win && high<=fixed_mul_100k(p.x[0],previous))win=old;
    return p.x[1+2*win];
}
UP_HD inline void calculate(const Packet& p,const First* basis,Output& out,unsigned i){
    const Shape s=p.s;
    if(s.kind==Navy){out.y[i]=navy(p,basis,i);return;}
    if(s.kind==Growth){
        auto* a=p.x+i*10;
        const Change v=grow({a[0],a[1],a[2],a[3],a[4],a[5],a[6],a[7],a[8],a[9]});
        auto* t=out.y+i*6;
        t[0]=v.x0;t[1]=v.x1;t[2]=v.y0;t[3]=v.y1;t[4]=v.da;t[5]=v.db;
    }else if(s.kind==Modifier){
        const I* a=p.x+i*3;
        out.y[i]=fixed_mul_100k(a[0],plus(a[1],a[2]));
    }else{
        I sum=0;
        for(unsigned j=0;j<s.rows;j++)sum=plus(sum,p.x[j*s.cols+i]);
        out.y[i]=sum;
    }
}
inline bool cpu(const Packet& p,First* basis,Output& out){
    if(!valid(p))return false;
    if(p.s.kind==Navy)
        for(unsigned i=0;i<p.s.cols*p.s.keys;i++)basis[i]=first(p,i);
    for(unsigned i=0;i<p.s.jobs();i++)calculate(p,basis,out,i);
    return true;
}
inline bool device_worthwhile(Shape s,Mode mode){
    if(mode==Verify)return true;
    if(s.kind==Growth || s.kind==Modifier)return false;
    if(mode==Gpu)return true;
    if(mode!=Adaptive)return false;
    // Initial bounds only. Small batches have no opportunity to hide the transfer.
    return s.kind==Navy ? s.rows*s.cols>=4096 : s.rows*s.cols>=16384;
}
#undef UP_HD
} // namespace v3::upstream
