#pragma once
#include <cstdint>
#include <cstddef>
namespace v3::hot {
using U=std::uint64_t;
using I=std::int64_t;
struct Range {
    U epoch{},start{},cost{};
    unsigned first{},end{};
};
extern thread_local Range* scope;
bool profiling() noexcept;
void enter(Range&,U epoch,const void* range) noexcept;
void leave(Range&) noexcept;
bool prepare(unsigned char* image,unsigned option,unsigned device,bool copy) noexcept;
void start() noexcept;
void flush() noexcept;
void observe_begin(unsigned rows) noexcept;
void observe_end(unsigned rows) noexcept;
void profile_report(char*,int&,int) noexcept;
void sample(unsigned kind,const I* x,const I* y,unsigned rows,unsigned cols,U epoch) noexcept;
int error() noexcept;
bool ready() noexcept;
}
