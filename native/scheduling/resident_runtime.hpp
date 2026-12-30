#pragma once
#include "census_runtime.hpp"
#include "resident_columns.hpp"
namespace v3::resident {
bool prepare(unsigned char*,unsigned,unsigned,unsigned,bool) noexcept;
void start() noexcept;
int boundary(unsigned,dual::Registers&,unsigned) noexcept;
void report(void*) noexcept;
}
