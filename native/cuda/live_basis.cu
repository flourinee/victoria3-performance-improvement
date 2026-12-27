#include "live_basis.hpp"
using namespace v3::cuda_market::live;

extern "C" __global__ void prepare_market(const Key* input, Basis* output, unsigned n) {
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if(i<n)output[i].prepare(input[i]);
}
