#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace v3::post_study {
enum : unsigned { buckets = 1, modifiers = 2 };
inline unsigned enabled = 0; // Configured once, before hooks are enabled.
constexpr std::uintptr_t result_site = 0x165d028;

template<class T> inline T read(const unsigned char* p) noexcept {
    T result;
    std::memcpy(&result, p, sizeof(result));
    return result;
}

// The native iterator stops at mask + maximum probe distance + 1.
// Ignore unused storage. Any pending work must execute the whole native pass.
inline bool clean(const unsigned char* strategy, unsigned char role,
                  std::uintptr_t caller) noexcept {
    if (!strategy || role || caller != result_site) return false;
    auto* data = read<const unsigned char*>(strategy + 0xa8);
    const auto mask = read<std::int32_t>(strategy + 0xb4);
    if (!data || mask < 0 || mask > 262143 || (mask & (mask + 1))) return false;
    const auto end = data + std::size_t(mask + strategy[0xb8] + 1) * 256;
    for (; data != end; data += 256)
        if (data[4] && (data[0xe4] || data[0xe5])) return false;
    return true;
}

bool prepare(unsigned char* base, bool test);
std::size_t summary(char* buf, std::size_t cap) noexcept;
} // namespace v3::post_study
