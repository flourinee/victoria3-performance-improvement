#pragma once
#include "census_runtime.hpp"
#include "need_columns.hpp"

namespace v3::needs {
constexpr unsigned weight_check=47,weight_cpu=48;
int weight_boundary(dual::Registers&,unsigned) noexcept;
bool prepare(unsigned char*,unsigned,unsigned,unsigned,bool) noexcept;
void start() noexcept;
int boundary(dual::Registers&) noexcept;
void report(void*) noexcept;
}
