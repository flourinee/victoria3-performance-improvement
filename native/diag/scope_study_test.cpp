#include "scope_study.hpp"
#include <cassert>
#include <initializer_list>

using namespace v3::scope_study;
int main() {
    Byte map[48]{}, data[8*56]{}, other[4]{};
    Byte* p=data;
    std::memcpy(map+8,&p,sizeof p);
    map[0x14]=7;
    for (U key=0;key<200000;++key) {
        const U h=hash32(key);
        const auto* bytes=reinterpret_cast<const Byte*>(&key);
        U check=2166136261u;
        for(unsigned i=0;i<4;i++) check=(check ^ bytes[i])*16777619;
        assert(h==check);
        for (unsigned stride:{8u,56u}) {
            auto* cell=data+stride*(h&7);
            const unsigned tag=stride==8?0:4, offset=stride==8?4:8;
            auto lookup=[&](U id){return stride==8 ? home<8,0,4>(map,id,h) : home<56,4,8>(map,id,h);};
            std::memcpy(cell+offset,&key,4);
            for (int state:{0,1,2,255}) {
                cell[tag]=Byte(state);
                assert(lookup(key)==(state==1?cell:nullptr));
                assert(!lookup(key^0x01000000u));
            }
        }
    }
    Entry entries[]={{map,data},{map,other},{other,map}};
    assert(first_item(entries,0,map,data)==Match::absent);
    assert(first_item(entries,3,map,data)==Match::equal);
    assert(first_item(entries,3,map,other)==Match::different); // first duplicate wins
    assert(first_item(entries,3,other,map)==Match::equal);
    assert(first_item(entries,3,data,map)==Match::absent);
    Handles seen;
    for (U i=0;i<64;i++) {
        seen.see(i,data);
        seen.see(i,data);
    }
    seen.see(2,other);
    seen.see(65,data);
    assert(seen.calls==130 && seen.size==64 && seen.repeats==64 && seen.different==1 && seen.excess==1);
}
