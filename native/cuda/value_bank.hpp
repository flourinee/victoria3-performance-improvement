#pragma once
#include "value_pages.hpp"
#include <cstring>

namespace v3::value_study {
// The host retains exact snapshots. A hit must match the entire typed basis,
// including the owning handle and routing key. No cell can be re-used for
// another image while its wave is being built.
struct Bank {
    struct Cell { Basis value{}; unsigned last{}; };
    Cell cells[slots]{};
    Good defs[goods]{};
    unsigned used[goods]{}, serial{}, writes{};
    U retained[Kinds]{}, repeated[Kinds]{}, accepted[Kinds]{};
    bool refresh{};

    void begin() { ++serial; writes=0; refresh=false; }

    bool add(const Row& r, Job& j, Patch* changes) {
        auto& b=r.base;
        if (!serial || b.kind>=Kinds || b.good>=goods || b.good!=r.definition.id) return false;
        auto& mask=used[b.good];
        if (mask && std::memcmp(&defs[b.good],&r.definition,sizeof(Good))) return false;
        if (!mask) { defs[b.good]=r.definition; refresh=true; }
        mask|=1u<<b.kind;
        unsigned hash=(b.owner*2654435761u)^(b.good*11939u)^(b.kind*747796405u)^b.route;
        unsigned free=slots, i=0;
        for (;i<slots;++i) {
            const unsigned slot=(hash+i)&(slots-1);
            auto& c=cells[slot];
            if (c.last && !std::memcmp(&c.value,&b,sizeof(Basis))) {
                if(c.last==serial) ++repeated[b.kind]; else ++retained[b.kind];
                c.last=serial;
                j={r.delta,slot,b.good};
                ++accepted[b.kind];
                return true;
            }
            if(c.last!=serial && free==slots) free=slot;
            if(free<slots && i>=7) break;
        }
        if(free==slots || writes==batch) return false;
        cells[free]={b,serial};
        changes[writes++]={b,free,0};
        j={r.delta,free,b.good};
        ++accepted[b.kind];
        return true;
    }
};
} // namespace v3::value_study
