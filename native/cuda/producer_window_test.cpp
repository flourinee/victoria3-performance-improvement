#include "producer_window.hpp"
#include <cassert>

int main() {
    using namespace v3::producer_window;
    alignas(8) Byte map[0x50]{}, other[0x50]{};
    I data[128]{};
    using v3::market_delta_fast::store_pod;
    Probe p;
    assert(!p.publish(nullptr,0,true));
    assert(p.publish(map,1,true) && p.sample.matches(map));
    assert(!p.consume(map,2,Probe::produced));
    assert(!p.consume(map,1,Probe::produced));
    store_pod<U>(map+0x28, U(1)<<63);
    assert(!p.publish(map,1,true));
    store_pod<I*>(map+8,data);
    store_pod<int>(map+0x14,127);
    assert(!p.publish(map,1,true));
    store_pod<int>(map+0x14,128);
    data[127]=-5000;
    assert(p.publish(map,1,true));
    data[34]=42; // inactive rows do not contribute
    assert(p.sample.matches(map));
    assert(!p.consume(other,1,Probe::produced));
    assert(p.publish(map,2,true) && p.consume(map,2,Probe::produced));
    assert(p.consume(map,2,Probe::priced) && !p.consume(map,2,Probe::priced));
    ++data[127];
    assert(!p.sample.matches(map));
    assert(p.publish(map,2,true));
    store_pod<U>(map+0x28,0);
    assert(!p.sample.matches(map));
    assert(!p.publish(map,3,false,65537));
    assert(p.publish(map,3,true,0) && !p.consume(map,3,Probe::produced));
    assert(p.publish(map,3,true,3));
    assert(p.consume(map,3,Probe::produced));
    assert(p.consume(map,3,Probe::priced));
    // The next price is valid even when the previous candidate skipped market.
    assert(p.consume(map,3,Probe::produced));
    assert(p.consume(map,3,Probe::produced));
    assert(p.consume(map,3,Probe::priced));
    assert(!p.consume(map,3,Probe::produced));
    assert(p.publish(map,3,false) && !p.consume(map,3,Probe::priced));
}
