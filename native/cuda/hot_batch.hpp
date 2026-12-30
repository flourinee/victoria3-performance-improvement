#pragma once
#include "upstream.hpp"
#include <cstring>

#ifdef __CUDACC__
#define HOT_HD __host__ __device__
#else
#define HOT_HD
#endif

namespace v3::hot {
using namespace upstream;
constexpr unsigned limit=8192, tile=256, capacity=65536, descriptors=1024;
constexpr unsigned threshold=4096;
struct Query { I x,y,size,cut,radius2,weight; };
struct Row { I x,y,amount; }; // A negative amount encodes the optional multiplier.
struct Best { I score,index; };
static_assert(sizeof(Query)==48 && sizeof(Row)==24 && sizeof(Best)==16);
HOT_HD inline Best none(){return {INT64_MIN,-1};}
HOT_HD inline Best best(Best a,Best b){
    return b.score>a.score || (b.score==a.score && b.index<a.index)?b:a;
}
HOT_HD inline I ratio(I n,I size){
    const auto v=fixed_div_100k(scale(n),scale(size>1?size:1));
    return v<F?v:F;
}
HOT_HD inline Best choose(Query q,Row r,unsigned i){
    if(!r.amount || r.amount>INT32_MAX || r.amount<-I(INT32_MAX))return none();
    const I n=r.amount<0?-r.amount:r.amount;
    I a=ratio(n,q.size);
    if(a<q.cut)return none();
    I b=fixed_div_100k(scale(q.size<n?q.size:n),scale(n>1?n:1));
    I x=minus(q.x,r.x),y=minus(q.y,r.y);
    I h=fixed_div_100k(plus(fixed_mul_100k(x,x),fixed_mul_100k(y,y)),q.radius2);
    I v=fixed_div_100k(fixed_mul_100k(a,b),h>F?h:F);
    if(r.amount<0)v=fixed_mul_100k(v,q.weight);
    return best(none(),{v,I(i)});
}
inline Best reduce(const Query& q,const Row* r,unsigned n){
    Best b=none();
    for(unsigned i=0;i<n;++i)b=best(b,choose(q,r[i],i));
    return b;
}
constexpr unsigned bucket(unsigned n) {
    return n<512?0:n<1024?1:n<2048?2:n<threshold?3:4;
}
enum Family:unsigned { Score=1, Demand=2, Population=4, Factor=8, Contribution=16 };
constexpr unsigned all=Score|Demand|Population|Factor|Contribution;
constexpr bool single(unsigned mask){return mask && !(mask&(mask-1)) && !(mask&~all);}
struct Part { unsigned mask,in,out,rows,cols,first; };
struct Input {
    unsigned count,words,outputs,rows,mask;
    Part parts[descriptors];
    I x[capacity];
};
struct Results { I y[capacity]; };
inline unsigned blocks(unsigned n){return (n+tile-1)/tile;}
inline void clear(Input& p){p.count=p.words=p.outputs=p.rows=p.mask=0;}
// A descriptor never crosses an original selection, market or input layout.
inline bool append(Input& p,Family k,unsigned n,unsigned cols,const I* data,const Query* q=nullptr){
    if(p.rows>limit || p.words>capacity || p.outputs>capacity || p.count>descriptors ||
       !n || n>limit || n>limit-p.rows || !single(k) || !data ||
       (k==Score)!=bool(q) || (k==Demand?(!cols || cols>tile):cols!=0))return false;
    const unsigned groups=k==Demand?1:blocks(n);
    const unsigned width=k==Demand?cols:k==Population?10:k==Contribution?2:3;
    const unsigned in=width*n+(k==Score?6:0);
    const unsigned out=k==Score?groups*2:k==Demand?cols:k==Population?6*n:n;
    if(in>capacity-p.words || out>capacity-p.outputs || groups>descriptors-p.count)return false;
    for(unsigned i=0;i<groups;i++)
        p.parts[p.count++]={k,p.words,p.outputs,n,cols,i*tile};
    if(q)std::memcpy(p.x+p.words,q,sizeof(Query));
    std::memcpy(p.x+p.words+(q?6:0),data,n*width*sizeof(I));
    p.words+=in;p.outputs+=out;p.rows+=n;p.mask|=k;
    return true;
}
inline bool valid_layout(const Input& p){
    if(!p.count || p.count>descriptors || !p.rows || p.rows>limit ||
       p.words>capacity || p.outputs>capacity || (p.mask&~all))return false;
    unsigned offset=0,out=0,rows=0,mask=0;
    for(unsigned j=0;j<p.count;){
        const auto d=p.parts[j];
        if(!single(d.mask) || !d.rows || d.rows>limit-rows || d.in!=offset || d.out!=out ||
           (d.mask==Demand?(!d.cols || d.cols>tile):d.cols!=0))return false;
        const unsigned count=d.mask==Demand?1:blocks(d.rows);
        if(count>p.count-j)return false;
        for(unsigned k=0;k<count;k++){
            const auto a=p.parts[j++];
            if(a.in!=d.in || a.out!=d.out || a.mask!=d.mask || a.rows!=d.rows ||
               a.cols!=d.cols || a.first!=k*tile)return false;
        }
        rows+=d.rows;mask|=d.mask;
        offset+=d.rows*(d.mask==Demand?d.cols:d.mask==Population?10:d.mask==Contribution?2:3)
                +(d.mask==Score?6:0);
        out+=d.mask==Score?2*count:d.mask==Demand?d.cols:d.rows*(d.mask==Population?6:1);
    }
    return rows==p.rows && mask==p.mask && out==p.outputs && offset==p.words;
}
HOT_HD inline Best value(const Input& p,Part d,unsigned i){
    const I* a=p.x+d.in;const I* b=a+6+i*3;
    return choose({a[0],a[1],a[2],a[3],a[4],a[5]},{b[0],b[1],b[2]},i);
}
HOT_HD inline void other(const Input& p,Part d,unsigned i,Results& o){
    auto a=p.x+d.in;auto b=o.y+d.out;
    if(d.mask&Demand){
        if(i>=d.cols)return;
        I total=0;
        for(unsigned j=0;j<d.rows;j++)total=plus(total,a[j*d.cols+i]);
        b[i]=total;
    }else if(i<d.rows){
        if(d.mask&Population){
            a+=i*10;b+=i*6;
            auto v=grow({a[0],a[1],a[2],a[3],a[4],a[5],a[6],a[7],a[8],a[9]});
            b[0]=v.x0;b[1]=v.x1;b[2]=v.y0;b[3]=v.y1;b[4]=v.da;b[5]=v.db;
        }else if(d.mask&Factor)
            b[i]=fixed_mul_100k(a[3*i],plus(a[3*i+1],a[3*i+2]));
        else b[i]=fixed_mul_100k(a[2*i],a[2*i+1]);
    }
}
inline Best winner(const Results& out,unsigned offset,unsigned n){
    Best b=none();
    for(unsigned j=0;j<blocks(n);j++){
        auto a=out.y+offset+2*j;
        b=best(b,{a[0],a[1]});
    }
    return b;
}
inline void reference(const Input& p,Results& out){
    for(unsigned j=0;j<p.count;j++){
        auto d=p.parts[j];
        if(d.mask&Score){
            Best b=none();
            for(unsigned i=d.first;i<d.rows && i<d.first+tile;i++)b=best(b,value(p,d,i));
            auto a=out.y+d.out+2*(d.first/tile);
            a[0]=b.score;a[1]=b.index;
        }else for(unsigned t=0;t<tile;t++)other(p,d,d.first+t,out);
    }
}
} // namespace v3::hot
#undef HOT_HD
