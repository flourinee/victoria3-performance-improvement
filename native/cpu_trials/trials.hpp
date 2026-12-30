#pragma once
#include <cstdint>
namespace v3::cpu_trials {
bool prepare(unsigned char*,std::uint64_t,bool) noexcept;
void report() noexcept;
}
