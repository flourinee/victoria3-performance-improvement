#pragma once
#include "census_runtime.hpp"
#include "phase_columns.hpp"
#include "demand_delta.hpp"
#include "need_index.hpp"
namespace v3::phase {
bool prepare(unsigned char*,unsigned,unsigned) noexcept;
void start() noexcept;
void report(void*) noexcept;
bool active() noexcept;
void observed(unsigned,unsigned,U,const needs::delta::Counts&,U,bool) noexcept;
void verified(bool,bool,U) noexcept;
void began(U) noexcept;
void collected(U) noexcept;
void allocation_failed() noexcept;
void weights(const needs::Production&) noexcept;
bool submit(unsigned char*,unsigned char*,unsigned,const needs::delta::Frame&) noexcept;
int boundary(unsigned,dual::Registers&,unsigned) noexcept;
bool action(unsigned,const void*,void*) noexcept;
}
