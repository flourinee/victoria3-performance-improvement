#pragma once
#include <cstdint>
namespace v3::dual {
bool prepare(unsigned char*,unsigned mode,unsigned mask,unsigned device,bool copy) noexcept;
void start() noexcept;
void report(void* handle) noexcept;
}
