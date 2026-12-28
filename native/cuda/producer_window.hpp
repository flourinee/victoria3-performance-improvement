#pragma once
#include "../economy/market_delta_fast.hpp"
#include <bit>
#include <cstdint>

namespace v3::producer_window {
using Byte = unsigned char;
using U = std::uint64_t;
using I = std::int64_t;

// The caller owns these maps. Only compare the identity token and copied
// active values later. Never follow a saved pointer after the borrowed call.
struct Snapshot {
    U words[2]{};
    I values[128]{};
    bool capture(const Byte* map) noexcept {
        market_delta_fast::MapView view{};
        if (!market_delta_fast::load_map_view(map, view)) return false;
        words[0] = view.bits0;
        words[1] = view.bits1;
        for (int i = 0; i < 2; ++i)
            for (U bits = words[i]; bits; bits &= bits - 1) {
                const int g = 64*i + std::countr_zero(bits);
                values[g] = view.arr[g];
            }
        return true;
    }
    bool matches(const Byte* map) const noexcept {
        market_delta_fast::MapView view{};
        if (!market_delta_fast::load_map_view(map, view) ||
            view.bits0 != words[0] || view.bits1 != words[1]) return false;
        for (int i = 0; i < 2; ++i)
            for (U bits = words[i]; bits; bits &= bits - 1) {
                const int g = 64*i + std::countr_zero(bits);
                if (values[g] != view.arr[g]) return false;
            }
        return true;
    }
};

struct Probe {
    enum Stage { idle, produced, priced } stage{};
    std::uintptr_t key{};
    U epoch{};
    I ready{};
    Snapshot sample{};
    bool publish(const Byte* map, U generation, bool check) noexcept {
        stage = idle;
        if (!map || (check && !sample.capture(map))) return false;
        key = reinterpret_cast<std::uintptr_t>(map);
        epoch = generation;
        stage = produced;
        return true;
    }
    bool consume(const Byte* map, U generation, Stage expected) noexcept {
        const bool ok = stage == expected && generation == epoch &&
                        reinterpret_cast<std::uintptr_t>(map) == key;
        stage = ok && expected == produced ? priced : idle;
        return ok;
    }
};

bool prepare(Byte* base, bool test);
std::size_t summary(char* buf, std::size_t cap) noexcept;
void leaf(const Byte* delta) noexcept;
} // namespace v3::producer_window
