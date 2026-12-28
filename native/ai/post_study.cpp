#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include "post_study.hpp"

namespace v3::post_study {
namespace {
unsigned char* image{};
using Pass = void (WINAPI*)(unsigned char*);
Pass original{};
std::atomic<unsigned long long> empty{}, delegated{};

void WINAPI on_buckets(unsigned char* ai) {
    const auto caller = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0))
                      - reinterpret_cast<std::uintptr_t>(image);
    if (clean(ai, __atomic_load_n(image + 0x5c9d578, __ATOMIC_ACQUIRE), caller)) {
        empty.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    delegated.fetch_add(1, std::memory_order_relaxed);
    original(ai);
}

template<std::size_t N>
bool matches(unsigned char* base, std::size_t offset, const char (&bytes)[N]) noexcept {
    return !std::memcmp(base + offset, bytes, N-1);
}
}

bool prepare(unsigned char* base, bool test) {
    wchar_t option[4]{};
    if (!test || GetEnvironmentVariableW(L"V3PERF_POST_STUDY", option, 4) != 1 ||
        option[0] < L'1' || option[0] > L'3') return true;
    enabled = unsigned(option[0] - L'0');
    if (!(enabled & buckets)) return true;
    if (!base ||
        !matches(base, 0x165d018, "\x48\x8b\xcf\xe8\x20\xf3\x01\x00\x48\x8b\xcf\xe8\x18\xf5\x01\x00\x48\x8d\x54\x24\x58\x48\x8b\xcf") ||
        !matches(base, 0x167c540, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57") ||
        !matches(base, 0x167c58e, "\x48\x8b\x97\xa8\x00\x00\x00\x48\x8b\xda\x80\x7a\x04\x00\x75\x0f\x66\x90\x48\x81\xc3\x00\x01\x00") ||
        !matches(base, 0x167c5e2, "\x4c\x8d\x7b\x10\x45\x38\xaf\xd4\x00\x00\x00\x0f\x84\xb0\x00\x00\x00\x8b\x45\x38\x3b\xf0\x0f\x85") ||
        !matches(base, 0x167c6a3, "\x44\x38\xab\xe5\x00\x00\x00\x0f\x84\xb3\x00\x00\x00\x8b\x44\x24\x38\x44\x3b\xf0\x0f\x85\x8a\x00"))
        return false;
    image = base;
    return MH_CreateHook(base + 0x167c540, reinterpret_cast<void*>(on_buckets),
                         reinterpret_cast<void**>(&original)) == MH_OK;
}

std::size_t summary(char* buf, std::size_t cap) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(buf, cap, "[post_study] mask=%u empty=%llu delegated=%llu\n",
        enabled, empty.load(), delegated.load());
    return n > 0 && std::size_t(n) < cap ? std::size_t(n) : 0;
}
} // namespace v3::post_study
