#include "ordered_runtime.cpp"
#include <cassert>
#include <thread>

namespace v3::cuda_market::ordered {
void exercise_cursor(){
    Horizon h;
    assert(!h.reset(49,0) && !h.reset(129,16) && !h.reset(0,32) && !h.reset(1,9));
    for(unsigned d:{8u,16u,32u,64u})for(unsigned n:{1u,8u,9u,49u,128u}){
        assert(h.reset(n,d));
        assert(h.initial==(n<d?n:d));
        std::atomic<unsigned> seen[max_candidates]{};
        for(unsigned i=0;i<h.initial;++i)++seen[i];
        std::thread workers[8];
        for(unsigned k=0;k<8;++k)workers[k]=std::thread([&,k]{
            for(unsigned i=k;i<n;i+=8){
                const auto j=h.advance();
                if(j<n)++seen[j];
            }
        });
        for(auto& worker:workers)worker.join();
        for(unsigned i=0;i<n;++i)assert(seen[i]==1);
        assert(h.assigned==n && h.advance()==n);
    }
    static_assert(valid_lanes(3) && valid_lanes(4) && valid_lanes(6) && valid_lanes(8));
    static_assert(!valid_lanes(5) && !valid_lanes(0) && !valid_lanes(9));
}
void exercise_cache(){
    // Map only a flag page. No executable code, game or CUDA device is needed.
    constexpr unsigned flag=0x5c9d578;
    image=static_cast<Byte*>(VirtualAlloc(nullptr,flag+1,MEM_RESERVE,PAGE_NOACCESS));
    assert(image && VirtualAlloc(image+flag,1,MEM_COMMIT,PAGE_READWRITE));
    enabled=true;
    mode=Mode::gpu;
    const auto epoch=session_reset::generation();
    assert(current(epoch));
    image[flag]=1;
    assert(!current(epoch));
    image[flag]=0;
    assert(!current(epoch+1));

    Item x{};
    x.price.local={7,3};
    auto y=x;
    y.price.extra[0].num=8;
    assert(fingerprint(x)==fingerprint(y));
    Route first{},duplicate{},other{};
    bool signal=false;
    assert(reserve(x,epoch,first,signal,true) && signal);
    signal=false;
    assert(reserve(x,epoch,duplicate,signal) && !signal && duplicate.from_list);
    assert(!reserve(y,epoch,other,signal) && !signal);
    assert(!read_ready(first,x,epoch));

    live::Driver driver;
    live::pipe::Api api;
    Stream lane(driver,api);
    lane.keys=new Item[batch_size];
    Answer results[batch_size]{};
    lane.results=results;
    unsigned pos=0;
    Flight flight{};
    assert(collect(lane,flight,pos)==1);
    assert(!read_ready(first,x,epoch));
    results[0]=compute(x);
    assert(publish(lane,flight,1));
    assert(!read_ready(first,y,epoch) && !read_ready(first,x,epoch+1));
    assert(read_ready(first,x,epoch) && first.answer.before==233333);
    assert(reserve(y,epoch,other,signal) && signal);
    assert(!read_ready(duplicate,x,epoch));
    assert(collect(lane,flight,pos)==1);
    results[0]=compute(y);
    session_reset::g_session_gen.fetch_add(1);
    assert(publish(lane,flight,1) && squashed==1 && !read_ready(other,y,epoch));

    signal=false;
    assert(reserve(y,epoch+1,other,signal) && signal);
    assert(collect(lane,flight,pos)==1 && publish(lane,flight,1));
    std::thread threads[8];
    std::atomic<unsigned> hits{};
    for(auto& t:threads)t=std::thread([&]{
        for(unsigned i=0;i<2048;++i){
            Route hit{};
            bool submit=false;
            if(reserve(y,epoch+1,hit,submit)){
                assert(!submit && read_ready(hit,y,epoch+1) && hit.answer.before==500000);
                ++hits;
            }
        }
    });
    for(auto& t:threads)t.join();
    assert(hits && enqueued==3);
    lane.results=nullptr;
    assert(VirtualFree(image,0,MEM_RELEASE));
    image=nullptr;
}
}
int main(){
    v3::cuda_market::ordered::exercise_cursor();
    v3::cuda_market::ordered::exercise_cache();
    std::puts("PASS ordered cache: duplicate, hash collision, stale reply, MP bypass and concurrent hits");
}
