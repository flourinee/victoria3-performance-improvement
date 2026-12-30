#pragma once
#include <atomic>
#include <cstdint>

namespace v3::phase {
// A request must fit both arenas or it must consume nothing. Only reset
// after every producer and reader of the preceding phase has retired.
struct Reservation {
    std::atomic<std::uint64_t> cursor{};
    bool take(unsigned n,unsigned m,unsigned nr,unsigned ni,unsigned& row,unsigned& item) noexcept {
        auto prev=cursor.load(std::memory_order_relaxed);
        for(;;){
            const auto r=unsigned(prev),i=unsigned(prev>>32);
            if(r>nr || n>nr-r || i>ni || m>ni-i)return false;
            const auto next=(std::uint64_t(i+m)<<32)|(r+n);
            if(cursor.compare_exchange_weak(prev,next,std::memory_order_relaxed)){
                row=r;item=i;return true;
            }
        }
    }
    unsigned used()const noexcept{return unsigned(cursor.load());}
    void reset() noexcept {cursor.store(0);}
};
}
