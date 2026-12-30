#pragma once
#include "dual_columns.hpp"
#include <atomic>

namespace v3::dual {
// Host owns all lifetimes. Never wait for another state writer or reuse
// device memory while an old consumer is outstanding.
struct Page {
    static constexpr unsigned writer=~0u;
    std::atomic<unsigned> refs{};
    std::atomic<unsigned> pending{};
    unsigned lengths[vector_count]{};
    std::atomic<U> revision{};
    U identity{},epoch{},published{};
    I shadow[statistics]{};
    bool valid[statistics]{};
    U begin(U generation,unsigned id){
        const U v=revision.fetch_add(1)+1; // invalidate, even on a conflict
        unsigned zero=0;
        if(!v || !generation || !refs.compare_exchange_strong(zero,writer))return 0;
        if(pending.load()){refs.store(0);return 0;}
        epoch=generation;identity=id;published=0;
        std::memset(valid,0,sizeof(valid));
        return v;
    }
    void put(unsigned key,I value){
        if(key<statistics){valid[key]=true;shadow[key]=value;}
    }
    void finish(U v,bool live){
        if(live && !pending.load() && revision.load()==v)published=v;
        refs.store(0,std::memory_order_release);
    }
    bool acquire(U generation,unsigned id,U& v){
        auto n=refs.load();
        do {if(n>=writer-1)return false;}
        while(!refs.compare_exchange_weak(n,n+1));
        v=revision.load();
        if(!v || published!=v || epoch!=generation || identity!=id){
            release();return false;
        }
        return true;
    }
    bool matches(unsigned k,I value)const{return k<statistics && valid[k] && shadow[k]==value;}
    void release(){refs.fetch_sub(1);}
};
enum Phase:unsigned { Free,Owned,Offered,Running,Done,Abandoned };
struct Ticket {
    std::atomic<unsigned> phase{};
    bool take(unsigned from,unsigned to){return phase.compare_exchange_strong(from,to);}
    bool claim(){return take(Free,Owned);}
    bool start(){return take(Offered,Running);}
    bool finish(){return take(Running,Done);}
    // If true, only the worker can retire the request and its references.
    bool cancel(bool* withdrawn=nullptr){
        for(;;){
            unsigned a=phase.load();
            if(a==Running){if(take(a,Abandoned))return true;}
            else if(a==Offered || a==Done){
                if(take(a,Owned)){
                    if(withdrawn)*withdrawn=a==Offered;
                    return false;
                }
            }
            else return a==Abandoned;
        }
    }
};
struct Feedback {
    U epoch{},host_ns{},device_ns{};
    unsigned warm{},checks{},declined{},skips{};
    bool blocked{};
    static U mean(U old,U delta){return old?(old*7+delta)/8:delta;}
    void local(U ns){host_ns=mean(host_ns,ns);if(warm<8)++warm;}
    void sample(U ns,bool late){
        device_ns=mean(device_ns,ns);
        if(late || !host_ns || device_ns*(blocked?135:110)>=host_ns*100){
            blocked=true; checks=0;
        }else if(blocked || warm==8){
            blocked=true;
            if(++checks>=3){blocked=false;checks=0;warm=9;}
        }
    }
    enum Route { Local, Probe, Device };
    Route route(U gen,bool pressure){
        if(epoch!=gen){*this={};epoch=gen;}
        if(pressure){++declined;return Local;}
        if(warm<8)return Local;
        if(!device_ns || blocked){
            if(!device_ns || (++skips%1024)==0)return Probe;
            return Local;
        }
        return Device;
    }
};
inline unsigned size_bin(unsigned n){
    return n<=8?0:n<=32?1:n<=128?2:n<=512?3:4;
}
} // namespace v3::dual
