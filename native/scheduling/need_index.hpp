#pragma once
#include <cstdint>
#include <vector>

namespace v3::needs {
// Lifetime is one native temporary grouping. Full keys resolve collisions.
// No lookup result or pointer can outlive the state invocation.
struct WeightIndex {
    struct Entry {const void* group{};unsigned level{},first{},count{};};
    std::vector<Entry> entries;
    unsigned used{};
    static unsigned hash(const void* key,unsigned level){
        auto x=std::uintptr_t(key)>>3;
        return unsigned(x^(x>>19)) + level*0x9e3779b9u;
    }
    Entry& find(const void* key,unsigned level){
        auto mask=entries.size()-1;
        auto j=hash(key,level)&mask;
        while(entries[j].group && (entries[j].group!=key || entries[j].level!=level))j=(j+1)&mask;
        return entries[j];
    }
    Entry& lookup(const void* key,unsigned level){
        if(2ull*used>=entries.size()){
            std::vector<Entry> fresh(entries.empty()?16:2*entries.size());
            fresh.swap(entries);
            for(auto& e:fresh)if(e.group)find(e.group,e.level)=e;
        }
        return find(key,level);
    }
    void insert(Entry& e,const void* key,unsigned level,unsigned first,unsigned n){
        e={key,level,first,n};++used;
    }
};
struct Production {
    std::uint64_t groups{},levels{},source_terms{},alternatives{},group_ns{},level_ns{},
                  table_hits{},table_misses{},copied{},direct{},fallback{},repeat_terms{},repeat_edges{},untracked{};
};
} // namespace v3::needs
