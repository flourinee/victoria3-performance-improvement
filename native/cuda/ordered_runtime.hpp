#pragma once
#include <cstdint>
#include <cstddef>
namespace v3::upstream {
bool prepare(unsigned char*,bool) noexcept;
void start() noexcept;
void report() noexcept;
}
namespace v3::cuda_market::ordered {
bool prepare(unsigned char* base,bool selected) noexcept;
void start() noexcept;
void report() noexcept;
std::size_t summary(char* buf,std::size_t cap) noexcept;
}
