#pragma once
#include "census.hpp"
namespace v3::dual {
struct Registers {U rax,rcx,rdx,r8,r9,r10,r11,rbx,rbp,rsi,rdi,r12,r13,r14,r15,sp;};
}
namespace v3::census {
bool prepare(unsigned char*,unsigned,unsigned,unsigned,bool) noexcept;
void start() noexcept;
int boundary(unsigned,dual::Registers&,unsigned) noexcept;
void report(void*) noexcept;
}
