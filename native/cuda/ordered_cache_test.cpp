#include "ordered_runtime.cpp"
#include <cassert>
#include <thread>

namespace v3::cuda_market::ordered {
void exercise_policy(){
    Governor g;
    g.reset_if_needed(19);
    assert(g.select(5,1,true)==Path::device);
    assert(g.select(6,2,false)==Path::small && g.select(6,3,true)==Path::device);
    assert(g.select(7,1,false)==Path::small && !g.speculate(7,1,false));
    auto& b=g.bin(3);
    assert(!b.observe(3,31,30,10,1) && !b.blocked);
    assert(b.observe(3,1,1,0,0) && b.blocked && b.inaccurate); // high readiness, wrong forecasts
    for(int k=0;k<7;++k)assert(g.select(7,3,false)==Path::cold);
    assert(g.speculate(7,3,false) && g.select(7,3,false)==Path::probe);
    assert(!b.observe(3,32,12,16,15) && b.blocked); // below recovery threshold
    assert(b.observe(3,32,16,12,8) && !b.blocked);
    assert(g.bin(2).observe(2,32,3,20,18)); // correct forecasts, missed deadlines
    assert(!g.bin(2).inaccurate);
    assert(g.select(7,3,false)==Path::device && g.select(7,2,false)==Path::cold);
    for(unsigned i=0;i<7;++i)assert(g.select(7,8,true)==Path::congested);
    assert(g.select(7,8,true)==Path::device);
    g.reset_if_needed(19);
    assert(g.bin(2).blocked);
    g.reset_if_needed(20);
    assert(!g.bin(2).blocked && g.select(7,2,false)==Path::device);
    assert(g.bin(4).observe(4,32,0,0,0));
    assert(g.bin(5).blocked && !g.bin(6).blocked);
}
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
    // Mirrored base prices can only answer an exact same-generation match.
    I answer{};
    auto projection=split::quote(split::key(x.price));
    offer(x.price,projection,epoch+1);
    assert(reuse_price(x.price,epoch+1,true,answer) && answer==233333);
    assert(!reuse_price(y.price,epoch+1,true,answer));
    assert(!reuse_price(x.price,epoch,true,answer));
    Item changed=x;changed.price.extra[1]={1,1};
    assert(reuse_price(changed.price,epoch+1,false,answer) && answer==200000);
    assert(!same_change(changed,x));
    assert(rebase(changed,y) && changed.price.extra[1].den==1);
    assert(changed.price.extra[0].num==8);
    changed.demand.count=1;
    auto newer=changed;
    auto& a=changed.demand.rows[0].input;
    auto& b=newer.demand.rows[0].input;
    a.count=b.count=1;a.rows[0].delta=42;b.rows[0].original=9;
    assert(rebase(changed,newer) && a.rows[0].original==9 && a.rows[0].delta==42);
    b.rows[0].target=1;
    assert(!rebase(changed,newer));
    pipeline=3;
    Item future=x;future.price.local.den=40;
    Item second=x;second.price.local.den=44;
    assert(reserve(second,epoch+1,other,signal));
    assert(reserve(future,epoch+1,first,signal,false,17));
    assert(collect(lane,flight,pos)==2 && priority_mixed==1);
    assert(lane.keys[0].price.local.den==40 && lane.keys[1].price.local.den==44);
    // A trace displaced after dispatch cannot keep the prior record's rows
    // when its matching ticket is trained under a different tag.
    pipeline=7;
    Prediction prediction_a;
    prediction_a.tag=123;prediction_a.epoch=epoch+1;
    prediction=&prediction_a;
    Frame frame_a;
    frame_a.epoch=epoch+1;frame_a.count=1;frame_a.ids[0]=77;frame_a.items[0]=y;
    history[123].tag=456;history[123].n=1;history[123].epoch=epoch+1;
    train(frame_a,true);
    assert(history[123].tag==123 && history[123].ids[0]==77);
    prediction=nullptr;
    lane.results=nullptr;
    assert(VirtualFree(image,0,MEM_RELEASE));
    image=nullptr;
}
}
int main(){
    v3::cuda_market::ordered::exercise_policy();
    v3::cuda_market::ordered::exercise_cursor();
    v3::cuda_market::ordered::exercise_cache();
    std::puts("PASS ordered cache: duplicate, hash collision, stale reply, MP bypass and concurrent hits");
}
