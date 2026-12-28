// Optional CUDA shadow evaluation of independent market snapshots.
// No game imports, native pointers or simulator writes.
#include "valuation_sweep.cuh"
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <omp.h>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {
using namespace v3::cuda_market;
using Clock = std::chrono::steady_clock;

void cpu_batch(const Request* in, Result* out, int n, int threads) {
    if (n < 128 || threads == 1) {
        for (int i = 0; i < n; i++) out[i] = evaluate(in[i]);
        return;
    }
    #pragma omp parallel for schedule(static) num_threads(threads)
    for (int i = 0; i < n; i++) out[i] = evaluate(in[i]);
}

void verify(const Result* got, const Result* expected, unsigned n, const char* name) {
    for (unsigned i=0; i<n; ++i) {
        if (std::memcmp(got+i, expected+i, sizeof(Result)))
            throw std::runtime_error(std::string(name) + " mismatch at request " + std::to_string(i));
    }
}

unsigned read_capture(const std::filesystem::path& path, Request* requests, Result* expected) {
    std::ifstream in(path,std::ios::binary);
    Header h{};
    if (!in.read(reinterpret_cast<char*>(&h),sizeof(h)) || h.format!=magic ||
        h.stride!=sizeof(Sample) || h.capacity!=max_calls || h.completed<=0 ||
        h.completed>int(max_calls) || h.skipped<0 ||
        std::filesystem::file_size(path)!=sizeof(Header)+max_calls*sizeof(Sample))
        throw std::runtime_error("invalid, empty or truncated market capture");
    for (int i=0;i<h.completed;i++) {
        Sample s{};
        if (!in.read(reinterpret_cast<char*>(&s),sizeof(s)) || !valid(s.input))
            throw std::runtime_error("corrupt market record " + std::to_string(i));
        requests[i]=s.input;
        expected[i]=s.expected;
    }
    std::printf("capture=%d skipped=%d\n",h.completed,h.skipped);
    return unsigned(h.completed);
}

// Synthetic inputs cover variable row counts, repeated targets, zero divisor,
// signed wrap, changed denominators and negative prices. The repository's
// market_delta_fast_test compares the host evaluator to its native oracle.
unsigned generate(Request* r, Result* expected) {
    std::mt19937_64 rng(1894);
    for(unsigned i=0;i<max_calls;++i) {
        auto& q=r[i];
        q={};
        q.count=i%max_rows+1;
        q.divisor=i%19 ? 130001 : 0;
        for(unsigned j=0;j<q.count;j++) {
            auto& e=q.rows[j];
            e.original=I(rng()%1000000);
            e.state=I(rng()%800000);
            e.delta=j==i%q.count ? I(rng()%200000)-100000 : 0;
            e.weight=100000+I(rng()%3000000);
            e.minimum=1000;e.maximum=85000;
            e.price=static_cast<short>(1+rng()%120);
            e.target=j%5==0;
            if (i%7==0) {
                e.original=I(rng());e.state=I(rng());e.delta=I(rng());
                e.weight=I(rng());e.price=static_cast<short>(rng());
            }
        }
        expected[i]=evaluate(q);
    }
    return max_calls;
}

template<typename F> double elapsed(F action) {
    auto start=Clock::now();
    action();
    return std::chrono::duration<double,std::micro>(Clock::now()-start).count();
}

void bench(DeviceBatch& gpu, const Request* in, Result* out, const Result* expected,
           unsigned n, int threads) {
    auto cpu = [&]{cpu_batch(in,out,n,threads);};
    auto device = [&]{gpu.run(n);gpu.sync();};
    auto cached = [&]{gpu.run(n);gpu.download(out,n);};
    auto trip = [&]{gpu.upload(in,n);cached();};
    cpu();verify(out,expected,n,"CPU");
    trip();verify(out,expected,n,"CUDA");
    std::array<std::array<double,15>,4> times{};
    for (int i=0;i<15;i++) {
        for(int j=0;j<4;j++) {
            int k=(i+j)%4;
            switch (k) {
                case 0: times[k][i]=elapsed(cpu);break;
                case 1: times[k][i]=elapsed(device);break;
                case 2: times[k][i]=elapsed(cached);break;
                case 3: times[k][i]=elapsed(trip);break;
            }
        }
    }
    trip();verify(out,expected,n,"CUDA repeated");
    for(auto& row:times)std::sort(row.begin(),row.end());
    std::printf("%u,%.3f,%.3f,%.3f,%.3f,0\n",n,times[0][7],times[1][7],times[2][7],times[3][7]);
}

// Preserve every output position. string_view equality resolves collisions with
// a byte comparison. Inactive rows are excluded and no state survives a batch.
void deduplicate(DeviceBatch& gpu, const Request* in, Result* out, const Result* expected,
                 unsigned n, int threads) {
    Buffer<Request> unique(n,true);
    Buffer<Result> values(n,true);
    std::vector<unsigned> ids(n);
    auto build = [&]() {
        std::unordered_map<std::string_view,unsigned> table;
        table.reserve(n);
        unsigned count=0;
        for(unsigned i=0;i<n;i++) {
            std::string_view key(reinterpret_cast<const char*>(in+i),
                                 offsetof(Request,rows)+in[i].count*sizeof(Row));
            auto [it,inserted]=table.try_emplace(key,count);
            if (inserted) unique.ptr[count++]=in[i];
            ids[i]=it->second;
        }
        return count;
    };
    const unsigned k=build();
    auto expand=[&](){
        for(unsigned i=0;i<n;i++) out[i]=values.ptr[ids[i]];
    };
    auto cpu=[&](){cpu_batch(unique.ptr,values.ptr,k,threads);expand();};
    auto device=[&](){gpu.run(k);gpu.download(values.ptr,k);expand();};
    auto trip=[&](){gpu.upload(unique.ptr,k);device();};
    cpu();verify(out,expected,n,"CPU unique");
    trip();verify(out,expected,n,"CUDA unique");
    std::array<std::array<double,9>,4> t{};
    for (int i=0;i<9;i++) {
        t[0][i]=elapsed([&](){ if(build()!=k)throw std::runtime_error("unstable dictionary"); });
        t[1][i]=elapsed(cpu);
        t[2][i]=elapsed(device);
        t[3][i]=elapsed(trip);
        verify(out,expected,n,"CUDA unique expansion");
    }
    for(auto& row:t)std::sort(row.begin(),row.end());
    std::printf("unique=%u index_us=%.3f cpu_expand_us=%.3f resident_expand_us=%.3f trip_expand_us=%.3f\n",
                k,t[0][4],t[1][4],t[2][4],t[3][4]);
}

void cpu_scenario(Request* base,const I* delta,Result* out,int n,int threads) {
    #pragma omp parallel for schedule(static) num_threads(threads)
    for(int i=0;i<n;i++){
        base[i].rows[0].delta=delta[i];
        out[i]=evaluate(base[i]);
    }
}

// Alternate real deltas and a counterfactual +1.00000 change. Each batch
// uploads 8 bytes and returns 48 bytes per job, including synchronization.
// This measures an independently schedulable batch, never a scalar game call.
void scenarios(DeviceBatch& gpu,const Request* in,Result* out,const Result* expected,
               unsigned n,int threads) {
    Buffer<I> changes(2*n,true);
    std::vector<Request> base(in,in+n);
    std::vector<Result> oracle(n);
    for(unsigned i=0;i<n;i++){
        changes.ptr[i]=in[i].rows[0].delta;
        changes.ptr[n+i]=I(U(changes.ptr[i])+100000);
        base[i].rows[0].delta=changes.ptr[n+i];
        oracle[i]=evaluate(base[i]);
    }
    gpu.upload(in,n);
    gpu.sync();
    std::array<double,16> cpu{},device{};
    for(unsigned pass=0;pass<18;pass++){
        const bool changed=(pass%2)==0;
        const I* d=changes.ptr+(changed?n:0);
        const Result* ref=changed?oracle.data():expected;
        double a=elapsed([&](){cpu_scenario(base.data(),d,out,int(n),threads);});
        verify(out,ref,n,"CPU scenario");
        double b=elapsed([&](){gpu.update(d,n);gpu.download(out,n);});
        verify(out,ref,n,"CUDA scenario");
        if(pass>=2){cpu[pass-2]=a;device[pass-2]=b;}
    }
    std::sort(cpu.begin(),cpu.end());std::sort(device.begin(),device.end());
    std::printf("scenario=%u cpu_update_us=%.3f gpu_update_trip_us=%.3f mismatches=0\n",
                n,(cpu[7]+cpu[8])/2,(device[7]+device[8])/2);
}

// Synthetic edit streams are deliberately separate from the raw capture:
// a record's position in the file does not imply a live scheduling boundary.
void hybrid_scenarios(const Request* in, Result* out, const Result* expected, unsigned n, int threads) {
    Hybrid hybrid(n);
    U epoch=0;
    std::vector<Result> oracle(n);
    std::vector<Request> base(in,in+n);
    const auto reject=[](auto call) {
        try {call();} catch(const std::invalid_argument&){return;}
        throw std::runtime_error("expected journal rejection");
    };
    hybrid.bind(in,n,n,++epoch);
    std::copy_n(expected,n,out);
    hybrid.begin(epoch);
    const I first=123;
    hybrid.append(0,1,&first,1);
    reject([&]{hybrid.commit(out,n,threads,epoch+1);});
    verify(out,expected,n,"stale result");
    reject([&]{hybrid.begin(epoch);});
    hybrid.bind(in,n,n,++epoch);
    hybrid.begin(epoch);
    hybrid.append(0,1,&first,1);
    reject([&]{hybrid.append(0,1,&first,1);});
    reject([&]{hybrid.commit(out,n,threads,epoch);});
    verify(out,expected,n,"invalid journal");
    hybrid.bind(in,n,n,++epoch);
    hybrid.begin(epoch);
    hybrid.commit(out,n,threads,epoch);
    verify(out,expected,n,"empty journal");
    const auto stale = hybrid.pattern();
    hybrid.begin(epoch);
    hybrid.commit(out,n,threads,epoch);
    reject([&]{hybrid.repeat(stale,nullptr,0);});
    hybrid.bind(in,n,n,++epoch);
    hybrid.begin(epoch);
    hybrid.append(0,1,&first,1);
    hybrid.commit(out,n,threads,epoch);
    const auto token=hybrid.pattern();
    reject([&]{hybrid.repeat(token,&first,0);});
    for (unsigned mode : {0u,1u,2u}) {
        // Change one arbitrary row on every request, all rows on 1/16
        // requests, or all rows everywhere. Then undo these changes.
        unsigned step=mode==1 ? 16 : 1;
        const auto mask=[&](unsigned i) {
            return mode==0 ? 1u<<(i%in[i].count) : (1u<<in[i].count)-1;
        };
        unsigned rows=0;
        for (unsigned i=0;i<n;i++) {
            base[i]=in[i];
            if (i%step==0) for (unsigned j=0;j<in[i].count;j++) {
                if (!(mask(i)&(1u<<j)))continue;
                base[i].rows[j].delta=I(U(in[i].rows[j].delta)+100000+j);
                ++rows;
            }
            oracle[i]=evaluate(base[i]);
        }
        // For a producer with a stable pattern, provide contiguous order
        // values in the agreed slot/row order. Report extraction separately.
        std::array<std::vector<I>,2> columns;
        for (auto& c:columns)c.resize(rows);
        auto gather=[&](const Request* src,I* dst){
            for(unsigned i=0;i<n;i+=step) {
                const unsigned bits=mask(i);
                for (unsigned j=0;j<in[i].count;j++)
                    if(bits&(1u<<j))*dst++=src[i].rows[j].delta;
            }
        };
        std::array<double,12> gathers{};
        for(unsigned pass=0;pass<14;pass++){
            const unsigned side=pass%2;
            const double us=elapsed([&]{gather(side?in:base.data(),columns[side].data());});
            if(pass>=2) gathers[pass-2]=us;
        }
        std::sort(gathers.begin(),gathers.end());
        std::array<double,3> bind_times{},times{},repeat_times{},first_times{};
        std::array<size_t,3> bytes{};
        const unsigned splits[]={0,n,n*3/4};
        for (unsigned k=0;k<3;k++){
            std::copy_n(expected,n,out);
            bind_times[k]=elapsed([&]{hybrid.bind(in,n,splits[k],++epoch);});
            std::array<double,12> elapsed_times{};
            for(unsigned run=0;run<14;run++){
                const bool changed=(run%2)==0;
                const Request* src=changed?base.data():in;
                const double us=elapsed([&] {
                    hybrid.begin(epoch);
                    for(unsigned i=0;i<n;i+=step) {
                        I v[max_rows];
                        unsigned len=0;
                        const auto bits=mask(i);
                        for(unsigned j=0;j<in[i].count;j++)
                            if(bits&(1u<<j)) v[len++]=src[i].rows[j].delta;
                        hybrid.append(i,bits,v,len);
                    }
                    hybrid.commit(out,n,threads,epoch);
                });
                if (run==0) first_times[k]=us;
                verify(out,changed?oracle.data():expected,n,"resident multi-row");
                if(run>=2)elapsed_times[run-2]=us;
            }
            bytes[k]=hybrid.upload_bytes()+sizeof(Result)*hybrid.device_jobs();
            std::sort(elapsed_times.begin(),elapsed_times.end());
            times[k]=(elapsed_times[5]+elapsed_times[6])/2;
            const auto pattern=hybrid.pattern();
            for(unsigned run=0;run<14;run++){
                const double us=elapsed([&] {
                    hybrid.repeat(pattern, columns[run%2].data(),rows);
                    hybrid.commit(out,n,threads,epoch);
                });
                verify(out,run%2?expected:oracle.data(),n,"resident stable pattern");
                if(run>=2)elapsed_times[run-2]=us;
            }
            std::sort(elapsed_times.begin(),elapsed_times.end());
            repeat_times[k]=(elapsed_times[5]+elapsed_times[6])/2;
        }
        std::printf("resident case=%s jobs=%u rows=%u cpu_us=%.3f gpu_us=%.3f split_us=%.3f "
                    "cpu_bind_us=%.3f gpu_bind_us=%.3f split_bind_us=%.3f "
                    "gpu_bytes=%zu split_bytes=%zu mismatches=0\n",
                    mode==0?"one":mode==1?"sparse":"dense",(n+step-1)/step,rows,
                    times[0],times[1],times[2],bind_times[0],bind_times[1],bind_times[2],bytes[1],bytes[2]);
        std::printf("pattern case=%s gather_us=%.3f cpu_us=%.3f gpu_us=%.3f split_us=%.3f "
                    "cpu_first_us=%.3f gpu_first_us=%.3f split_first_us=%.3f mismatches=0\n",
                    mode==0?"one":mode==1?"sparse":"dense",(gathers[5]+gathers[6])/2,
                    repeat_times[0],repeat_times[1],repeat_times[2],
                    first_times[0],first_times[1],first_times[2]);
    }
}

// Isolate the submission strategy with the same source requests and known
// edited rows on each path. Restore original inputs after every alternate pass.
void sweep_scenarios(const Request* in,Result* out,const Result* expected,unsigned n,int threads){
    U epoch=1;
    std::vector<Request> changed(in,in+n);
    std::vector<unsigned> indices(n);
    std::vector<Result> oracle(n);
    std::vector<Resident> cpu(n);
    std::vector<I> col(n);
    Hybrid previous(n);
    previous.bind(in,n,n,epoch);
    previous.begin(epoch);
    for(unsigned i=0;i<n;++i){
        const auto j=indices[i]=i%in[i].count;
        if(!cpu[i].bind(in[i]))throw std::runtime_error("invalid resident slot");
        previous.append(i,1u<<j,&in[i].rows[j].delta,1);
        changed[i].rows[j].delta=I(U(in[i].rows[j].delta)+100000+j);
        oracle[i]=evaluate(changed[i]);
    }
    previous.commit(out,n,threads,epoch);
    verify(out,expected,n,"sweep base");
    const auto pattern=previous.pattern();
    auto start=Clock::now();
    Sweep sweep(in,indices.data(),n,epoch);
    const auto bind=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
    const U expired=epoch+1;
    try {
        sweep.run(in,out,n,threads,expired);
        throw std::runtime_error("stale sweep accepted");
    } catch(const std::invalid_argument&) {}
    verify(out,expected,n,"stale publication");
    std::array<std::vector<double>,4> times;
    for(unsigned pass=0;pass<18;++pass)for(unsigned pos=0;pos<4;++pos){
        unsigned k=(pos+pass)%4;
        for(unsigned side=0;side<2;++side){
            const Request* src=side ? in : changed.data();
            const auto us=elapsed([&]{
                if(k==0)cpu_batch(src,out,int(n),threads);
                if(k==1){
                    #pragma omp parallel for schedule(static) num_threads(threads) if(n>=128)
                    for(int i=0;i<int(n);++i){
                        unsigned j=indices[i];
                        out[i]=cpu[i].apply(1u<<j,&src[i].rows[j].delta);
                    }
                }
                if(k==2){
                    #pragma omp parallel for schedule(static) num_threads(threads) if(n>=128)
                    for(int i=0;i<int(n);++i)col[i]=src[i].rows[indices[i]].delta;
                    previous.repeat(pattern,col.data(),n);
                    previous.commit(out,n,threads,epoch);
                }
                if(k==3)sweep.run(src,out,n,threads,epoch);
            });
            verify(out,side?expected:oracle.data(),n,"sweep");
            if(pass>=2)times[k].push_back(us);
        }
    }
    auto median=[](std::vector<double>& samples){
        std::sort(samples.begin(),samples.end());
        return (samples[15]+samples[16])/2;
    };
    std::printf("sweep n=%u bind_us=%.3f cpu_full_us=%.3f cpu_resident_us=%.3f "
                "single_us=%.3f graph3_us=%.3f before_bytes=%zu after_bytes=%zu mismatches=0\n",
                n,bind,median(times[0]),median(times[1]),median(times[2]),median(times[3]),
                n*(sizeof(I)+sizeof(Result)),n*(sizeof(I)+sizeof(SweepChange)));
}

int number(const wchar_t* w) {
    const auto text=std::filesystem::path(w).string();
    const char* s=text.c_str();
    int n=-1;
    auto end=s+std::strlen(s);
    auto result=std::from_chars(s,end,n);
    if(result.ec!=std::errc{} || result.ptr!=end || n<0) throw std::runtime_error("invalid option");
    return n;
}
} // namespace

int wmain(int argc,wchar_t** argv) try {
    if(argc<2 || argc>4 || std::wstring(argv[1])==L"--help") {
        std::puts("market_replay <engine.csv.market|--self-test> [device=0] [cpu_threads=8]");
        return argc==2 ? 0 : 1;
    }
    int dev=argc>=3 ? number(argv[2]) : 0;
    int threads=argc>=4 ? number(argv[3]) : 8;
    if(threads<1 || threads>64) throw std::runtime_error("invalid CPU thread count");
    omp_set_dynamic(0);
    check(cudaSetDevice(dev));
    cudaDeviceProp prop{};
    check(cudaGetDeviceProperties(&prop,dev));
    std::printf("device=%s threads=%d\n",prop.name,threads);
    Buffer<Request> in(max_calls,true);
    Buffer<Result> out(max_calls,true);
    std::vector<Result> expected(max_calls);
    unsigned n=std::wstring(argv[1])==L"--self-test" ? generate(in.ptr,expected.data())
                                                  : read_capture(argv[1],in.ptr,expected.data());
    std::array<unsigned,max_rows+1> hist{};
    for(unsigned i=0;i<n;i++)++hist[in.ptr[i].count];
    std::printf("widths");
    for(unsigned i=1;i<=max_rows;i++)if(hist[i])std::printf(" %u=%u",i,hist[i]);
    std::puts("\nrequests,cpu_us,gpu_launch_sync_us,gpu_resident_readback_us,gpu_roundtrip_us,mismatches");
    DeviceBatch gpu(n);
    if (std::wstring(argv[1])==L"--self-test") {
        auto reject=[](auto call) {
            try { call(); } catch (const std::invalid_argument&) { return; }
            throw std::runtime_error("invalid range accepted");
        };
        reject([&]{gpu.run(1);});
        reject([&]{gpu.upload(in.ptr,n+1);});
        gpu.upload(in.ptr,1);
        reject([&]{gpu.download(out.ptr,1);});
        reject([&]{gpu.run(2);});
        reject([&]{gpu.update(nullptr,0);});
        gpu.sync();
    }
    for(unsigned size:{1u,128u,1024u,4096u,16384u})if(size<n)bench(gpu,in.ptr,out.ptr,expected.data(),size,threads);
    bench(gpu,in.ptr,out.ptr,expected.data(),n,threads);
    deduplicate(gpu,in.ptr,out.ptr,expected.data(),n,threads);
    scenarios(gpu,in.ptr,out.ptr,expected.data(),n,threads);
    hybrid_scenarios(in.ptr,out.ptr,expected.data(),n,threads);
    sweep_scenarios(in.ptr,out.ptr,expected.data(),n,threads);
    if (std::wstring(argv[1])==L"--self-test")
        for(unsigned m : {49u,1024u,16384u,65536u})valuation_sweep(m,threads);
    return 0;
} catch(const std::exception& ex) {
    std::fprintf(stderr,"market replay failed: %s\n",ex.what());
    return 1;
}
