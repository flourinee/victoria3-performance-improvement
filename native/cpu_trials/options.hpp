#pragma once
#include "../scheduling/features.hpp"
// The pinned author build exposes only the production player mask.
// Keep the additional word private to this isolated CPU experiment.
namespace v3::feature {
constexpr unsigned action_table=1, action_verify=4, region_filter=8;
constexpr bool valid_study(uint64_t mode,bool record,unsigned study){
    return mode==player && record && (study==9 || study==13);
}
}
