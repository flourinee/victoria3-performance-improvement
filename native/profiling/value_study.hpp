#pragma once
#include <cstdint>
#include <cstdio>
namespace v3::value_study {
enum Stage : unsigned { Prepare, Clone, Scale, MapReads, Before, After, Delta, Init, Quote, Adjust, Finish, Tail, Count };
struct Scope {
    explicit Scope(bool measure);
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    Scope* previous{};
    unsigned long long times[Count]{}, mark{}, ready{}, first{};
    unsigned hits[Count]{}, width{};
    Stage current{Prepare};
    bool selected{};
};
bool prepare(unsigned char* base);
void report(FILE*, bool done);
void enter(bool window);
void leave();
void switch_stage(Stage);
std::uint64_t query_begin();
void trade(const void*,const void*,std::int64_t,bool hit,std::uint64_t start);
void treaty(bool hit,std::uint64_t start);
void potential_begin(const void* state,const void* good);
void potential_end(std::int64_t* answer,std::int64_t* dest);
void potential_gate(bool allowed);
}
