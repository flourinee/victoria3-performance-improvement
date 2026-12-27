#pragma once

#include <cuda_runtime.h>
#include "market_batch.hpp"
#include <stdexcept>

namespace v3::cuda_market {
inline void check(cudaError_t code) {
    if (code != cudaSuccess) throw std::runtime_error(cudaGetErrorString(code));
}

template<class T> struct Buffer {
    T* ptr = nullptr;
    bool pinned;
    explicit Buffer(size_t n, bool host = false) : pinned(host) {
        check(host ? cudaMallocHost(&ptr, sizeof(T)*n) : cudaMalloc(&ptr, sizeof(T)*n));
    }
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer() { if (pinned) cudaFreeHost(ptr); else cudaFree(ptr); }
};

static __global__ void compute(const Request* input, Result* output, unsigned count) {
    const unsigned i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < count) output[i] = evaluate(input[i]);
}

// A what-if batch changes the first substitute's order, keeping all other
// numerical inputs resident. The stream orders updates and evaluation.
static __global__ void reprice(Request* input, const I* delta, Result* output, unsigned count) {
    const unsigned i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < count) {
        input[i].rows[0].delta = delta[i];
        output[i] = evaluate(input[i]);
    }
}

// One stream and one owner. Validate Request records on the host before upload.
// Keep pinned input alive until sync/download. update() replaces the delta of
// row zero per request; upload() replaces the entire batch. Discard the batch
// after a CUDA error, never consume stale outputs.
struct DeviceBatch {
    Buffer<Request> input;
    Buffer<Result> output;
    Buffer<I> delta;
    cudaStream_t stream{};
    unsigned capacity, loaded = 0, computed = 0;
    void require(unsigned n) const {
        if (!n || n > loaded) throw std::invalid_argument("request range is not resident");
    }
    explicit DeviceBatch(unsigned capacity) : input(capacity), output(capacity), delta(capacity), capacity(capacity) {
        check(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking));
    }
    ~DeviceBatch() { cudaStreamDestroy(stream); }
    void upload(const Request* host, unsigned n) {
        if (!host || !n || n > capacity) throw std::invalid_argument("invalid batch size");
        loaded = computed = 0;
        check(cudaMemcpyAsync(input.ptr, host, n*sizeof(Request), cudaMemcpyHostToDevice, stream));
        loaded = n;
    }
    void run(unsigned n) {
        require(n);
        compute<<<(n+127)/128,128,0,stream>>>(input.ptr,output.ptr,n);
        check(cudaGetLastError());
        computed = n;
    }
    void update(const I* host, unsigned n) {
        require(n);
        check(cudaMemcpyAsync(delta.ptr, host, n*sizeof(I), cudaMemcpyHostToDevice, stream));
        reprice<<<(n+127)/128,128,0,stream>>>(input.ptr,delta.ptr,output.ptr,n);
        check(cudaGetLastError());
        computed = n;
    }
    void download(Result* host, unsigned n) {
        require(n);
        if (n > computed) throw std::invalid_argument("uncomputed result range");
        check(cudaMemcpyAsync(host, output.ptr, n*sizeof(Result), cudaMemcpyDeviceToHost, stream));
        sync();
    }
    void sync() { check(cudaStreamSynchronize(stream)); }
};

} // namespace v3::cuda_market
