#pragma once
#include <cstdint>
#include <bit>
#include "need_index.hpp"

// One native level owns a stable goods manager. The presence bitmap and
// values are read afresh for each item. No prices or normalized weights
// survive the producer. Preserve duplicates and native unsigned wrap.
namespace v3::needs::weights {
using U=std::uint64_t;
template<class Id,class Mask,class Value>
bool sum(unsigned limit,unsigned count,Id id,Mask mask,Value value,
         U& result,U& visited,U& present){
    result=0;visited=0;present=0;
    if(!count || !limit)return false;
    // Only read words actually covered by the manager. An empty first
    // word excludes every alternative exactly when the domain fits in it.
    U bits=mask(0);
    if(limit<=64 && !bits)return true;
    unsigned last=0;
    for(unsigned i=0;i<count;++i){
        int k;
        if(!id(i,k))return false;
        ++visited;
        if(k<0 || unsigned(k)>=limit)continue;
        unsigned word=unsigned(k)>>6;
        if(word!=last){bits=mask(word);last=word;}
        if(bits & (U(1)<<(k&63))){
            U v;
            if(!value(unsigned(k),v))return false;
            result+=v;++present;
        }
    }
    return true;
}

// A group owns its definition links for this invocation only. Index the
// alternative IDs by bitmap word. There may be several occurrences of a
// bit: each duplicate starts a new piece and retains its contribution.
struct Dependencies {
    struct Piece {unsigned word;U bits;};
    struct Definition {
        const void* list;
        const void* manager;
        unsigned limit,first,count;
    };
    WeightIndex index;
    std::vector<Piece> pieces;
    std::vector<Definition> defs;
    template<class Id,class Mask,class Value>
    bool evaluate(const void* definition,const void* list,const void* manager,
                  unsigned limit,unsigned count,Id id,Mask mask,Value value,
                  U& result,U& visited,U& present,U& shared){
        result=visited=present=shared=0;
        if(!definition || !list || !manager || !limit || !count)return false;
        const auto first_word=mask(0);
        if(limit<=64 && !first_word)return true;
        auto& slot=index.lookup(definition,count);
        if(slot.group){
            const auto& d=defs[slot.first];
            if(d.list!=list || d.manager!=manager || d.limit!=limit){
                // A structural change invalidates this snapshot for the
                // remainder of the group, even if the old address returns.
                defs[slot.first].list=nullptr;
                return sum(limit,count,id,mask,value,result,visited,present);
            }
            shared=count;
        }else{
            if(pieces.size()>UINT32_MAX-count || defs.size()>=UINT32_MAX)return false;
            auto begin=unsigned(pieces.size());
            for(unsigned i=0;i<count;++i){
                int k;
                if(!id(i,k)){pieces.resize(begin);return false;}
                ++visited;
                if(k<0 || unsigned(k)>=limit)continue;
                const auto word=unsigned(k)>>6;
                const auto bit=U(1)<<(k&63);
                if(pieces.size()==begin || pieces.back().word!=word || (pieces.back().bits&bit))
                    pieces.push_back({word,bit});
                else pieces.back().bits|=bit;
            }
            defs.push_back({list,manager,limit,begin,unsigned(pieces.size()-begin)});
            index.insert(slot,definition,count,unsigned(defs.size()-1),1);
        }
        const auto& d=defs[slot.first];
        for(unsigned j=0;j<d.count;++j){
            auto p=pieces[d.first+j];
            U selected=p.bits&(p.word?mask(p.word):first_word);
            while(selected){
                auto key=p.word*64+std::countr_zero(selected);
                U v;
                if(!value(key,v))return false;
                result+=v;++present;
                selected&=selected-1;
            }
        }
        return true;
    }
};
} // namespace v3::needs::weights
