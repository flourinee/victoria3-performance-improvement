#pragma once

#include <atomic>
#include <bit>
#include <cstdint>

namespace v3::resident {
// Writers publish intent, never a pointer into a game page. An exchange
// closes one word of the journal. A racing mark goes to this pass or the
// next. The consumer must still validate the exact source before use.
// Ascending sparse traversal. A producer publishes from leaf to root, even
// on a duplicate: a consumer may already have claimed that subtree.
// Each exchange owns exactly the bits it observes. Concurrent marks are
// consumed here or make the path reachable again on the next drain.
template<unsigned Size,bool Leaf=(Size<=64)> struct Summary;
template<unsigned Size> struct Summary<Size,true> {
    void mark(unsigned) noexcept {}
    template<class F> void drain(F visit) noexcept {visit(0);}
};
template<unsigned Size> struct WriteSet {
    static_assert(Size>0);
    using Word=std::uint64_t;
    static constexpr unsigned count=(Size+63)/64;
    std::atomic<Word> pending[count]{};
    Summary<Size> summary;
    static_assert(std::atomic<Word>::is_always_lock_free);

    bool mark(unsigned row) noexcept {
        if(row>=Size)return false;
        const Word bit=Word{1}<<(row%64);
        const auto previous=pending[row/64].fetch_or(bit,std::memory_order_release);
        summary.mark(row/64);
        return !(previous&bit);
    }
    template<class Visit> unsigned drain(Visit visit) noexcept {
        unsigned rows=0;
        summary.drain([&](unsigned i){
            Word bits=pending[i].exchange(0,std::memory_order_acq_rel);
            while(bits){
                const unsigned row=i*64+std::countr_zero(bits);
                bits&=bits-1;
                visit(row);
                ++rows;
            }
        });
        return rows;
    }
};
template<unsigned Size> struct Summary<Size,false>:WriteSet<(Size+63)/64> {};
} // namespace v3::resident
