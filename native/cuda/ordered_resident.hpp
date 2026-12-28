#pragma once
#include "ordered_values.hpp"
#include "market_packet.hpp"

namespace v3::cuda_market::ordered::split {
#ifdef __CUDACC__
#define SPLIT_HD __host__ __device__
#else
#define SPLIT_HD
#endif

// Each stream owns an independent generation and scratch space. A second
// distinct key hitting an occupied slot in this batch cannot evict the first.
constexpr unsigned prices=8192, demands=2048;
struct PriceKey { Pair local,world,extra; I access; };
inline PriceKey key(const Price& p) noexcept {return {p.local,p.world,p.extra[0],p.access};}
inline unsigned bucket(const PriceKey& k) noexcept {
    U h=(U(k.local.num)^U(k.world.den)*73^U(k.access)) * 0xbf58476d1ce4e5b9ULL;
    h=(h^U(k.local.den)^U(k.world.num)*131)*0x94d049bb133111ebULL;
    return unsigned(h^(h>>32))&(prices-1);
}
struct Quote { Pair base; I before; };
SPLIT_HD inline Quote quote(const PriceKey& p) noexcept {
    Pair base{blend(p.local.num,p.world.num,p.access),blend(p.local.den,p.world.den,p.access)};
    return {base,ratio(base,p.extra)};
}
struct FixedRow { I weight,price; };
struct DemandSlot {
    live::Basis basis;
    unsigned count;
    FixedRow rows[max_rows];
};
struct Device {
    Quote price[prices+batch_size];
    DemandSlot demand[demands+batch_size*needs];
};
struct Ref { I local,world; unsigned slot,targets,changed,offset; };
struct OrderDelta {
    Pair extra;
    I access,unit,limit;
    unsigned size,price;
    Ref refs[needs];
};
struct PriceWrite { PriceKey input; unsigned slot,pad; };
struct NeedWrite { I divisor; unsigned first,count,slot,pad; };
using RowBase=live::pipe::Base;
struct Packet {
    unsigned size,edits,price_writes,need_writes;
    SPLIT_HD const OrderDelta* orders()const {return reinterpret_cast<const OrderDelta*>(this+1);}
    SPLIT_HD const I* deltas()const {return reinterpret_cast<const I*>(orders()+size);}
    SPLIT_HD const PriceWrite* quotes()const {return reinterpret_cast<const PriceWrite*>(deltas()+edits);}
    SPLIT_HD const NeedWrite* needs_in()const {return reinterpret_cast<const NeedWrite*>(quotes()+price_writes);}
    SPLIT_HD const RowBase* rows()const {return reinterpret_cast<const RowBase*>(needs_in()+need_writes);}
};
constexpr size_t max_per_item=sizeof(OrderDelta)+sizeof(PriceWrite)+
    needs*(sizeof(NeedWrite)+max_rows*(sizeof(RowBase)+sizeof(I)));
constexpr size_t capacity=sizeof(Packet)+batch_size*max_per_item;
static_assert(sizeof(PriceKey)==56 && sizeof(OrderDelta)==112 && max_per_item==2016);
struct BaseRows {
    const RowBase* data;
    SPLIT_HD live::Fixed operator[](unsigned i)const noexcept {
        const auto& x=data[i];
        return {x.original,x.state,x.weight,x.minimum,x.maximum,x.price,0};
    }
};
struct BaseView { I divisor; unsigned count; BaseRows rows; };
SPLIT_HD inline void prepare(const Packet& p,Device& table,unsigned i) noexcept {
    if(i<p.price_writes){
        const auto& q=p.quotes()[i];
        table.price[q.slot]=quote(q.input);
    }else if(i-p.price_writes<p.need_writes){
        const auto& d=p.needs_in()[i-p.price_writes];
        auto& slot=table.demand[d.slot];
        const RowBase* src=p.rows()+d.first;
        slot.count=d.count;
        slot.basis.prepare(BaseView{d.divisor,d.count,{src}});
        for(unsigned j=0;j<d.count;++j)slot.rows[j]={src[j].weight,src[j].price};
    }
}
SPLIT_HD inline Answer finish(const Packet& p,const Device& table,unsigned i) noexcept {
    const auto& d=p.orders()[i];
    const auto& q=table.price[d.price];
    Answer a{q.before,ratio(q.base,d.extra),0};
    U sum=0;
    for(unsigned j=0;j<d.size;++j){
        const auto& r=d.refs[j];
        if(!r.changed)continue;
        const auto& slot=table.demand[r.slot];
        live::Changes change;
        change.target=r.targets;change.changed=r.changed;
        unsigned k=r.offset;
        for(unsigned b=0;b<slot.count;++b)
            if(r.changed&(1u<<b))change.delta[b]=p.deltas()[k++];
        const auto m=slot.basis.finish(slot,change);
        if(m.sum_orig_clamped<=0 || m.sum_new_clamped<=0)continue;
        const I amount=blend(r.local,r.world,d.access);
        const I old=projected(amount,m.target_orig_clamped,m.sum_orig_clamped,d.unit);
        const I fresh=projected(amount,m.target_new_clamped,m.sum_new_clamped,d.unit);
        sum+=U(fresh)-U(old);
    }
    a.delta=I(sum);
    if(d.limit)a.delta=d.limit<0 ? market::clamp_exact(a.delta,d.limit,0)
                                 : market::clamp_exact(a.delta,0,d.limit);
    return a;
}
#undef SPLIT_HD
#ifndef __CUDACC__
struct Directory {
    struct Entry { live::Key data; U batch; };
    struct PriceEntry { PriceKey data; U batch; };
    Entry bases[demands]{};
    PriceEntry quotes[prices]{};
    PriceWrite pw[batch_size];
    NeedWrite nw[batch_size*needs];
    RowBase rows[batch_size*needs*max_rows];
    I edits[batch_size*needs*max_rows];
    U batch{},epoch{};
    unsigned references{},warm_prices{},warm_needs{},delta_only{},dense{};
    size_t pack(void* dst,const Item* items,unsigned n,U generation) noexcept {
        if(!n || n>batch_size || !dst || !items)return 0;
        for(unsigned i=0;i<n;++i){
            const auto& d=items[i].demand;
            if(d.count>needs)return 0;
            for(unsigned j=0;j<d.count;++j)
                if(!valid(d.rows[j].input))return 0;
        }
        if(epoch!=generation || batch==~U(0)){
            for(auto& x:bases)x.batch=0;
            for(auto& x:quotes)x.batch=0;
            batch=0;epoch=generation;
        }
        ++batch;
        auto* p=static_cast<Packet*>(dst);
        *p={n,0,0,0};
        auto* orders=reinterpret_cast<OrderDelta*>(p+1);
        unsigned used=0;
        references=warm_prices=warm_needs=delta_only=0;
        dense=n*sizeof(ordered::Header);
        for(unsigned i=0;i<n;++i){
            const auto& src=items[i];
            auto& o=orders[i];
            const auto& d=src.demand;
            const auto pk=key(src.price);
            unsigned id=bucket(pk);
            auto& pe=quotes[id];
            bool warm=pe.batch && !std::memcmp(&pe.data,&pk,sizeof(pk));
            bool all=warm && pe.batch!=batch;
            if(!warm){
                if(pe.batch==batch)id=prices+i;
                else pe.data=pk;
                pw[p->price_writes++]={pk,id,0};
            }else if(all)++warm_prices;
            pe.batch=batch;
            // A local good with a zero limit always has zero market delta.
            o={src.price.extra[1],d.access,d.price,d.local?d.limit:0,
               d.local && !d.limit ? 0u:d.count,id,{}};
            for(unsigned j=0;j<d.count;++j){
                const auto& r=d.rows[j];
                dense+=r.input.count*sizeof(Row);
                if(!o.size)continue;
                live::Probe probe;
                if(!probe.from_request(r.input))return 0;
                ++references;
                const auto& k=probe.key;
                unsigned index=unsigned(k.hash())&(demands-1);
                auto& e=bases[index];
                if(!e.batch || !k.matches(e.data)){
                    all=false;
                    if(e.batch==batch)index=demands+i*needs+j;
                    else std::memcpy(&e.data,&k,k.bytes());
                    nw[p->need_writes++]={k.divisor,used,unsigned(k.count),index,0};
                    for(unsigned b=0;b<k.count;++b){
                        const auto& x=k.rows[b];
                        rows[used++]={x.original,x.state,x.weight,x.minimum,x.maximum,x.price};
                    }
                }else if(e.batch!=batch)++warm_needs;
                else all=false;
                e.batch=batch;
                const auto& c=probe.changes;
                o.refs[j]={r.local,r.world,index,c.target,c.changed,p->edits};
                for(unsigned bits=c.changed;bits;bits&=bits-1)
                    edits[p->edits++]=c.delta[std::countr_zero(bits)];
            }
            if(all)++delta_only;
        }
        auto* out=reinterpret_cast<unsigned char*>(orders+n);
        auto append=[&](const void* src,size_t size){std::memcpy(out,src,size);out+=size;};
        append(edits,p->edits*sizeof(I));
        append(pw,p->price_writes*sizeof(PriceWrite));
        append(nw,p->need_writes*sizeof(NeedWrite));
        append(rows,used*sizeof(RowBase));
        return size_t(out-static_cast<unsigned char*>(dst));
    }
};
#endif
} // namespace v3::cuda_market::ordered::split
