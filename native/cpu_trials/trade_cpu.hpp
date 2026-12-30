#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include "../economy/market_delta_fast.hpp"

// 1.15.3 read-only inputs. Maps and slot hints expire with the native range.
namespace v3::trade_cpu {
using B=unsigned char;
using P=const B*;
using U=std::uint64_t;
using I=std::int64_t;
using addr=std::uintptr_t;
enum : unsigned { empty=1, factor=2, pair=4, audit=8 };
constexpr bool enabled(unsigned mask,unsigned bit,unsigned role,U before,U now) {
    return role==0 && before==now && (mask&bit)!=0;
}
template<class T> inline T get(P p, std::size_t off) {
    T v; std::memcpy(&v,p+off,sizeof(v));return v;
}
template<class T> inline void set(B* p,std::size_t off,T v){
    std::memcpy(p+off,&v,sizeof(v));
}

constexpr unsigned stride=80, max_goods=128;
// A private non-owning price input. The game never destroys or mutates this
// view. Only two value arrays are needed. Empty descriptors are initialized
// once per outer trade job, with the original vtable and allocator fields.
struct EmptyView {
    alignas(16) B data[8*stride];
    I values[2][max_goods];
    P source{};
    int last=-1;
    unsigned side{};
    static bool blank(P p){
        return !get<U>(p,8) && !get<U>(p,16) && !get<U>(p,32) && !get<U>(p,40)
            && !get<U>(p,48) && !get<U>(p,56) && !get<int>(p,72);
    }
    bool build(P maps,unsigned id,unsigned direction,I delta,unsigned count){
        if(!maps || direction>1 || count>max_goods || id>=count || !delta)return false;
        for(unsigned i=0;i<8;++i)if(!blank(maps+i*stride))return false;
        if(source!=maps){
            std::memcpy(data,maps,sizeof(data));
            std::memset(values,0,sizeof(values));
            source=maps;last=-1;
        }
        for(unsigned k=0;k<2;++k){
            if(last>=0){
                auto p=data+(side+4*k)*stride;
                set<U>(p,32+(unsigned(last)>>6)*8,0);
                values[k][last]=0;
                if(side!=direction){
                    set<U>(p,8,0);set<U>(p,16,0);
                }
            }
            auto p=data+(direction+4*k)*stride;
            set(p,8,values[k]+0);
            set(p,16,count);set(p,20,count);
            set<U>(p,32+(id>>6)*8,U(1)<<(id&63));
            values[k][id]=delta;
        }
        side=direction;last=int(id);
        return true;
    }
    bool equal(P actual)const{
        if(!actual || last<0)return false;
        for(unsigned j=0;j<8;++j){
            auto a=data+stride*j,b=actual+stride*j;
            if(get<int>(b,60) || std::memcmp(a+32,b+32,16))return false;
            if(j%4==side){
                I val{};
                if(!market_delta_fast::map_lookup_checked(b,last,max_goods,val) ||
                   val!=values[j/4][last])return false;
            }
        }
        return true;
    }
};

inline I cost(I base,I value,I floor){
    const I v=market_delta_fast::fixed_mul_100k(base,I(U(value)+100000));
    return v<floor?floor:v;
}
constexpr unsigned modifier_index(std::uint16_t key,unsigned mask){
    return ((((0x811c9dc5u^(key&255u))*0x1000193u)^(key>>8))*0x1000193u)&mask;
}

// Never cache a pointer to a movable entry. Recheck the backing array and
// slot key on each hit. An empty home bucket proves absence at this read.
struct Modifier {
    P holder{},array{};
    unsigned mask{},index{};
    std::uint16_t key{};
    bool present{},ready{};
    bool read(P owner,std::uint16_t k,I missing,I& val,bool& hit){
        hit=false;
        if(!owner)return false;
        auto cells=get<P>(owner,0x18);
        auto m=get<unsigned>(owner,0x24);
        if(!cells || m>0xffffff || (m&(m+1)))return false;
        const unsigned last=m+get<B>(owner,0x28);
        if(ready && owner==holder && key==k && cells==array && mask==m && index<=last){
            auto p=cells+24*U(index);
            if(present && p[4] && get<std::uint16_t>(p,8)==k){
                val=get<I>(p,16);hit=true;return true;
            }
            if(!present && !p[4]){val=missing;hit=true;return true;}
        }
        ready=false;
        holder=owner;array=cells;mask=m;key=k;
        index=modifier_index(k,m);
        for(unsigned length=1;length<=255 && index<=last;++length,++index){
            auto p=cells+24*U(index);
            if(p[4]<length){
                if(length!=1)return false;
                present=false;ready=true;val=missing;return true;
            }
            if(get<std::uint16_t>(p,8)==k){
                present=true;ready=true;val=get<I>(p,16);return true;
            }
        }
        return false;
    }
};

struct Pairs {
    struct Slot { P owner,table; unsigned key,index; };
    Slot slots[128]{};
    static constexpr unsigned bucket(addr p,unsigned key){
        return unsigned((p>>5)^key^(key>>16))&127;
    }
    static unsigned limit(P owner){
        const unsigned mask=get<unsigned>(owner,0x894);
        return mask<=0xffffff ? mask+1+get<B>(owner,0x898) : 0;
    }
    P lookup(P owner,unsigned key)const{
        auto& s=slots[bucket(addr(owner),key)];
        if(!owner || s.owner!=owner || key!=s.key ||
           get<P>(owner,0x888)!=s.table || s.index>=limit(owner))return nullptr;
        auto p=s.table+96*U(s.index);
        return p[4] && get<unsigned>(p,8)==key ? p+16 : nullptr;
    }
    void remember(P owner,unsigned key,P result){
        if(!owner || !result)return;
        auto table=get<P>(owner,0x888);
        if(!table || addr(result)<addr(table)+16)return;
        const auto bytes=addr(result)-addr(table)-16;
        if(bytes%96 || bytes/96>=limit(owner))return; // Includes native default object.
        const auto index=unsigned(bytes/96);
        auto p=table+96*U(index);
        if(p[4] && get<unsigned>(p,8)==key)
            slots[bucket(addr(owner),key)]={owner,table,key,index};
    }
};
} // namespace v3::trade_cpu
