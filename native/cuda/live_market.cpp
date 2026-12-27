// Opt-in single-player market experiment. Producers never wait for CUDA.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "live_market.hpp"
#include "live_driver.hpp"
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
    if (!pending[i/64].fetch_or(U(1)<<(i%64),std::memory_order_release)) SetEvent(wake);
}

// The game's reader uses try-locks only. The worker may wait for the bounded
// numeric copy. No native pointer survives the callback.
unsigned collect(Driver& driver,Work* work,unsigned& cursor) noexcept {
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
DWORD WINAPI worker(void*) {
    Driver driver;
    if(!driver.init(device)){disable(driver.error);return 0;}
    Work work[Driver::capacity]{};
    unsigned cursor=0;
    active.store(true,std::memory_order_release);
    while(active.load(std::memory_order_acquire)){
        const unsigned n=collect(driver,work,cursor);
        if(!n){
            if(WaitForSingleObject(wake,INFINITE)!=WAIT_OBJECT_0) {disable(-3);break;}
        }else if(!batch(driver,work,n))break;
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
    if(!std::wcscmp(name,L"verify")) selected=Mode::verify;
    else if(!std::wcscmp(name,L"gpu")) selected=Mode::gpu;
    else if(!std::wcscmp(name,L"cpu")) selected=Mode::cpu;
    else return;
    len=GetEnvironmentVariableW(L"V3PERF_LIVE_DEVICE",option,16);
    if(len!=1 || option[0]<L'0' || option[0]>L'9')return;
    device=option[0]-L'0';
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
    char line[1024]{};
    const int n=std::snprintf(line,sizeof(line),
        "pid=%lu ms=%llu mode=%s%s device=%d active=%u error=%d generation=%llu requests=%llu "
        "misses=%llu matches=%llu shadow=%llu applied=%llu busy=%llu waiting=%llu submitted=%llu "
        "bypass=%llu stale=%llu zero=%llu rows=%llu changed=%llu collisions=%llu batches=%llu "
        "items=%llu published=%llu max_batch=%llu total_us=%llu max_us=%llu checked=%llu "
        "mismatch=%llu rejected=%llu h2d=%llu d2h=%llu cold=%llu\n",
        GetCurrentProcessId(),GetTickCount64(),full?"full-":"",mode==Mode::cpu?"cpu":mode==Mode::gpu?"gpu":"verify",
        device,unsigned(active.load()),failure.load(),session_reset::generation(),requests,misses,
        matches,shadow,applied,busy,waiting,submitted,bypass,stale,zero,rows,changed,
        collisions.load(),batches.load(),batch_items.load(),published.load(),largest.load(),
        transfer_us.load(),slowest_us.load(),checked.load(),mismatch.load(),rejected.load(),
        upload_bytes.load(),download_bytes.load(),local_answers.load());
    DWORD written{};
    if(n>0 && size_t(n)<sizeof(line)) WriteFile(trace,line,DWORD(n),&written,nullptr);
}
} // namespace v3::cuda_market::live
