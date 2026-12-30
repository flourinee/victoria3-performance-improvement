#pragma once
#include "dual_columns.hpp"
#include <cstring>

#ifdef __CUDACC__
#define RES_HD __host__ __device__
#else
#define RES_HD
#endif

namespace v3::resident {
using dual::I;
using dual::U;
constexpr unsigned pops=131072, states=2048, markets=1024, width=32, members=8192;
constexpr unsigned local=2*pops, access=local+states*width, membership=access+states,
    factor=membership+members, divisor=factor+1, world=divisor+1, words=world+markets*width;
constexpr unsigned maxJobs=pops, maxChanges=2*pops+2;
constexpr unsigned none=~0u;
enum Phase:unsigned { People=0, Economy=1, PopDelta=2 };
enum Mode:unsigned { Verify=32, Host, Device, Full, ChangeCheck, ChangeHost, ChangeDevice };
struct Store {I data[words];};
struct Pair {U a,b;};
// All offsets are in numeric words. The host retains game pointers, identities
// and subscriber masks. The device sees dirty words followed by job keys.
struct Packet {
    unsigned phase,changes,main,ai;
    Pair list[maxChanges+maxJobs];
    void reset(Phase p){phase=p;changes=main=ai=0;}
    // One rule pair, N pairs of final source values and four 32-bit slot
    // numbers per trailing pair. Dirty bits enumerate strictly increasing
    // slots. Each GPU lane owns its two writes and both derived results.
    bool delta(unsigned n,I scale,I div){
        if(n>pops)return false;
        reset(PopDelta);main=n;list[0]={U(scale),U(div)};
        return true;
    }
    bool row(unsigned i,unsigned key,I a,I b){
        if(phase!=PopDelta || i>=main || key>=pops)return false;
        list[1+i]={U(a),U(b)};
        auto& keys=list[1+main+i/4];
        if(!(i%4))keys={};
        auto& part=(i&2)?keys.b:keys.a;
        part|=U(key)<<(32*(i&1));
        return true;
    }
    RES_HD unsigned slot(unsigned i)const{
        const auto& keys=list[1+main+i/4];
        return unsigned(((i&2)?keys.b:keys.a)>>(32*(i&1)));
    }
    bool patch(unsigned key,I value){
        if(phase==PopDelta || key>=world || changes>=maxChanges || main || ai)return false;
        list[changes++]={key,U(value)};return true;
    }
    bool job(unsigned key,U aux=0,bool consumer=false){
        if(phase==PopDelta || main+ai>=maxJobs || (!consumer && ai))return false;
        list[changes+main+ai]={key,aux};
        if(consumer)++ai;else ++main;
        return true;
    }
    size_t bytes()const{
        const auto pairs=phase==PopDelta?1+main+(main+3)/4:changes+main+ai;
        return offsetof(Packet,list)+pairs*sizeof(Pair);
    }
    size_t result_bytes()const{return (phase==Economy?main+ai:2*main)*sizeof(I);}
    bool valid()const{
        if(phase==PopDelta){
            if(main>pops || changes || ai)return false;
            for(unsigned i=0;i<main;i++)
                if(slot(i)>=pops || (i && slot(i)<=slot(i-1)))return false;
            return true;
        }
        if(phase>Economy || changes>maxChanges || main>maxJobs || ai>maxJobs-main ||
           (phase==People && ai))return false;
        for(unsigned i=0;i<changes;i++)if(list[i].a>=world)return false;
        for(unsigned i=0;i<main+ai;i++){
            auto q=list[changes+i];
            if(phase==People){if(q.a>=pops)return false;}
            else if(i<main){
                if(q.a>=markets*width || (q.b>>32)>members ||
                   unsigned(q.b)>members-(q.b>>32))return false;
            }else if(q.a>=states*width || q.b>=markets*width || q.a%width!=q.b%width)return false;
        }
        return true;
    }
};
struct Result {I value[2*maxJobs];};
// Patches precede jobs on the wire, including when only one component
// of a population changes. Do not interleave them while scanning rows.
struct DirtyPeople {
    unsigned index[pops],count{};
    bool add(unsigned k){
        if(k>=pops || count>=pops)return false;
        index[count++]=k;return true;
    }
    bool append(Packet& p)const{
        for(unsigned j=0;j<count;++j)if(!p.job(index[j]))return false;
        return true;
    }
};
static_assert(sizeof(Packet)+sizeof(Store)+sizeof(Result)<16*1024*1024);
RES_HD inline I consumption(I a,I b,I scale,I div){
    using namespace market_delta_fast;
    return fixed_div_100k(dual::plus(I(U(a)*100000),fixed_mul_100k(I(U(b)*100000),scale)),div);
}
RES_HD inline I weighted(I x,I y,I k){
    using market_delta_fast::fixed_mul_100k;
    const I l=I(U(100000)-U(k));
    return dual::plus(fixed_mul_100k(l,l>0?x:0),fixed_mul_100k(k,k>0?y:0));
}
RES_HD inline void apply(const Packet& p,Store& s,unsigned i){
    if(i<p.changes)s.data[p.list[i].a]=I(p.list[i].b);
}
RES_HD inline void produce(const Packet& p,Store& s,Result& out,unsigned i){
    if(i>=p.main)return;
    if(p.phase==PopDelta){
        const auto key=p.slot(i);
        const auto row=p.list[1+i];
        const I a=I(row.a),b=I(row.b);
        s.data[2*key]=a;s.data[2*key+1]=b;
        out.value[2*i]=consumption(a,b,I(p.list[0].a),I(p.list[0].b));
        out.value[2*i+1]=dual::plus(a,b);
        return;
    }
    const auto q=p.list[p.changes+i];
    if(p.phase==People){
        I a=s.data[2*q.a],b=s.data[2*q.a+1];
        out.value[2*i]=consumption(a,b,s.data[factor],s.data[divisor]);
        out.value[2*i+1]=dual::plus(a,b);
    }else{
        const auto first=unsigned(q.b>>32),count=unsigned(q.b);
        U sum=0;
        for(unsigned j=0;j<count;j++){
            auto row=unsigned(s.data[membership+first+j]);
            if(row<states)sum+=U(s.data[local+row*width+q.a%width]);
        }
        s.data[world+q.a]=out.value[i]=I(sum);
    }
}
RES_HD inline void consume(const Packet& p,const Store& s,Result& out,unsigned i){
    if(i>=p.ai)return;
    const auto q=p.list[p.changes+p.main+i];
    out.value[p.main+i]=weighted(s.data[local+q.a],s.data[world+q.b],s.data[access+q.a/width]);
}
inline void cpu(const Packet& p,Store& s,Result& out){
    for(unsigned i=0;i<p.changes;i++)apply(p,s,i);
    for(unsigned i=0;i<p.main;i++)produce(p,s,out,i);
    for(unsigned i=0;i<p.ai;i++)consume(p,s,out,i);
}
// Shadow is valid only for a successfully submitted generation. No two
// lanes may patch one address with different values in the same launch.
struct Mirror {
    I value[world]{};
    bool present[world]{};
    unsigned seen[world]{},turn{};
    void reset(){std::memset(present,0,sizeof(present));}
    void next(){
        if(!++turn){std::memset(seen,0,sizeof(seen));++turn;}
    }
    bool put(Packet& p,unsigned k,I x,bool full){
        if(k>=world)return false;
        if(seen[k]==turn)return value[k]==x;
        seen[k]=turn;
        if(!full && present[k] && value[k]==x)return true;
        if(!p.patch(k,x))return false;
        value[k]=x;present[k]=true;return true;
    }
};
} // namespace v3::resident
#undef RES_HD
