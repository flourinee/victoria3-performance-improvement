#pragma once
// Included only by the profiling DLL. No CUDA runtime or driver is loaded here.
#include <windows.h>
#include <atomic>
#include <cwchar>
#include "market_sample.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::cuda_market {
struct Capture {
    Header header;
    Sample samples[max_calls];
};
static_assert(sizeof(Capture) == sizeof(Header) + max_calls * sizeof(Sample));
inline std::atomic<Capture*> recording{};
inline std::atomic<unsigned> next{};

inline void begin_capture() noexcept {
    wchar_t opt[2]{}, path[32768]{};
    constexpr wchar_t suffix[] = L".market";
    if (GetEnvironmentVariableW(L"V3PERF_CUDA_CAPTURE", opt, 2) != 1 || opt[0] != L'1') return;
    const DWORD len = GetEnvironmentVariableW(L"V3PERF_TEST_TRACE", path, 32768);
    if (!len || len > 32768 - sizeof(suffix) / sizeof(wchar_t)) return;
    std::memcpy(path + len, suffix, sizeof(suffix));
    HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    HANDLE map = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, sizeof(Capture), nullptr);
    CloseHandle(file);
    if (!map) return;
    // The DLL lives until process exit. Windows releases the view with that process.
    auto* p = static_cast<Capture*>(MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, sizeof(Capture)));
    CloseHandle(map);
    if (!p) return;
    p->header = {magic, sizeof(Sample), max_calls, 0, 0};
    recording.store(p, std::memory_order_release);
}

inline void record(Capture* p, U generation, const unsigned char* mp, const Result& out,
                   const unsigned char* good, const unsigned char* need, const unsigned char* delta,
                   const unsigned char* orig, const unsigned char* state, const unsigned char* mgr,
                   I divisor) noexcept {
    if (!p || generation != session_reset::generation() || __atomic_load_n(mp, __ATOMIC_ACQUIRE)) return;
    Sample sample{};
    if (!snapshot(sample.input, good, need, delta, orig, state, mgr, divisor)) {
        __atomic_fetch_add(&p->header.skipped, 1, __ATOMIC_RELAXED);
        return;
    }
    if (generation != session_reset::generation() || __atomic_load_n(mp, __ATOMIC_ACQUIRE)) return;
    sample.expected = out;
    unsigned i = next.fetch_add(1, std::memory_order_relaxed);
    if (i >= max_calls) return;
    p->samples[i] = sample;
    if (__atomic_add_fetch(&p->header.completed, 1, __ATOMIC_ACQ_REL) == int(max_calls))
        recording.store(nullptr, std::memory_order_release);
}
} // namespace v3::cuda_market
