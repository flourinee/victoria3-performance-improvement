#pragma once
#include "need_columns.hpp"
#include <algorithm>
#include <cstdint>
#include <vector>
#include <numeric>

// Host-only. Neither a game pointer nor a hash of a row authorizes reuse.
// The unfiltered collector remains the oracle while write coverage is open.
namespace v3::needs::delta {
struct Frame {
    Rules rules{};
    unsigned cols{},rows{},items{};
    U terms{};
    std::vector<Row> row;
    std::vector<Item> item;
    std::vector<unsigned> ids;
    void reset(Rules r,unsigned n){
        rules=r;cols=n;rows=items=0;terms=0;
        row.clear();item.clear();ids.clear();
    }
    bool add(I w,unsigned k){
        if(k>=cols || items==UINT32_MAX)return false;
        item.push_back({w,k,0});++items;return true;
    }
    bool append(I a,I b,I base,I mod,bool adjusted,unsigned first,unsigned count){
        if(first>items || count>items-first || count>0x7fffffffu || rows==UINT32_MAX)return false;
        row.push_back({a,b,base,mod,first,count|(adjusted?0x80000000u:0u)});
        ++rows;terms+=count;return true;
    }
    bool valid() const {
        if(!cols || rows!=row.size() || rows!=ids.size() || items!=item.size())return false;
        for(const auto& i:item)if(i.key>=cols)return false;
        for(const auto& r:row)if(r.first>items || r.count()>items-r.first)return false;
        return true;
    }
};
struct Counts {
    U kept{},inserted{},removed{},unchanged{},changed{};
    U moved{},resized{},reweighted{},paired{},rebuilt{};
};
inline bool same_weights(const Frame& a,const Frame& b,unsigned i,unsigned k){
    const auto& x=a.row[i];const auto& y=b.row[k];
    if(x.count()!=y.count())return false;
    for(unsigned j=0;j<x.count();++j){
        auto& u=a.item[x.first+j];auto& v=b.item[y.first+j];
        if(u.key!=v.key || u.weight!=v.weight)return false;
    }
    return true;
}
inline void apply(const Frame& f,const Row& r,I* total,bool undo){
    const I q=coefficient(f.rules,r);
    for(unsigned j=0;j<r.count();++j){
        const auto& t=f.item[r.first+j];
        auto x=U(market_delta_fast::fixed_mul_100k(q,t.weight));
        total[t.key]=I(U(total[t.key])+(undo ? U(0)-x : x));
    }
}
// Signed differences are computed after both original truncations. An
// inserted or removed row does not alias its predecessor, even on ID reuse.
struct State {
    U session{};
    unsigned object{};
    Frame old;
    std::vector<I> values;
    std::vector<unsigned> order,next,subtract,add;
    bool matches(U epoch,unsigned id,const Frame& f)const{
        return epoch && epoch==session && object==id && f.cols==old.cols &&
            f.rules.scale==old.rules.scale && f.rules.div==old.rules.div &&
            f.rules.building==old.rules.building;
    }
    bool update(U epoch,unsigned id,Frame& f,Counts& c){
        if(!epoch || !f.valid())return false;
        const bool reuse=matches(epoch,id,f);
        // Match by full handle, then by occurrence. Moving a row within
        // the native list must not make the rest of that list look dirty.
        next.resize(f.rows);
        std::iota(next.begin(),next.end(),0u);
        std::sort(next.begin(),next.end(),[&](unsigned a,unsigned b){
            return f.ids[a]==f.ids[b]?a<b:f.ids[a]<f.ids[b];
        });
        subtract.clear();add.clear();
        const unsigned n=reuse?old.rows:0;
        unsigned a=0,b=0;
        c={};
        while(a<n || b<f.rows){
            const auto i=a<n?order[a]:0,k=b<f.rows?next[b]:0;
            const bool left=a<n && (b==f.rows || old.ids[i]<=f.ids[k]);
            const bool right=b<f.rows && (a==n || f.ids[k]<=old.ids[i]);
            a+=left;b+=right;
            if(left && right){
                ++c.paired;c.moved+=i!=k;
                const auto& x=old.row[i];const auto& y=f.row[k];
                const bool weights=same_weights(old,f,i,k);
                const bool sizes=x.a==y.a && x.b==y.b;
                c.resized+=!sizes;c.reweighted+=!weights;
                if(sizes && weights && x.base==y.base && x.modifier==y.modifier &&
                   x.adjusted()==y.adjusted()){
                    c.kept+=x.count();++c.unchanged;continue;
                }
            }
            if(left){subtract.push_back(i);c.removed+=old.row[i].count();}
            if(right){add.push_back(k);c.inserted+=f.row[k].count();}
            ++c.changed;
        }
        // When undo+redo costs at least one complete evaluation, take
        // the original linear path. This choice uses no observed fixture.
        if(!reuse || c.removed+c.inserted>=f.terms){
            values.assign(f.cols,0);
            for(auto& r:f.row)apply(f,r,values.data(),false);
            c.rebuilt=f.terms;
        }else{
            for(auto i:subtract)apply(old,old.row[i],values.data(),true);
            for(auto i:add)apply(f,f.row[i],values.data(),false);
        }
        session=epoch;object=id;order.swap(next);std::swap(old,f);return true;
    }
};
} // namespace v3::needs::delta
