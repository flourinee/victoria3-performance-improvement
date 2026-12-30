#pragma once
#include <cstdint>
#include <cstring>
#include <cstddef>
namespace v3::hot {
constexpr bool empty_source(unsigned count,std::uintptr_t return_rva,bool live){
    return live && count==0 && return_rva==0x2b4434e;
}
// Only immutable definition data. Keys never authorize reuse without a full
// comparison. Output rows retain definition order, including repeated rows.
struct Index {
    static constexpr unsigned defs=128,stances=32;
    using Key=std::uintptr_t;
    struct Entry { Key object;unsigned size;Key keys[stances]; };
    Entry entries[defs]{};
    Key ids[stances]{}, rows[stances][defs]{};
    unsigned sizes[stances]{},count{},used{};
    std::uint64_t epoch{};
    template<class Fetch>
    bool assign(unsigned n,std::uint64_t generation,Fetch get){
        if(!n || n>defs || !generation)return false;
        epoch=0; count=n;used=0;
        for(unsigned i=0;i<n;i++){
            auto& e=entries[i];
            if(!get(i,e) || !e.object || e.size>stances)return false;
            unsigned seen=0;
            for(unsigned j=0;j<e.size;j++){
                auto k=e.keys[j];
                unsigned b=0;
                while(b<used && ids[b]!=k)++b;
                if(b==used){
                    if(used==stances || !k)return false;
                    ids[b]=k;sizes[b]=0;++used;
                }
                if(!(seen&(1u<<b)))rows[b][sizes[b]++]=e.object;
                seen|=1u<<b;
            }
        }
        epoch=generation;return true;
    }
    template<class Fetch>
    bool same(unsigned n,std::uint64_t generation,Fetch get)const{
        if(!epoch || epoch!=generation || n!=count)return false;
        for(unsigned i=0;i<n;++i){
            Entry e;
            auto& item=entries[i];
            if(!get(i,e) || item.object!=e.object || item.size!=e.size ||
               std::memcmp(item.keys,e.keys,e.size*sizeof(Key)))return false;
        }
        return true;
    }
    const Key* list(Key id,unsigned& n)const{
        for(unsigned i=0;i<used;i++)if(ids[i]==id){n=sizes[i];return rows[i];}
        n=0;return nullptr;
    }
};

struct Source {
    static constexpr unsigned max_keys=96;
    struct Item {std::int64_t value;unsigned key;};
    Item items[max_keys];
    unsigned count;
    std::uint64_t epoch;
    std::uintptr_t address;
    bool same(const Source& other)const{
        if(!epoch || other.epoch!=epoch || address!=other.address || count!=other.count)return false;
        for(unsigned i=0;i<count;i++)
            if(items[i].key!=other.items[i].key || items[i].value!=other.items[i].value)return false;
        return true;
    }
};
}
