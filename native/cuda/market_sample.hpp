#pragma once
#include "../economy/market_delta_fast.hpp"
#include <type_traits>

namespace v3::cuda_market {
namespace market = v3::market_delta_fast;
using I = std::int64_t;
using U = std::uint64_t;
using Result = market::NeedDeltaOut;
constexpr unsigned max_rows = 16;
constexpr unsigned max_calls = 65536;
constexpr U magic = 0x0131444352335655ULL; // versioned little-endian, Win64

// Serialized records never contain native pointers, identifiers or padding bytes.
struct Row {
    I original, state, delta, weight, minimum, maximum;
    std::int16_t price;
    std::uint16_t target;
    std::uint32_t reserved;
};
struct Request {
    I divisor;
    std::uint32_t count, reserved;
    Row rows[max_rows];
};
struct Sample { Request input; Result expected; };
struct Header {
    U format;
    std::uint32_t stride, capacity;
    std::int32_t completed, skipped;
};
static_assert(sizeof(Header) == 24 && sizeof(Row) == 56 && sizeof(Request) == 912);
static_assert(sizeof(Sample) == 960 && std::is_trivially_copyable_v<Sample>);

inline bool valid(const Request& r) noexcept {
    if (r.count == 0 || r.count > max_rows || r.reserved) return false;
    for (unsigned j = 0; j < r.count; ++j)
        if (r.rows[j].target > 1 || r.rows[j].reserved) return false;
    return true;
}

// Copy exactly the fields consumed by the scalar calculation. Invoke in
// the same native read scope; no callback retains any native address.
template<class Sink>
inline bool read_rows(Sink& dst, const unsigned char* good, const unsigned char* need,
                     const unsigned char* delta, const unsigned char* orig,
                     const unsigned char* state, const unsigned char* mgr, I divisor) noexcept {
    using namespace market;
    if (!good || !need || !delta || !orig || !state || !mgr) return false;
    const auto n = load_pod<int>(need + 0x4c);
    const auto goods = load_pod<int>(mgr + 0x8c);
    if (n <= 0 || unsigned(n) > max_rows || goods < 0 || goods > kMaxGoodsBitsetBits ||
        load_pod<int>(mgr + 0xf08) || load_pod<int>(delta + 0x3c)) return false;
    const auto* entries = load_pod<const unsigned char*>(need + 0x40);
    MapView o{}, s{}, d{};
    if (!entries || !load_map_view(orig, o) || !load_map_view(state, s) ||
        !load_map_view(delta, d)) return false;
    dst.begin(divisor, unsigned(n));
    for (int j = 0; j < n; ++j) {
        const auto* e = entries + j * 0x28;
        const auto* sub = load_pod<const unsigned char*>(e + 0x20);
        if (!sub) return false;
        Row r{};
        const int g = load_pod<int>(sub + 0x10);
        if (g >= 0 && g < goods) {
            r.original = o.get_checked(g);
            r.state = s.get_checked(g);
            r.delta = d.get_checked(g);
        }
        r.weight = load_pod<I>(e + 0x18);
        r.minimum = load_pod<I>(e + 0x10);
        r.maximum = load_pod<I>(e + 0x08);
        r.price = load_pod<std::int16_t>(sub + 0x44);
        r.target = sub == good;
        dst.put(unsigned(j),r);
    }
    return true;
}

inline bool snapshot(Request& dst, const unsigned char* good, const unsigned char* need,
                     const unsigned char* delta, const unsigned char* orig,
                     const unsigned char* state, const unsigned char* mgr, I divisor) noexcept {
    struct Sink {
        Request& out;
        void begin(I div,unsigned count) noexcept {
            out={};
            out.divisor=div;
            out.count=count;
        }
        void put(unsigned j,const Row& r) noexcept { out.rows[j]=r; }
    } sink{dst};
    return read_rows(sink,good,need,delta,orig,state,mgr,divisor);
}
} // namespace v3::cuda_market
