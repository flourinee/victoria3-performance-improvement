#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>

namespace v3::scope_study {
using Byte = unsigned char;
using U = std::uint32_t;
using Tick = unsigned long long;

template<class T>
inline T read(const void* base, std::size_t pos) noexcept {
    T v;
    std::memcpy(&v,static_cast<const Byte*>(base)+pos,sizeof v);
    return v;
}

// Hash the same four bytes, including the generation of the node ID.
constexpr U hash32(U key) noexcept {
    U h = 0x811c9dc5;
    for (unsigned i=0; i<4; ++i) {
        h = (h ^ (key & 255)) * 0x1000193u;
        key >>= 8;
    }
    return h;
}

// Fast proof of membership, never a proof of absence. On collision or a
// nonstandard layout the native Robin Hood lookup still does all the work.
template<unsigned Stride, unsigned Tag, unsigned Key>
inline Byte* home(Byte* table, U id, U hash) noexcept {
    static_assert(Tag < Stride && Key+4 <= Stride);
    auto* data = read<Byte*>(table,8);
    const U mask = read<U>(table,0x14);
    if (!data || mask > 0xffffff || (mask & (mask+1))) return nullptr;
    auto* cell = data + std::size_t(hash & mask)*Stride;
    return cell[Tag] == 1 && read<U>(cell,Key) == id ? cell : nullptr;
}

struct Entry { Byte* type; Byte* strategy; };
enum class Match { absent, equal, different };
inline Match first_item(const Entry* items,U size,const Byte* type,const Byte* expected) noexcept {
    for (U i=0;i<size;++i)
        if (items[i].type==type)
            return items[i].strategy==expected ? Match::equal : Match::different;
    return Match::absent;
}

struct Handles {
    struct Cell { U id; const Byte* obj; };
    Cell cells[64];
    unsigned size = 0;
    unsigned calls = 0, repeats = 0, different = 0, excess = 0;
    void see(U id, const Byte* obj) noexcept {
        ++calls;
        for (unsigned i=0; i<size; ++i) {
            if (cells[i].id != id) continue;
            if (cells[i].obj == obj) ++repeats;
            else { ++different; cells[i].obj = obj; }
            return;
        }
        if (size == 64) ++excess;
        else cells[size++] = {id,obj};
    }
};

bool prepare(Byte* base, bool test);
std::size_t summary(char* out, std::size_t cap) noexcept;
void begin_prices(bool market, int count) noexcept;
void end_prices(bool market) noexcept;
} // namespace v3::scope_study
