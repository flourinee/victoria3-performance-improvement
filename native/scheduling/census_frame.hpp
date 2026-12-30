#pragma once
#include "census_bank.hpp"
#include <algorithm>
#include <cstring>
#include <vector>
#include <bit>
#include <stdexcept>

namespace v3::census::bank {
// The producer compares cells as it reads them, once, in row order.
// Consecutive changes form one run. A gap of one word costs no more than
// a second descriptor, so include that word if the next run starts there.
struct Changes {
    std::vector<Run> ranges;
    U changed{},words{},packed{};
    void reset(){ranges.clear();changed=words=packed=0;}
    void mark(unsigned index){
        ++changed;
        if(!ranges.empty()){
            auto& last=ranges.back();
            const U end=U(last.first)+last.count;
            if(index<=end+1){
                const auto n=index-last.first+1;
                packed+=wire(n,true)-wire(last.count,true);
                words+=n-last.count;last.count=n;
                return;
            }
        }
        ranges.push_back({index,1});++words;++packed;
    }
};

struct Part {
    unsigned id{},rows{},columns{},values{},narrow{},pitch{},prior_rows{},prior_values{},encoded{};
    U revision{};
    Changes fields[4];
    U size_left{},money_left{};
    // A conservative L1 bound proves that *every* partial sum fits.
    // If any column fails its bound it keeps the original 64-bit format.
    static U magnitude(I x){return x<0?U(0)-U(x):U(x);}
    void check(I x,unsigned field){
        if(x>INT32_MAX || x<INT32_MIN)narrow&=~(field<<4);
    }
    void bound(I x,U& remaining,unsigned bit){
        auto m=magnitude(x);
        if(m>remaining)narrow&=~bit;
        else remaining-=m;
    }
    std::vector<I> data;
    std::vector<Prefix> prefix;
    std::vector<I> rounded;
    bool good{};
    void reset(unsigned handle,unsigned n){
        if(n>INT32_MAX)throw std::length_error("invalid row count");
        for(auto& d:fields)d.reset();
        ++revision;
        const bool past=good && handle==id && n<=pitch;
        prior_rows=past?rows:0;prior_values=past?values:0;
        if(!past)pitch=std::bit_ceil(n);
        id=handle;rows=n;columns=values=encoded=0;good=false;
        narrow=((Population|Qualification)<<4)|small_size|small_money|small_result;
        size_left=money_left=INT32_MAX;
        if(data.size()<3*U(pitch))data.resize(3*U(pitch));
        if(prefix.size()<n)prefix.resize(n);
    }
    void write(unsigned f,unsigned i,I x){
        U pos=U(f)*pitch+i;
        if(pos>=data.size())data.push_back(x);
        else if(i<(f==3?prior_values:prior_rows) && data[pos]==x)return;
        else data[pos]=x;
        fields[f].mark(i);
    }
    void encode(unsigned i,const Row& r){
        if(i!=encoded || i>=rows || r.category>=3 || r.type>=INT32_MAX)
            throw std::invalid_argument("invalid census row");
        ++encoded;
        const I size=plus(r.workers,r.dependents),kind=I((U(r.type)<<8)|r.category);
        write(0,i,size);write(1,i,r.balance);write(2,i,kind);
        check(size,Size);check(r.balance,Balance);check(kind,Kind);
        bound(size,size_left,small_size);bound(r.balance,money_left,small_money);
        columns=std::max(columns,r.type+1);
    }
    void append(I x){
        if(values==UINT32_MAX)throw std::length_error("invalid vector count");
        check(x,Qualification);
        if(magnitude(x)>U(INT32_MAX)*100000)narrow&=~small_result;
        write(3,values++,x);
    }
    bool seal(){
        if(!rows || encoded!=rows || !columns)return false;
        if(rounded.size()<values)rounded.resize(values);
        good=true;return true;
    }
    bool valid()const{return good && rows && encoded==rows;}
    U active()const{return 3*U(rows)+values;}
    bool use(unsigned i,I raw,I& value)const{
        if(i>=values || raw!=data[3*U(pitch)+i])return false;
        value=rounded[i];return true;
    }
    U words()const{return 7*U(pitch)+2*U(values);}
    // A CPU reader has the same prior prefixes as the GPU. For every
    // category/type encountered in the suffix, recover its carry once.
    void cpu(){
        auto start=[&](unsigned f){return fields[f].changed?fields[f].ranges.front().first:rows;};
        const auto people=std::min(start(0),start(2)),money=start(1);
        if(people<rows){
            I cat[3]{};
            std::vector<I> by_type(columns);
            for(unsigned i=0;i<people;++i){
                U k=U(data[2*U(pitch)+i]);
                cat[k&255]=prefix[i].category;by_type[k>>8]=prefix[i].type;
            }
            for(unsigned i=people;i<rows;++i){
                U k=U(data[2*U(pitch)+i]);
                auto& a=cat[k&255];auto& b=by_type[k>>8];
                prefix[i].category=a=plus(a,data[i]);prefix[i].type=b=plus(b,data[i]);
            }
        }
        I neg=money?prefix[money-1].negative:0,pos=money?prefix[money-1].positive:0;
        for(unsigned i=money;i<rows;++i){
            auto v=data[pitch+i];
            if(v>0)pos=plus(pos,v);
            if(v<0 && v!=INT64_MIN)neg=I(U(neg)-U(v));
            prefix[i].negative=neg;prefix[i].positive=pos;
        }
        for(auto r:fields[3].ranges)
            for(unsigned k=r.first;k<r.first+r.count;++k)rounded[k]=round_100k(data[3*U(pitch)+k]);
    }
    void calculate(std::vector<Prefix>& sums,std::vector<I>& result)const{
        sums.resize(rows);result.resize(values);
        I cat[3]{},neg=0,pos=0;
        std::vector<I> by_type(columns);
        for(unsigned i=0;i<rows;++i){
            const auto key=U(data[2*U(pitch)+i]);
            auto& a=cat[key&255];auto& b=by_type[key>>8];
            a=plus(a,data[i]);b=plus(b,data[i]);
            const auto v=data[pitch+i];
            if(v>0)pos=plus(pos,v);
            if(v<0 && v!=INT64_MIN)neg=I(U(neg)-U(v));
            sums[i]={a,neg,pos,b};
        }
        for(unsigned k=0;k<values;++k)result[k]=round_100k(data[3*U(pitch)+k]);
    }
};

// Only a directly preceding successfully completed capture can supply
// unchanged words. A dropped phase or a new allocation forces a full seed.
struct TransferSize {
    U changed{},logical_in{},logical_out{},ranges{},up{},down{};
};
struct Image {
    unsigned id{},pitch{};
    U epoch{},revision{};
    TransferSize plan(const Part& p,U gen,Job& j)const{
        TransferSize n;
        const bool same=epoch && epoch==gen && id==p.id && pitch==p.pitch;
        const bool full=!same || (revision!=p.revision && revision+1!=p.revision);
        j.rows=p.rows;j.values=p.values;j.columns=p.columns;j.pitch=p.pitch;
        j.dirty=0;j.people=j.money=p.rows;
        for(unsigned f=0;f<4;++f){
            j.runs[f]=0;
            auto& d=p.fields[f];
            const auto len=f==3?p.values:p.rows;
            if(!len || (!full && (revision==p.revision || !d.changed)))continue;
            j.dirty|=1u<<f;
            const bool small=p.narrow&(16u<<f);
            const U packet=(small?d.packed:d.words)+d.ranges.size();
            const bool runs=!full && packet<wire(len,small);
            n.changed+=full?len:d.changed;
            n.logical_in+=runs?d.words:len;
            if(runs)j.runs[f]=unsigned(d.ranges.size());
            n.ranges+=j.runs[f];n.up+=runs?packet:wire(len,small);
            if(f==3){
                n.logical_out+=runs?d.words:len;
                n.down+=runs?((p.narrow&small_result)?d.packed:d.words):wire(len,p.narrow&small_result);
            }else{
                auto& start=f==1?j.money:j.people;
                start=std::min(start,full?0u:d.ranges.front().first);
            }
        }
        if(j.dirty)j.dirty|=p.narrow;
        n.logical_out+=2*U(p.rows-j.people)+2*U(p.rows-j.money);
        n.down+=prefix_words(j);
        return n;
    }
    void publish(const Part& p,U gen)noexcept{
        id=p.id;pitch=p.pitch;revision=p.revision;epoch=gen;
    }
};
inline void pack(const Part& p,const Job& j,I* stage){
    auto dst=stage+j.src;
    for(unsigned f=0;f<4;++f)if(j.dirty&(1u<<f)){
        const bool small=j.dirty&(16u<<f);
        for(unsigned k=0;k<(j.runs[f]?j.runs[f]:1);++k){
            auto span=j.runs[f]?p.fields[f].ranges[k]:Run{0,f==3?p.values:p.rows};
            if(j.runs[f])*dst++=I((U(span.count)<<32)|span.first);
            const auto* src=p.data.data()+U(f)*p.pitch+span.first;
            if(small){
                for(U i=0;i<span.count;i+=2)dst[i/2]=I(join32(src[i],i+1<span.count?src[i+1]:0));
            }else std::memcpy(dst,src,U(span.count)*sizeof(I));
            dst+=wire(span.count,small);
        }
    }
}
inline void readback(Part& p,const Job& j,const I* stage){
    auto src=stage+j.dst;
    for(unsigned group=0;group<2;++group){
        auto start=group?j.money:j.people;
        bool small=j.dirty&(group?small_money:small_size);
        for(unsigned i=0;i<p.rows-start;++i){
            I a=small?extract32(U(src[i]),0):src[2*i];
            I b=small?extract32(U(src[i]),1):src[2*i+1];
            auto& v=p.prefix[start+i];
            if(group){v.negative=a;v.positive=b;}
            else {v.category=a;v.type=b;}
        }
        src+=wire(2*U(p.rows-start),small);
    }
    if(j.dirty&Qualification){
        bool small=j.dirty&small_result;
        for(unsigned k=0;k<(j.runs[3]?j.runs[3]:1);++k){
            auto span=j.runs[3]?p.fields[3].ranges[k]:Run{0,p.values};
            auto dst=p.rounded.data()+span.first;
            if(small){
                for(unsigned i=0;i<span.count;++i)dst[i]=extract32(U(src[i/2]),i);
            }else std::memcpy(dst,src,U(span.count)*sizeof(I));
            src+=wire(span.count,small);
        }
    }
}
static_assert(sizeof(Prefix)==4*sizeof(I));
} // namespace v3::census::bank
