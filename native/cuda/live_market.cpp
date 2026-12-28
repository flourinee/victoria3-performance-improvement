// Opt-in single-player market experiment. Producers never wait for CUDA.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "live_market.hpp"
#include "live_pipeline.hpp"
#include "../scheduling/session_reset.hpp"
#include <atomic>
#include <cstdio>
#include <cwchar>

namespace v3::cuda_market::live {
namespace {
constexpr unsigned slots=8192;
constexpr unsigned words=slots/64;
enum class Mode { off, verify, gpu, cpu };
enum class Status { empty, pending, ready };
struct alignas(64) Slot {
    SRWLOCK lock{};
    Status status{};
    bool from_device{};
    U generation{}, hash{};
    Key key{};
    Basis value{};
};
struct alignas(64) Counts {
    std::atomic<U> requests{}, misses{}, matches{}, shadow{}, applied{}, busy{}, pending{},
                   submitted{}, bypass{}, stale{}, zero{}, rows{}, changed{};
};
struct Work { unsigned index; U generation; };
Slot table[slots]{};
Counts counters[128]{};
std::atomic<U> pending[words]{};
std::atomic<U> batches{}, published{}, collisions{}, mismatch{}, checked{}, rejected{},
               slowest_us{}, transfer_us{}, largest{}, batch_items{};
std::atomic<U> upload_bytes{},download_bytes{},local_answers{};
std::atomic<int> failure{};
std::atomic<bool> active{};
Mode mode=Mode::off;
bool full=false;
enum class Policy { serial, streams, graphs, adaptive };
Policy policy=Policy::serial;
const char* pipeline_name="";
std::atomic<bool> parked{};
std::atomic<U> static_updates{}, references{}, replayed{}, captured{}, peak_flight{},
               local_jobs{}, local_batches{}, local_time{}, device_hits{}, submitted_us{};
static_assert(Driver::capacity==pipe::batch_limit);
const unsigned char* role_byte=nullptr;
int device{};
HANDLE wake=nullptr;
HANDLE trace=INVALID_HANDLE_VALUE;
LARGE_INTEGER frequency{};

Counts& local() noexcept { return counters[(GetCurrentThreadId()>>2)&127]; }
bool current(U g) noexcept {
    return active.load(std::memory_order_acquire) && g==session_reset::generation() &&
           !__atomic_load_n(role_byte,__ATOMIC_ACQUIRE);
}
void disable(int error) noexcept {
    failure.store(error,std::memory_order_release);
    active.store(false,std::memory_order_release);
    if (wake) SetEvent(wake);
}
void maximum(std::atomic<U>& what,U value) noexcept {
    U old=what.load(std::memory_order_relaxed);
    while(old<value && !what.compare_exchange_weak(old,value,std::memory_order_relaxed)) {}
}
void notify(unsigned i) noexcept {
    const U previous=pending[i/64].fetch_or(U(1)<<(i%64),std::memory_order_release);
    if(policy==Policy::serial) {
        if(!previous)SetEvent(wake);
    } else if(parked.exchange(false,std::memory_order_acq_rel)) SetEvent(wake);
}

// The game's reader uses try-locks only. The worker may wait for the bounded
// numeric copy. No native pointer survives the callback.
template<class Buffer>
unsigned collect(Buffer& driver,Work* work,unsigned& cursor) noexcept {
    unsigned n=0;
    for(unsigned scanned=0;scanned<words && n<Driver::capacity;scanned++){
        unsigned wi=cursor;
        cursor=(cursor+1)%words;
        if(!pending[wi].load(std::memory_order_acquire))continue;
        U mask=pending[wi].exchange(0,std::memory_order_acq_rel);
        while(mask && n<Driver::capacity){
            const unsigned i=64*wi+std::countr_zero(mask);
            mask&=mask-1;
            auto& slot=table[i];
            AcquireSRWLockExclusive(&slot.lock);
            if(slot.status==Status::pending){
                if(current(slot.generation)){
                    driver.host[n]=slot.key;
                    work[n++]={i,slot.generation};
                } else slot.status=Status::empty;
            }
            ReleaseSRWLockExclusive(&slot.lock);
        }
        if(mask)pending[wi].fetch_or(mask,std::memory_order_release);
    }
    return n;
}
template<class Buffer>
bool publish(Buffer& driver,const Work* work,unsigned n,bool device_result) noexcept {
    for(unsigned i=0;i<n;i++){
        // Always check one full result per batch. Verify mode checks all of
        // them plus every consumed output against the original CPU hook.
        if(i==0 || mode==Mode::verify){
            Basis oracle{};
            oracle.prepare(driver.host[i]);
            checked.fetch_add(1,std::memory_order_relaxed);
            const auto bytes=offsetof(Basis,rows)+driver.host[i].count*sizeof(Basis::Value);
            if(full ? !oracle.same_orders(driver.results[i],unsigned(driver.host[i].count))
                    : std::memcmp(&oracle,driver.results+i,bytes)!=0){
                mismatch.fetch_add(1,std::memory_order_relaxed);
                disable(-2);return false;
            }
        }
    }
    for(unsigned i=0;i<n;i++){
        auto& slot=table[work[i].index];
        AcquireSRWLockExclusive(&slot.lock);
        if(slot.status==Status::pending && slot.generation==work[i].generation &&
           slot.key.matches(driver.host[i])) {
            if(current(work[i].generation)){
                std::memcpy(&slot.value,&driver.results[i],
                            offsetof(Basis,rows)+slot.key.count*sizeof(Basis::Value));
                slot.from_device=device_result;
                slot.status=Status::ready;
                published.fetch_add(1,std::memory_order_relaxed);
            } else {
                slot.status=Status::empty;
                rejected.fetch_add(1,std::memory_order_relaxed);
            }
        } else rejected.fetch_add(1,std::memory_order_relaxed);
        ReleaseSRWLockExclusive(&slot.lock);
    }
    return true;
}

bool batch(Driver& driver,Work* work,unsigned n) noexcept {
    LARGE_INTEGER a{},b{};
    QueryPerformanceCounter(&a);
    if(!driver.run(n,full)) { disable(driver.error);return false; }
    QueryPerformanceCounter(&b);
    upload_bytes.fetch_add(driver.upload,std::memory_order_relaxed);
    download_bytes.fetch_add(driver.download,std::memory_order_relaxed);
    U us=U(b.QuadPart-a.QuadPart)*1000000/U(frequency.QuadPart);
    batches.fetch_add(1,std::memory_order_relaxed);
    batch_items.fetch_add(n,std::memory_order_relaxed);
    maximum(largest,n);
    maximum(slowest_us,us);
    transfer_us.fetch_add(us,std::memory_order_relaxed);
    return publish(driver,work,n,true);
}

// Separate directories prevent a burst of population work evicting prices.
// The worker alternates at most one population batch per market batch.
namespace pj = v3::pop_jobs;
constexpr unsigned pop_slots=4096;
struct alignas(64) NumericSlot {
    SRWLOCK lock{};
    Status status{};
    U generation{};
    pj::Input key{};
    pj::Output value{};
};
struct NumericQueue {
    NumericSlot cells[pop_slots]{};
    std::atomic<U> bits[64]{}, changed{};
    std::atomic<U> calls{}, submitted{}, hits{}, applied{}, verified{}, done{}, launches{}, micros{};
};
NumericQueue queues[pj::kinds]{};
unsigned pop_mask{};
unsigned rotation{};
static_assert(pop_slots==64*64);
bool pop_enabled(pj::Kind k) noexcept {
    return active.load(std::memory_order_acquire) && k<pj::kinds && (pop_mask & (1u<<k));
}
bool pop_lookup(const pj::Input& in,pj::Ticket& t) noexcept {
    if(!pop_enabled(in.kind))return false;
    const U g=session_reset::generation();
    if(!current(g))return false;
    auto& q=queues[in.kind];
    q.calls.fetch_add(1,std::memory_order_relaxed);
    const unsigned index=unsigned(in.hash())&(pop_slots-1);
    auto& s=q.cells[index];
    if(!TryAcquireSRWLockExclusive(&s.lock))return false;
    if(s.generation==g && s.status==Status::ready && s.key.equal(in)){
        t.value=s.value;
        ReleaseSRWLockExclusive(&s.lock);
        if(!current(g))return false;
        q.hits.fetch_add(1,std::memory_order_relaxed);
        if(mode==Mode::verify){
            t.epoch=g;
            t.checking=true;
            return false;
        }
        q.applied.fetch_add(1,std::memory_order_relaxed);
        return true;
    }
    if(s.generation==g && s.status==Status::pending){
        ReleaseSRWLockExclusive(&s.lock);
        return false;
    }
    s.generation=g;
    s.key=in;
    s.status=Status::pending;
    ReleaseSRWLockExclusive(&s.lock);
    q.submitted.fetch_add(1,std::memory_order_relaxed);
    const unsigned word=index/64;
    q.bits[word].fetch_or(U(1)<<(index%64),std::memory_order_release);
    if(!q.changed.fetch_or(U(1)<<word,std::memory_order_release))SetEvent(wake);
    return false;
}
void pop_verify(const pj::Ticket& t,pj::Kind k,const pj::Output& reference) noexcept {
    if(!t.checking || !current(t.epoch))return;
    if(std::memcmp(&reference,&t.value,sizeof(reference))) {
        mismatch.fetch_add(1,std::memory_order_relaxed);
        disable(-11);
    } else queues[k].verified.fetch_add(1,std::memory_order_relaxed);
}

bool population_batch(Driver& driver) noexcept {
    if(!pop_mask)return false;
    NumericQueue* selected=nullptr;
    U pages=0;
    for(unsigned count=0;count<pj::kinds;count++){
        auto& q=queues[rotation];
        rotation=(rotation+1)%pj::kinds;
        if(!q.changed.load(std::memory_order_acquire))continue;
        pages=q.changed.exchange(0,std::memory_order_acq_rel);
        if(pages){ selected=&q;break; }
    }
    if(!selected)return false;
    NumericQueue& q=*selected;
    unsigned n=0;
    Work work[Driver::capacity];
    auto* input=reinterpret_cast<unsigned char*>(driver.host);
    auto* output=reinterpret_cast<unsigned char*>(driver.results);
    while(pages && n<Driver::capacity){
        const unsigned wi=std::countr_zero(pages);
        pages&=pages-1;
        U bits=q.bits[wi].exchange(0,std::memory_order_acq_rel);
        while(bits && n<Driver::capacity){
            const unsigned index=64*wi+std::countr_zero(bits);
            bits&=bits-1;
            auto& s=q.cells[index];
            AcquireSRWLockExclusive(&s.lock);
            if(s.status==Status::pending){
                if(current(s.generation)){
                    std::memcpy(input+n*sizeof(pj::Input),&s.key,sizeof(s.key));
                    work[n++]={index,s.generation};
                } else s.status=Status::empty;
            }
            ReleaseSRWLockExclusive(&s.lock);
        }
        if(bits){
            q.bits[wi].fetch_or(bits,std::memory_order_release);
            pages|=U(1)<<wi;
        }
    }
    if(pages)q.changed.fetch_or(pages,std::memory_order_release);
    if(!n)return true;
    LARGE_INTEGER a{},b{};
    QueryPerformanceCounter(&a);
    if(!driver.run_population(n)){disable(driver.error);return true;}
    QueryPerformanceCounter(&b);
    q.launches.fetch_add(1,std::memory_order_relaxed);
    q.micros.fetch_add(U(b.QuadPart-a.QuadPart)*1000000/U(frequency.QuadPart),std::memory_order_relaxed);
    for(unsigned i=0;i<n;i++){
        pj::Input in{};
        pj::Output out{};
        std::memcpy(&in,input+i*sizeof(in),sizeof(in));
        std::memcpy(&out,output+i*sizeof(out),sizeof(out));
        if(mode==Mode::verify || !i){
            const auto ref=pj::compute(in);
            if(std::memcmp(&out,&ref,sizeof(out))){
                mismatch.fetch_add(1,std::memory_order_relaxed);
                disable(-12);return true;
            }
        }
        auto& s=q.cells[work[i].index];
        AcquireSRWLockExclusive(&s.lock);
        if(s.status==Status::pending && work[i].generation==s.generation && s.key.equal(in)){
            if(current(s.generation)){
                s.value=out;
                s.status=Status::ready;
                q.done.fetch_add(1,std::memory_order_relaxed);
            } else s.status=Status::empty;
        }
        ReleaseSRWLockExclusive(&s.lock);
    }
    return true;
}

// One FIFO owner. Producers only copy numeric keys; pending slots cannot
// be reused until the matching stamp and full-key comparison at publication.
void run_pipeline(Driver& driver) noexcept {
    pipe::Pipeline queue(driver);
    if(!queue.init(policy!=Policy::streams)){disable(driver.error);return;}
    struct Flight {
        Work work[Driver::capacity]{};
        unsigned n{};
        pipe::Scheduler::Sample* cost{};
        U started{};
    };
    Flight flights[pipe::lanes]{};
    pipe::Scheduler estimates;
    unsigned cursor=0,head=0,depth=0;
    auto now=[]() -> U { LARGE_INTEGER t{};QueryPerformanceCounter(&t);return U(t.QuadPart); };
    auto us=[](U t){return t*1000000/U(frequency.QuadPart);};
    active.store(true,std::memory_order_release);
    while(active.load(std::memory_order_acquire)){
        if(depth){
            auto& lane=queue.buffers[head];
            auto& job=flights[head];
            // Only block this worker if all three buffers are in use.
            auto result=lane.poll(driver,queue.api,depth==pipe::lanes);
            if(result==pipe::Lane::Poll::error){disable(driver.error);return;}
            if(result==pipe::Lane::Poll::complete){
                const U time=now()-job.started;
                job.cost->observe(true,time);
                transfer_us+=us(time);
                ++batches;
                batch_items+=job.n;
                maximum(largest,job.n);
                maximum(slowest_us,us(time));
                upload_bytes+=lane.upload;
                download_bytes+=lane.download;
                references+=lane.packet->rows;
                static_updates+=lane.packet->updates;
                if(!publish(lane,job.work,job.n,true))return;
                head=(head+1)%pipe::lanes;
                --depth;
            }
        }
        auto index=(head+depth)%pipe::lanes;
        auto& lane=queue.buffers[index];
        auto& job=flights[index];
        unsigned n=collect(lane,job.work,cursor);
        if(!n && !depth){
            // Arm before rechecking. A racing producer either appears in
            // this scan or signals the auto-reset event.
            parked.exchange(true,std::memory_order_acq_rel);
            n=collect(lane,job.work,cursor);
            if(!n && active.load(std::memory_order_acquire) &&
               WaitForSingleObject(wake,INFINITE)!=WAIT_OBJECT_0){disable(-3);return;}
            parked.store(false,std::memory_order_release);
        }
        if(!n){
            if(depth)SwitchToThread();
            continue;
        }
        unsigned rows=0;
        for(unsigned k=0;k<n;++k)rows+=unsigned(lane.host[k].count);
        job.n=n;
        job.cost=&estimates.classify(n,rows);
        job.started=now();
        // A synchronous CPU completion is the deadline for these speculative
        // requests. Resample both alternatives even after a long CPU streak.
        if(policy==Policy::adaptive && !job.cost->choose(depth,job.cost->cpu)){
            for(unsigned k=0;k<n;++k)lane.results[k].prepare(lane.host[k]);
            const U time=now()-job.started;
            job.cost->observe(false,time);
            ++local_batches;
            local_jobs+=n;
            local_time+=us(time);
            if(!publish(lane,job.work,n,false))return;
            continue;
        }
        const auto was_created=lane.created, was_replayed=lane.replayed;
        if(!lane.submit(driver,queue.api,n,job.work[0].generation)){disable(driver.error);return;}
        captured+=lane.created-was_created;
        replayed+=lane.replayed-was_replayed;
        submitted_us+=us(now()-job.started);
        ++depth;
        maximum(peak_flight,depth);
    }
}

DWORD WINAPI worker(void*) {
    Driver driver;
    if(!driver.init(device)){disable(driver.error);return 0;}
    if(policy!=Policy::serial){run_pipeline(driver);return 0;}
    Work work[Driver::capacity]{};
    unsigned cursor=0;
    active.store(true,std::memory_order_release);
    while(active.load(std::memory_order_acquire)){
        const unsigned n=collect(driver,work,cursor);
        if(n && !batch(driver,work,n))break;
        const bool pop=population_batch(driver);
        if(!n && !pop){
            if(WaitForSingleObject(wake,INFINITE)!=WAIT_OBJECT_0) {disable(-3);break;}
        }
    }
    return 0;
}

bool lookup(const Probe& p,U g,Result& result,Counts& c) noexcept {
    const U hash=p.key.hash();
    const unsigned i=unsigned(hash)&(slots-1);
    Slot& s=table[i];
    if(!TryAcquireSRWLockShared(&s.lock)){
        c.busy.fetch_add(1,std::memory_order_relaxed);return false;
    }
    const bool same_epoch=s.generation==g;
    if(same_epoch && s.status==Status::ready && s.hash==hash && s.key.matches(p.key)){
        result=full?s.value.select(p.changes.target):s.value.finish(p.key,p.changes);
        if(policy!=Policy::serial && s.from_device)device_hits.fetch_add(1,std::memory_order_relaxed);
        ReleaseSRWLockShared(&s.lock);
        return true;
    }
    const bool blocked=same_epoch && s.status==Status::pending;
    ReleaseSRWLockShared(&s.lock);
    if(blocked) {c.pending.fetch_add(1,std::memory_order_relaxed);return false;}
    if(!TryAcquireSRWLockExclusive(&s.lock)){
        c.busy.fetch_add(1,std::memory_order_relaxed);return false;
    }
    // Recheck after the lock upgrade: a different worker may have won.
    if(!current(g) || (s.generation==g && (s.status==Status::pending ||
        (s.status==Status::ready && s.hash==hash && s.key.matches(p.key))))) {
        ReleaseSRWLockExclusive(&s.lock);return false;
    }
    if(s.generation==g && s.status==Status::ready)
        collisions.fetch_add(1,std::memory_order_relaxed);
    s.generation=g;
    s.hash=hash;
    std::memcpy(&s.key,&p.key,p.key.bytes());
    if(mode==Mode::cpu) {
        s.value.prepare(p.key);
        s.status=Status::ready;
        result=full?s.value.select(p.changes.target):s.value.finish(p.key,p.changes);
        ReleaseSRWLockExclusive(&s.lock);
        return true;
    }
    s.status=Status::pending;
    ReleaseSRWLockExclusive(&s.lock);
    c.submitted.fetch_add(1,std::memory_order_relaxed);
    notify(i);
    return false;
}
} // namespace

void start(const unsigned char* role) noexcept {
    wchar_t option[16]{}, path[32768]{};
    auto len=GetEnvironmentVariableW(L"V3PERF_LIVE_MARKET",option,16);
    if(!len || len>=16 || !role)return;
    Mode selected=Mode::off;
    wchar_t* name=option;
    full=std::wcsncmp(option,L"full-",5)==0;
    if(full) name+=5;
    else if(!std::wcsncmp(option,L"pipe-",5)) {
        name+=5;policy=Policy::streams;pipeline_name="pipe-";
    } else if(!std::wcsncmp(option,L"graph-",6)){
        name+=6;policy=Policy::graphs;pipeline_name="graph-";
    } else if(!std::wcsncmp(option,L"auto-",5)){
        name+=5;policy=Policy::adaptive;pipeline_name="auto-";
    }
    if(policy!=Policy::serial)full=true;
    if(!std::wcscmp(name,L"verify")) selected=Mode::verify;
    else if(!std::wcscmp(name,L"gpu")) selected=Mode::gpu;
    else if(!std::wcscmp(name,L"cpu")) selected=Mode::cpu;
    else return;
    if(policy!=Policy::serial && selected==Mode::cpu)return;
    len=GetEnvironmentVariableW(L"V3PERF_LIVE_DEVICE",option,16);
    if(len!=1 || option[0]<L'0' || option[0]>L'9')return;
    device=option[0]-L'0';
    len=GetEnvironmentVariableW(L"V3PERF_POP_JOBS",option,16);
    if(len){
        if(len!=1 || option[0]<L'1' || option[0]>L'7' || selected==Mode::cpu || !full || policy!=Policy::serial)return;
        pop_mask=unsigned(option[0]-L'0');
    }
    constexpr wchar_t suffix[]=L".live";
    len=GetEnvironmentVariableW(L"V3PERF_TEST_TRACE",path,32768);
    if(!len || len>32768-sizeof(suffix)/sizeof(wchar_t))return;
    std::memcpy(path+len,suffix,sizeof(suffix));
    trace=CreateFileW(path,GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,
                      FILE_ATTRIBUTE_NORMAL,nullptr);
    if(trace==INVALID_HANDLE_VALUE)return;
    role_byte=role;
    mode=selected;
    if(mode==Mode::cpu){active.store(true,std::memory_order_release);return;}
    if(!QueryPerformanceFrequency(&frequency) || frequency.QuadPart<=0 ||
       !(wake=CreateEventW(nullptr,FALSE,FALSE,nullptr))) {disable(-4);return;}
    // The host retains the task DLL until process exit. Do not initialize or
    // unload CUDA under loader lock. The driver belongs to this worker alone.
    HANDLE t=CreateThread(nullptr,0,worker,nullptr,0,nullptr);
    if(t)CloseHandle(t);
    else disable(-5);
}

bool try_compute(Trial& trial,Result* out,const unsigned char* good,const unsigned char* need,
                 const unsigned char* delta,const unsigned char* orig,const unsigned char* state,
                 const unsigned char* mgr,I divisor) noexcept {
    if(!active.load(std::memory_order_acquire))return false;
    const U g=session_reset::generation();
    if(!current(g))return false;
    Counts& c=local();
    c.requests.fetch_add(1,std::memory_order_relaxed);
    Probe p;
    if(!read_rows(p,good,need,delta,orig,state,mgr,divisor)){
        c.bypass.fetch_add(1,std::memory_order_relaxed);return false;
    }
    c.rows.fetch_add(p.key.count,std::memory_order_relaxed);
    c.changed.fetch_add(std::popcount(p.changes.changed),std::memory_order_relaxed);
    if(!p.changes.changed)c.zero.fetch_add(1,std::memory_order_relaxed);
    if(full)p.include_orders();
    if(!lookup(p,g,trial.prediction,c)){
        c.misses.fetch_add(1,std::memory_order_relaxed);
        // Full mode has already collected every input. Do not walk the game
        // objects twice when a GPU result is pending or the bucket is busy.
        if(!full || !current(g))return false;
        Basis cold;
        cold.prepare(p.key);
        trial.prediction=cold.select(p.changes.target);
        if(!current(g))return false;
        local_answers.fetch_add(1,std::memory_order_relaxed);
        if(mode==Mode::verify){trial.generation=g;trial.check=true;return false;}
        *out=trial.prediction;
        return true;
    }
    if(!current(g)){c.stale.fetch_add(1,std::memory_order_relaxed);return false;}
    c.matches.fetch_add(1,std::memory_order_relaxed);
    if(mode==Mode::verify){trial.generation=g;trial.check=true;return false;}
    *out=trial.prediction;
    c.applied.fetch_add(1,std::memory_order_relaxed);
    return true;
}

void verify(const Trial& t,const Result& cpu) noexcept {
    if(!t.check || !current(t.generation))return;
    if(std::memcmp(&t.prediction,&cpu,sizeof(Result))){
        mismatch.fetch_add(1,std::memory_order_relaxed);
        disable(-6);
    } else local().shadow.fetch_add(1,std::memory_order_relaxed);
}

void report() noexcept {
    if(trace==INVALID_HANDLE_VALUE)return;
    U requests=0,misses=0,matches=0,shadow=0,applied=0,busy=0,waiting=0,submitted=0,
      bypass=0,stale=0,zero=0,rows=0,changed=0;
    for(auto& c:counters){
#define V3_COUNT(x) x+=c.x.load(std::memory_order_relaxed)
        V3_COUNT(requests);V3_COUNT(misses);V3_COUNT(matches);V3_COUNT(shadow);
        V3_COUNT(applied);V3_COUNT(busy);V3_COUNT(submitted);V3_COUNT(bypass);
        V3_COUNT(stale);V3_COUNT(zero);V3_COUNT(rows);V3_COUNT(changed);
#undef V3_COUNT
        waiting+=c.pending.load(std::memory_order_relaxed);
    }
    char line[2048]{};
    const int n=std::snprintf(line,sizeof(line),
        "pid=%lu ms=%llu mode=%s%s device=%d active=%u error=%d generation=%llu requests=%llu "
        "misses=%llu matches=%llu shadow=%llu applied=%llu busy=%llu waiting=%llu submitted=%llu "
        "bypass=%llu stale=%llu zero=%llu rows=%llu changed=%llu collisions=%llu batches=%llu "
        "items=%llu published=%llu max_batch=%llu total_us=%llu max_us=%llu checked=%llu "
        "mismatch=%llu rejected=%llu h2d=%llu d2h=%llu cold=%llu\n",
        GetCurrentProcessId(),GetTickCount64(),policy!=Policy::serial?pipeline_name:(full?"full-":""),mode==Mode::cpu?"cpu":mode==Mode::gpu?"gpu":"verify",
        device,unsigned(active.load()),failure.load(),session_reset::generation(),requests,misses,
        matches,shadow,applied,busy,waiting,submitted,bypass,stale,zero,rows,changed,
        collisions.load(),batches.load(),batch_items.load(),published.load(),largest.load(),
        transfer_us.load(),slowest_us.load(),checked.load(),mismatch.load(),rejected.load(),
        upload_bytes.load(),download_bytes.load(),local_answers.load());
    if(n<=0 || size_t(n)>=sizeof(line))return;
    size_t used=size_t(n)-1;
    if(policy!=Policy::serial) {
        const int len=std::snprintf(line+used,sizeof(line)-used,
            " refs=%llu updates=%llu graphs=%llu replays=%llu peak=%llu cpu_items=%llu "
            "cpu_batches=%llu cpu_us=%llu device_hits=%llu submit_us=%llu",
            references.load(),static_updates.load(),captured.load(),replayed.load(),
            peak_flight.load(),local_jobs.load(),local_batches.load(),local_time.load(),
            device_hits.load(),submitted_us.load());
        if(len<0 || size_t(len)>=sizeof(line)-used)return;
        used+=size_t(len);
    }
    const char* names[]={"qual","mig","pol"};
    for(unsigned i=0;i<pj::kinds;i++){
        if(!(pop_mask & (1u<<i)))continue;
        auto& q=queues[i];
        int len=std::snprintf(line+used,sizeof(line)-used,
            " %s=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu",
            names[i],q.calls.load(),q.submitted.load(),q.done.load(),q.hits.load(),
            q.verified.load(),q.applied.load(),q.launches.load(),q.micros.load());
        if(len<0 || size_t(len)>=sizeof(line)-used)return;
        used+=size_t(len);
    }
    line[used++]='\n';
    DWORD written{};
    WriteFile(trace,line,DWORD(used),&written,nullptr);
}
} // namespace v3::cuda_market::live

namespace v3::pop_jobs {
bool enabled(Kind k) noexcept { return cuda_market::live::pop_enabled(k); }
bool lookup(const Input& in,Ticket& t) noexcept { return cuda_market::live::pop_lookup(in,t); }
void verify(const Ticket& t,Kind k,const Output& ref) noexcept {
    cuda_market::live::pop_verify(t,k,ref);
}
} // namespace v3::pop_jobs
