#include "post_study.hpp"
#include <array>
#include <cassert>

int main() {
    using namespace v3::post_study;
    std::array<unsigned char, 256> ai{};
    std::array<unsigned char, 256 * 11> slots{};
    auto* p = slots.data();
    std::memcpy(ai.data()+0xa8, &p, sizeof(p));
    ai[0xb4] = 7;
    ai[0xb8] = 2;
    assert(!clean(nullptr, 0, result_site));
    assert(!clean(ai.data(), 1, result_site));
    assert(!clean(ai.data(), 0, result_site-1));
    // End sentinel is not a data row.
    slots[256*10+4] = slots[256*10+0xe4] = 1;
    for (unsigned i = 0; i < 10; ++i) {
        auto* row = p + i*256;
        for (unsigned bits = 0; bits < 8; ++bits) {
            row[4] = bits & 1;
            row[0xe4] = bits & 2;
            row[0xe5] = bits & 4;
            assert(clean(ai.data(), 0, result_site) == (!(bits & 1) || !(bits & 6)));
        }
        row[0xe4] = row[0xe5] = 0;
    }
    ai[0xb4] = 6;
    assert(!clean(ai.data(), 0, result_site));
}
