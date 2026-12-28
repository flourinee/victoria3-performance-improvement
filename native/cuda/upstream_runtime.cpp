#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "upstream_driver.hpp"
#include "../scheduling/session_reset.hpp"
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <algorithm>
#include <iterator>
#include <cwchar>

extern "C" {
#define BRIDGE(x) void up_##x(); void up_##x##_end();
BRIDGE(market) BRIDGE(navy) BRIDGE(stats) BRIDGE(world) BRIDGE(growth) BRIDGE(factor)
#undef BRIDGE
void* v3_up_original[6]{};
void* v3_up_finish[6]{};
void* v3_up_resume[6]{};
}

namespace v3::upstream {
namespace {
using B=unsigned char;
using P=B*;
using A=std::atomic<U>;
struct Registers {
    U rax,rcx,rdx,r8,r9,r10,r11,rbx,rbp,rsi,rdi,r12,r13,r14,r15,sp;
};
static_assert(sizeof(Registers)==128 && offsetof(Registers,sp)==120);
P base{};
Mode mode{};
unsigned selection{};
unsigned ordinal{};
bool force_copy{};
std::atomic<bool> mapped_active{};
std::atomic<bool> online{};
std::atomic<int> failure{};
HANDLE wake{},logfile=INVALID_HANDLE_VALUE;
struct Counters {
    A seen{},checked{},rejected{},cpu{},gpu{},compared{},mismatch{},rows{},work{},reuse{},timeout{};
} totals[Count];
A h2d{},d2h{},epochs{};
Replies replies[2];
A factor_hits{},page_hits{};
template<class T> T read(const void* p,size_t off){
    return market_delta_fast::load_pod<T>(static_cast<const B*>(p)+off);
}
template<class T> void put(void* p,size_t off,T v){
    market_delta_fast::store_pod<T>(static_cast<B*>(p)+off,v);
}
bool live(U generation){
    return online.load(std::memory_order_acquire) && !failure.load() &&
        session_reset::generation()==generation &&
        !__atomic_load_n(base+0x5c9d578,__ATOMIC_ACQUIRE);
}

// One producer owns a slot until it hands the immutable numeric packet to the
// worker. A cancelled packet cannot be reused until the worker has retired it.
enum Phase:unsigned { Free, Held, Offered, Running, Complete, Cancelled };
struct Slot {
    std::atomic<unsigned> phase{};
    U generation{};
    Packet packet;
    Output expected,answer;
    unsigned state_ids[pages];
    bool compare{};
    U issued{};
    unsigned jobs{};
};
constexpr unsigned slots=max_group;
alignas(4096) Slot queue[slots]{};
std::atomic<unsigned> ticket{};
Slot* claim(U generation,bool scalar=false){
    unsigned start=ticket.fetch_add(1,std::memory_order_relaxed);
    // Leave matrix slots available during bursts of speculative scalar work.
    const unsigned first=scalar?12:0;
    for(unsigned i=0;i<slots-first;i++){
        Slot& s=queue[first+(start+i)%(slots-first)];
        unsigned free=Free;
        if(s.phase.compare_exchange_strong(free,Held)){
            s.generation=generation;
            return &s;
        }
    }
    return nullptr;
}
void mismatch(Kind kind){
    ++totals[kind].mismatch;
    failure.store(-10-int(kind));
}
U clock_ticks(){
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);return U(t.QuadPart);
}
U frequency{};
std::atomic<bool> notified{},occupied{};
A waves{},grouped{},largest{},skipped{},tail_words{},mapped_bytes{};
A delay[Count]{};
bool verification(){return mode==Verify || mode==FusedVerify;}
bool fused(){return mode==FusedVerify || mode==Fused || mode==Gated;}
void publish(Slot& s){
    const auto k=s.packet.s.kind;
    const auto t=(clock_ticks()-s.issued)*1000000000ULL/frequency;
    const auto old=delay[k].load();
    delay[k].store(old?(7*old+t)/8:t);
    if(s.compare){
        if(live(s.generation)){
            ++totals[k].compared;
            if(std::memcmp(s.answer.y,s.expected.y,s.packet.s.outputs()*sizeof(I)))mismatch(k);
            else if(k>=Growth)replies[k-Growth].publish(s.packet,s.answer,s.generation);
        }
        s.phase.store(Free);
    }else{
        unsigned running=Running;
        if(!s.phase.compare_exchange_strong(running,Complete))s.phase.store(Free);
    }
}

DWORD WINAPI service(void*){
    Device gpu;
    Group group;
    if(!gpu.init(ordinal)){failure.store(gpu.d.error?gpu.d.error:-2);return 1;}
    if(fused() && !group.init(gpu.d,queue,sizeof(queue),force_copy)){failure.store(-20);return 1;}
    mapped_active.store(group.mapped!=0);
    online.store(true);
    for(;;){
        if(WaitForSingleObject(wake,INFINITE)!=WAIT_OBJECT_0){failure.store(-3);return 1;}
        notified.store(false);
        occupied.store(true);
        Work wave{};
        Slot* ready[slots];
        Slot* ordinary[slots];
        unsigned n=0,other=0;
        for(auto& s:queue){
            unsigned a=Offered;
            if(!s.phase.compare_exchange_strong(a,Running))continue;
            auto shape=s.packet.s;
            if(!live(s.generation)){publish(s);continue;}
            if(!fused() || !mappable(shape)){ordinary[other++]=&s;continue;}
            ready[n]=&s;
            wave.parts[n++]={&s.packet,&s.answer,s.jobs};
            if(group.mapped)mapped_bytes+=offsetof(Packet,x)+8*(shape.words()+shape.outputs());
        }
        if(n){
            // Never reclaim in-flight pages on a failed synchronization.
            // A failed worker is terminal for this session.
            if(!group.submit(gpu.d,wave,n,false)){failure.store(-21);return 1;}
            h2d+=group.sent;d2h+=group.received;
            ++waves;grouped+=n;
            if(largest.load()<n)largest.store(n);
            for(unsigned i=0;i<n;i++)publish(*ready[i]);
        }
        for(unsigned i=0;i<other;i++){
            auto& s=*ordinary[i];
            auto& p=s.packet;
            if(live(s.generation) && s.phase.load()!=Cancelled){
                if(!gpu.run(p,s.answer,s.generation,p.s.kind==Market?s.state_ids:nullptr)){
                    failure.store(gpu.d.error?gpu.d.error:-4);return 1;
                }
                h2d+=gpu.sent;d2h+=gpu.received;
                factor_hits.store(gpu.factors.hit);
                page_hits.store(gpu.pages_host->hits);
            }
            publish(s);
        }
        occupied.store(false);
    }
}
void offer(Slot& s,bool verify){
    s.compare=verify;
    s.jobs=verify || !fused() || !mappable(s.packet.s) ? s.packet.s.jobs():head_size(s.packet.s);
    s.issued=clock_ticks();
    s.phase.store(Offered);
    if(!notified.exchange(true))SetEvent(wake);
}
// Ownership stays with the caller until it has applied or declined its local
// result. Only after that may a late worker reclaim the packet.
void retire(Slot& s){
    unsigned state=s.phase.load();
    for(;;){
        if(state==Complete || state==Held){s.phase.store(Free);return;}
        if(state!=Offered && state!=Running)return;
        if(s.phase.compare_exchange_strong(state,state==Offered?Free:Cancelled))return;
    }
}
bool receive(Slot& s,Kind k){
    offer(s,false);
    const auto shape=s.packet.s;
    const auto until=s.issued+(frequency*(fused()?50:250)+999999)/1000000;
    if(s.jobs<shape.jobs()){
        for(unsigned i=shape.jobs();i>s.jobs;--i)
            calculate(s.packet,nullptr,s.expected,i-1);
        tail_words+=shape.jobs()-s.jobs;
    }
    for(;;){
        if(s.phase.load()==Complete){
            if(s.jobs<shape.jobs())
                std::memcpy(s.answer.y+s.jobs,s.expected.y+s.jobs,(shape.jobs()-s.jobs)*8);
            return true;
        }
        if(!live(s.generation) || clock_ticks()>=until){
            ++totals[k].timeout;
            return false;
        }
        _mm_pause();
    }
}
struct Matrix {
    Slot* slot{};
    U stack{},epoch{};
    P destination{};
    P dst[6]{};
    unsigned length[6]{};
    unsigned index[max_targets]{};
    unsigned keys[max_targets]{};
    P resolved[max_candidates]{};
    P goods[128]{};
    unsigned n{},goods_count{};
};
thread_local Matrix pending[4]{};
// No allocations on the simulation path. Each packet has at most one CPU
// reader, even if CUDA finishes after the consumer has left.
First scratch[slots][max_words]{};
using Resolve=P(WINAPI*)(const unsigned*);
using Manager=P*(WINAPI*)();
bool market(Matrix& w,Registers& r){
    auto market=P(r.r15), db=P(r.rbx);
    if(read<P>(P(r.sp),0x68)!=base+0x10847cc || !market || !db || read<int>(db,0xf08))return false;
    const unsigned cols=read<unsigned>(db,0x8c), count=read<unsigned>(market,0x7bc);
    auto defs=read<P*>(db,0x80);
    auto ids=read<unsigned*>(market,0x7b0);
    auto dst=read<P>(market,0x850);
    if(!cols || cols>128 || !count || count>max_words/cols || !defs || !ids || !dst ||
       read<unsigned>(market,0x85c)!=cols || !read<P>(base,0x5c3fa90))return false;
    for(unsigned i=0;i<cols;i++)
        if(!defs[i] || read<unsigned>(defs[i],0x10)!=i)return false;
    auto& p=w.slot->packet;
    p.s={Market,count,cols,0};w.destination=dst;
    for(unsigned i=0;i<count;i++){
        auto state=reinterpret_cast<Resolve>(base+0x735760)(ids+i);
        if(!state || state==read<P>(base,0x5ca9008) || read<unsigned>(state,8)!=ids[i])return false;
        if(count<=pages)w.slot->state_ids[i]=ids[i];
        auto x=read<P>(state,0xaf8);
        const auto n=read<unsigned>(state,0xb04);
        if(n>128 || (n && !x) || x==dst)return false;
        const auto k=std::min(n,cols);
        if(k)std::memcpy(p.x+i*cols,x,8*k);
        std::fill(p.x+i*cols+k,p.x+(i+1)*cols,0);
    }
    totals[Market].reuse+=U(count)*(cols-1);
    return true;
}

bool navy(Matrix& w,Registers& r){
    auto context=P(r.r14),targets=P(r.rbx);
    auto country=read<P>(P(r.sp),0x58);
    unsigned n=read<unsigned>(context,0xe4), c=read<unsigned>(context,0x54);
    auto choices=read<P>(context,0x48),db=read<P>(base,0x5cac5a8);
    if(read<P>(P(r.sp),0xc8)!=base+0x165c276 || !n || n>max_targets || !c ||
       c>max_candidates || !country || !targets || !choices || !db || r.r13!=r.rbx+n*184)return false;
    auto& p=w.slot->packet;
    w.destination=targets;
    unsigned nr=0,nk=0;
    p.x[0]=I(r.rbp);
    for(unsigned i=0;i<n;i++){
        P row=targets+184*i;
        if(read<int>(row,0)==-1)continue;
        const unsigned key=read<unsigned short>(row,0x98);
        int key_index=-1;
        if(key!=65535){
            unsigned k=0;
            while(k<nk && w.keys[k]!=key)++k;
            if(k==nk)w.keys[nk++]=key;
            key_index=int(k);
        }
        const auto* list=read<P>(row,0x80);
        auto count=read<unsigned>(row,0x8c);
        if(count>65536 || (count && !list))return false;
        unsigned sum=0;
        for(unsigned j=0;j<count;++j)sum+=1u+read<unsigned short>(list,j*4+2);
        I* t=p.x+1+2*c+3*nr;
        t[0]=key_index;
        reinterpret_cast<I*(WINAPI*)(I*,int)>(base+0x1542990)(t+1,int(sum));
        unsigned old=read<unsigned>(row,0x78);
        t[2]=old==~0u?-1:I(old);
        w.index[nr++]=i;
    }
    p.s={Navy,nr,c,nk};
    if(!p.s.words())return false;
    P data=read<P>(db,0x20);
    if(!data)return false;
    for(unsigned j=0;j<c;j++){
        const unsigned id=read<unsigned>(choices,32*j);
        const auto pos=id&0xffffff;
        if(pos>=read<unsigned>(db,0x2c))return false;
        P entry=data+16*pos;
        P obj=read<P>(entry,8);
        if(!obj || read<unsigned>(entry,4)!=(id&0xff000000) || read<unsigned>(obj,8)!=id ||
           !reinterpret_cast<bool(WINAPI*)(P)>(read<P>(read<P>(obj,0),8))(obj))return false;
        w.resolved[j]=obj;
        p.x[1+2*j]=I(id);
        p.x[2+2*j]=read<I>(choices,32*j+8);
    }
    using Lookup=I*(WINAPI*)(P,I*,P,unsigned short);
    for(unsigned k=0;k<nk;k++)
        for(unsigned j=0;j<c;j++)
            reinterpret_cast<Lookup>(base+0x931070)(country,p.x+p.s.matrix()+k*c+j,
                                                     w.resolved[j],static_cast<unsigned short>(w.keys[k]));
    totals[Navy].reuse+=U(nr-nk)*c;
    return true;
}

constexpr unsigned scalars[]={8,16,24,32,40,48,112,120,160,176,128,168,56,64,72,96,104,80,88,152,136};
constexpr unsigned vectors_at[]={208,232,256,184,280};

bool stats(Matrix& w,Registers& r){
    P a=P(r.rcx),b=P(r.rdx);
    if(!a || !b || a==b || read<P>(P(r.sp),0x68)!=base+0x919823)return false;
    w.destination=a;
    unsigned n=std::size(scalars);
    for(unsigned v=0;v<std::size(vectors_at);v++){
        unsigned off=vectors_at[v];
        unsigned size=std::min(read<unsigned>(a,off+12),read<unsigned>(b,off+12));
        P x=read<P>(a,off),y=read<P>(b,off);
        if(size>max_out-n || (size && (!x || !y || x==y)))return false;
        w.dst[v]=x;w.length[v]=size;n+=size;
    }
    auto& p=w.slot->packet;
    p.s={Stats,2,n,0};
    for(P src:{a,b}){
        I* x=p.x+(src==a?0:n);
        for(auto off:scalars)*x++=read<I>(src,off);
        for(unsigned v=0;v<std::size(vectors_at);v++){
            if(w.length[v])std::memcpy(x,read<P>(src,vectors_at[v]),w.length[v]*8);
            x+=w.length[v];
        }
    }
    return true;
}

// Skip the two native merge loops only for nonnegative dense-backed maps
// with no auxiliary orders. Insert through the original goods-map operation.
bool world(Matrix& w,Registers& r){
    P state=P(r.rax),target=P(r.rdi);
    auto n=read<unsigned>(state,0x454);
    auto rows=read<P*>(state,0x448);
    if(!rows || !n)return false;
    P* mgr=reinterpret_cast<Manager>(base+0x7d0400)();
    if(!mgr || !*mgr || read<int>(*mgr,0xf08))return false;
    auto count=read<unsigned>(*mgr,0x8c);
    auto defs=read<P*>(*mgr,0x80);
    if(!count || count>128 || !defs)return false;
    for(unsigned j=0;j<count;++j){
        if(!defs[j] || read<unsigned>(defs[j],0x10)!=j)return false;
        w.goods[j]=defs[j];
    }
    w.goods_count=count;
    w.destination=target;
    auto& p=w.slot->packet;
    unsigned used=0;
    for(unsigned d=0;d<2;++d){
        P dst=target+0xf0+80*d;
        if(read<int>(dst,0x14) || read<U>(dst,0x20) || read<U>(dst,0x28) ||
           read<int>(dst,0x3c) || read<int>(dst,0x48))return false;
    }
    for(unsigned i=0;i<n;i++){
        if(!rows[i])return false;
        P x=rows[i]+0x48,y=rows[i]+0xe8;
        if(read<int>(x,0x3c) || read<int>(y,0x3c))return false;
        if(!(read<U>(x,32)|read<U>(x,40)|read<U>(y,32)|read<U>(y,40)))continue;
        if(used>=max_words/(count*2))return false;
        auto* dst=p.x+used*(count*2);
        std::fill_n(dst,count*2,0);
        for(P src:{x,y}){
            P data=read<P>(src,8);
            for(unsigned word=0;word<2;word++){
                U bits=read<U>(src,32+8*word);
                while(bits){
                    unsigned j=word*64+unsigned(__builtin_ctzll(bits));
                    if(j>=count || !data || j>=read<unsigned>(src,0x14))return false;
                    I val=read<I>(data,8*j);
                    if(val<0 || U(val)>U(INT64_MAX)/n)return false;
                    dst[j]=val;bits&=bits-1;
                }
            }
            dst+=count;
        }
        ++used;
    }
    p.s={World,used,count*2,0};
    return used!=0;
}

bool deliver(Kind k,Matrix& w,const Output& out,Registers& r,bool write){
    const auto& s=w.slot->packet.s;
    const I* y=out.y;
    P dest=w.destination;
    if(k==Market){
        if(!write)return !std::memcmp(dest,y,8*s.cols);
        std::memcpy(dest,y,8*s.cols);
        r.rax=U(dest);
    }else if(k==Navy){
        for(unsigned i=0;i<s.rows;i++){
            P row=dest+184*w.index[i];
            if(write)put(row,0x78,unsigned(y[i]));
            else if(read<unsigned>(row,0x78)!=unsigned(y[i]))return false;
        }
        if(write)r.rax=r.r13;
    }else if(k==Stats){
        for(auto off:scalars){
            if(write)put(dest,off,*y);
            else if(read<I>(dest,off)!=*y)return false;
            ++y;
        }
        for(unsigned j=0;j<std::size(vectors_at);j++){
            if(!w.length[j])continue;
            if(write)std::memcpy(w.dst[j],y,8*w.length[j]);
            else if(std::memcmp(w.dst[j],y,8*w.length[j]))return false;
            y+=w.length[j];
        }
    }else{
        using Add=void(WINAPI*)(P,P,I);
        for(unsigned d=0;d<2;d++){
            P dst=dest+0xf0+80*d;
            for(unsigned j=0;j<w.goods_count;++j){
                auto val=*y++;
                if(write){
                    if(val)reinterpret_cast<Add>(base+0x148acc0)(dst,w.goods[j],val);
                }else{
                    const bool present=read<U>(dst,32+8*(j/64))&(U(1)<<(j%64));
                    if(present!=(val!=0) || (present && read<I>(read<P>(dst,8),8*j)!=val))return false;
                }
            }
        }
        if(write)r.rax=U(dest+0x140);
    }
    return true;
}

bool admitted(Kind k,Registers& r){
    if(k==Stats || k>=Growth)return false;
    U n=0,c=0;
    if(k==Navy){
        n=read<unsigned>(P(r.r14),0xe4);
        c=read<unsigned>(P(r.r14),0x54);
    }else if(k==Market){
        n=read<unsigned>(P(r.r15),0x7bc);
        c=read<unsigned>(P(r.rbx),0x8c);
    }else{
        n=read<unsigned>(P(r.rax),0x454);
        c=256; // upper bound before resolving either goods map
    }
    auto recent=delay[k].load();
    if(!recent)recent=n*c>4096?50000:15000;
    return admit(k,n,c,recent,occupied.load() || notified.load());
}
bool matrix(Kind k,Registers& r,bool after,U epoch){
    auto& w=pending[k];
    auto& t=totals[k];
    if(after){
        if(!w.slot || w.stack!=r.sp)return false;
        Slot& s=*w.slot;
        if(live(w.epoch)){
            if(deliver(k,w,s.expected,r,false))++t.checked;
            else mismatch(k);
        }else ++epochs;
        w.slot=nullptr;
        if(live(w.epoch))offer(s,true);
        else s.phase.store(Free);
        return false;
    }
    ++t.seen;
    if(w.slot || !live(epoch)){++t.rejected;return false;}
    if(mode==Gated && !admitted(k,r)){++t.rejected;++skipped;return false;}
    // With only two operands the stats copy is usually more expensive than
    // native SIMD. No packing on the adaptive path.
    if(mode==Adaptive && k==Stats){++t.rejected;return false;}
    w.slot=claim(epoch);
    if(!w.slot){++t.rejected;return false;}
    w.epoch=epoch;w.stack=r.sp;
    Slot& s=*w.slot;
    bool ok=k==Market?market(w,r):k==Navy?navy(w,r):k==Stats?stats(w,r):world(w,r);
    if(!ok || !valid(s.packet) || !live(epoch)){
        w.slot=nullptr;s.phase.store(Free);++t.rejected;
        return false;
    }
    auto shape=s.packet.s;
    t.rows+=shape.rows;t.work+=U(shape.rows)*shape.cols;
    bool device=!verification() && (fused() || device_worthwhile(shape,mode));
    if(device){
        if(!receive(s,k)){
            device=false;
            if(live(epoch)){
                if(k==Navy)cpu(s.packet,scratch[&s-queue],s.expected);
                else for(unsigned i=0;i<s.jobs;i++)calculate(s.packet,nullptr,s.expected,i);
            }
        }
    }else{
        cpu(s.packet,scratch[&s-queue],s.expected);
        if(verification())return false;
    }
    const bool apply=live(epoch);
    if(apply){
        deliver(k,w,device?s.answer:s.expected,r,true);
        if(device)++t.gpu;
        else ++t.cpu;
    }else ++epochs;
    w.slot=nullptr;
    retire(s);
    return apply;
}


struct Scalar {
    U stack,epoch;
    P block,pop;
    I words[10],result[6],old[2];
    unsigned count;
    bool hit;
    I sample[scalar_batch*10],reference[scalar_batch*6];
};
thread_local Scalar sample[2]{};
void collect_scalar(Kind k, Scalar& w,U epoch){
    const unsigned in=k==Modifier?3:10, out=k==Modifier?1:6;
    std::memcpy(w.sample+in*w.count,w.words,8*in);
    std::memcpy(w.reference+out*w.count,w.result,8*out);
    if(++w.count==scalar_batch){
        if(auto* q=claim(epoch,true)){
            q->packet.s={k,scalar_batch,0,0};
            std::memcpy(q->packet.x,w.sample,8*in*w.count);
            std::memcpy(q->expected.y,w.reference,8*out*w.count);
            offer(*q,true);
        }else ++totals[k].rejected;
        w.count=0;
    }
}
bool scalar(Kind k,Registers& r,bool after,U epoch){
    auto& t=totals[k];
    auto& w=sample[k-Growth];
    if(after){
        if(!w.stack || w.stack!=r.sp)return false;
        w.stack=0;
        if(!live(w.epoch)){++epochs;w.count=0;return false;}
        bool equal=true;
        if(k==Modifier)equal=I(r.rdx)==w.result[0];
        else{
            equal=!std::memcmp(w.block+16,w.result,32) &&
                  read<I>(w.block,56)==plus(w.old[0],w.result[4]) &&
                  read<I>(w.block,64)==plus(w.old[1],w.result[5]) &&
                  !std::memcmp(w.words,w.pop,16);
        }
        if(!equal){mismatch(k);return false;}
        ++t.checked;
        if(!w.hit)collect_scalar(k,w,epoch);
        return false;
    }
    if(w.stack || !live(epoch))return false;
    if(mode==Gated){++skipped;return false;}
    ++t.seen;
    if(w.epoch!=epoch)w.count=0;
    w.epoch=epoch;
    const bool cache=verification() || mode==Gpu || mode==Fused;
    if(k==Modifier){
        // H is the engine's published lookup result. Never keep a bucket
        // pointer or infer a publication from the node's dirty byte.
        w.words[0]=read<I>(P(r.rbp-128),0);
        w.words[1]=read<I>(P(r.rbp),0x180);
        w.words[2]=read<I>(P(r.rbp),0x170);
        w.hit=cache && replies[Modifier-Growth].read(w.words,w.result,3,1,epoch);
        if(!w.hit)w.result[0]=fixed_mul_100k(w.words[0],plus(w.words[1],w.words[2]));
    }else{
        w.block=P(r.rbp);w.pop=P(r.rax);
        if(!w.block || !w.pop || r.r12!=U(F) || r.rsi!=0xffffffff ||
           read<U>(P(r.sp),0xc0)!=r.r13 || U(F)-r.r15!=r.r13){++t.rejected;return false;}
        GrowthInput g{read<I>(w.pop,0),read<I>(w.pop,8),read<I>(P(r.sp),64),read<I>(P(r.sp),72),
                      read<I>(P(r.sp),48),read<I>(P(r.sp),56),I(r.r15),I(r.r13),I(r.rdi),I(r.rbx)};
        std::memcpy(w.words,&g,sizeof g);
        w.hit=cache && replies[0].read(w.words,w.result,10,6,epoch);
        if(!w.hit){
            const auto z=grow(g);
            std::memcpy(w.result,&z,sizeof z);
        }
        w.old[0]=read<I>(w.block,56);w.old[1]=read<I>(w.block,64);
    }
    if(w.hit)++t.reuse;
    if(verification()){w.stack=r.sp;return false;}
    if(cache && !w.hit)collect_scalar(k,w,epoch);
    if(!live(epoch))return false;
    if(k==Modifier)r.rdx=U(w.result[0]);
    else{
        if(std::memcmp(w.pop,w.words,16)){++t.rejected;return false;}
        put(w.block,56,plus(w.old[0],w.result[4]));
        put(w.block,64,plus(w.old[1],w.result[5]));
        std::memcpy(w.block+16,w.result,32);
    }
    if(w.hit)++t.gpu;else ++t.cpu;
    return true;
}

using Entry=void(*)();
constexpr Entry begin[Count]={up_market,up_navy,up_stats,up_world,up_growth,up_factor};
constexpr Entry end[Count]={up_market_end,up_navy_end,up_stats_end,up_world_end,up_growth_end,up_factor_end};
struct Sig {unsigned off;const char (&bytes)[25];};
constexpr Sig sites[]={
    {0x1050e07,"\x4c\x8b\xb3\x80\x00\x00\x00\x48\x63\x83\x8c\x00\x00\x00\x4d\x8d\x2c\xc6\x4d\x3b\xf5\x74\x75\x66"},
    {0x16a07e1,"\x48\x8b\x44\x24\x40\x4c\x8d\xab\x98\x00\x00\x00\x48\x89\xb4\x24\xb0\x00\x00\x00\xb9\xff\xff\xff"},
    {0xe9609a,"\x48\x8b\x42\x08\x48\x8b\xf1\x48\x01\x41\x08\x4c\x8b\xf2\x48\x8b\x42\x10\x48\x01\x41\x10\x48\x8b"},
    {0xd17965,"\x48\x8b\x98\x48\x04\x00\x00\x48\x63\x80\x54\x04\x00\x00\x48\x8d\x34\xc3\x48\x3b\xde\x74\x55\x48"},
    {0xe7cebe,"\x48\x89\x84\x24\xb0\x00\x00\x00\x48\x8b\x48\x08\x48\x03\x08\x4c\x69\xc9\xa0\x86\x01\x00\x4c\x8b"},
    {0xe714aa,"\x48\x8b\x95\x70\x01\x00\x00\x48\x03\x95\x80\x01\x00\x00\x4c\x8b\x4d\x80\x48\x8d\x0c\x1a\x48\x3b"},
    {0x1050e93,"\x4c\x8d\x5c\x24\x40\x49\x8b\x5b\x38\x49\x8b\x6b\x40\x49\x8b\x73\x48\x49\x8b\xe3\x41\x5f\x41\x5e"},
    {0x16a0c91,"\x4c\x8b\xbc\x24\x90\x00\x00\x00\x4c\x8b\xa4\x24\xa0\x00\x00\x00\x48\x8b\xbc\x24\xa8\x00\x00\x00"},
    {0xe962f7,"\x49\x8d\x96\x30\x01\x00\x00\x48\x8d\x8e\x30\x01\x00\x00\xe8\x36\xbf\xff\xff\x49\x8d\x96\x58\x01"},
    {0xd179c7,"\x4c\x8b\x74\x24\x48\x48\x8b\x6c\x24\x40\x48\x8b\x5c\x24\x50\x48\x8b\x74\x24\x58\x48\x83\xc4\x30"},
    {0xe7d803,"\x48\x83\xc4\x68\x41\x5f\x41\x5e\x41\x5d\x41\x5c\x5f\x5e\x5d\x5b\xc3\xcc\xcc\xcc\xcc\xcc\xcc\xcc"},
    {0xe71547,"\x49\x89\x17\x49\x8b\xc7\x48\x8b\x9c\x24\x78\x02\x00\x00\xc5\xf8\x28\xb4\x24\x20\x02\x00\x00\x48"},
    {0x16a0cb1,"\x48\x8b\xac\x24\xd8\x00\x00\x00\x4c\x8b\xac\x24\x98\x00\x00\x00\x48\x81\xc4\xb8\x00\x00\x00\x41"},
    {0xd179d1,"\x48\x8b\x5c\x24\x50\x48\x8b\x74\x24\x58\x48\x83\xc4\x30\x5f\xc3\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc"},
    {0x735760,"\x48\x83\xec\x58\x48\x8b\x05\x25\xa3\x50\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b"},
    {0x931070,"\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x48\x8b\x99\x98\x06\x00\x00\x4c\x8b\xda\x48\x63\xb9\xa4"},
    {0x1542990,"\x4c\x8b\xc9\x85\xd2\x7f\x0b\x48\xc7\x01\xa0\x86\x01\x00\x48\x8b\xc1\xc3\x4c\x8b\x15\xcf\xfb\x6f"},
    {0x148acc0,"\x4d\x85\xc0\x0f\x84\xc5\x00\x00\x00\x53\x57\x48\x83\xec\x28\x48\x8b\xf9\x4c\x89\x7c\x24\x20\x4c"},
    {0x7d0400,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x41\x54\x41\x55\x41\x56\x41\x57"},
    {0xe7cc04,"\x48\x8b\x1d\x2d\x7d\xdc\x04\x48\x8b\xfb\x48\x3b\xf3\x48\x0f\x4c\xfe\x45\x8b\xdc\x4d\x2b\xde\x4c"},
    {0x16a0954,"\x49\x8b\x4f\x08\xb8\xff\xff\x00\x00\x66\x3b\xe8\x0f\x84\xd7\x01\x00\x00\x45\x0f\xb7\x4d\x00\x48"},
    {0x16a0c4f,"\x48\x3b\xf2\x4d\x0f\x4e\xe2\x41\x8b\x04\x24\x41\x89\x45\xe0\x4c\x8b\xb4\x24\xd0\x00\x00\x00\x48"},
    {0x1050e4b,"\xe8\x10\x49\x6e\xff\x48\x63\x4e\x10\x85\xc9\x78\x15\x3b\x88\x04\x0b\x00\x00\x7d\x0d\x48\x8b\x80"},
    {0xd179a0,"\x48\x8b\x3b\x48\x8b\xcd\x48\x8d\x57\x48\xe8\x81\x36\x77\x00\x48\x8d\x97\xe8\x00\x00\x00\x49\x8b"},
    {0xe7d219,"\x49\x3b\xfc\x0f\x8c\xca\x02\x00\x00\xbe\x33\xf3\x04\xb5\x49\x8d\x04\x33\x49\xba\x66\xe6\x09\x6a"},
    {0xe7d7ce,"\x49\x69\x12\xa0\x86\x01\x00\x48\x2b\xd6\x49\x03\xd0\x79\x03\x48\x03\xf2\x49\x69\x52\x08\xa0\x86"},
    {0x165c266,"\xe8\x85\x27\x04\x00\x48\x8b\xd7\x48\x8b\xcb\xe8\xda\x44\x04\x00\x48\x8b\x9c\x24\xb8\x00\x00\x00"},
    {0x91980b,"\xe8\x50\xbf\xe1\xff\x48\x8d\x8d\xf0\x0d\x00\x00\x48\x8d\x90\x38\x12\x00\x00\xe8\x6d\xc8\x57\x00"},
    {0x10847bc,"\x1f\x44\x00\x00\x48\x63\xcb\x48\x8b\x0c\xce\xe8\x54\xc5\xfc\xff\xff\xc3\x3b\xdf\x75\xee\x48\x8b"},
};
constexpr unsigned resume[]={0x1050e93,0x16a0cb1,0xe962f7,0xd179d1,0xe7d803,0xe71547};
} // namespace

extern "C" int v3_up_boundary(unsigned k,Registers* frame,unsigned after) noexcept{
    const U epoch=session_reset::generation();
    return k<Growth?matrix(Kind(k),*frame,after,epoch):scalar(Kind(k),*frame,after,epoch);
}

bool prepare(B* image,bool selected) noexcept{
    wchar_t option[8]{};
    if(!selected || !GetEnvironmentVariableW(L"V3PERF_UPSTREAM",option,8))return true;
    if(option[0]<L'1' || option[0]>L'7' || option[1])return false;
    LARGE_INTEGER hz{};
    if(!QueryPerformanceFrequency(&hz) || hz.QuadPart<=0)return false;
    frequency=U(hz.QuadPart);
    mode=Mode(option[0]-L'0');
    const auto len=GetEnvironmentVariableW(L"V3PERF_UP_MASK",option,8);
    if(!len || len>2)return false;
    for(unsigned i=0;i<len;i++){
        if(option[i]<L'0' || option[i]>L'9')return false;
        selection=10*selection+unsigned(option[i]-L'0');
    }
    if(!selection || selection>63)return false;
    if(GetEnvironmentVariableW(L"V3PERF_UP_DEVICE",option,8)){
        if(option[0]<L'0' || option[0]>L'9' || option[1])return false;
        ordinal=unsigned(option[0]-L'0');
    }
    if(GetEnvironmentVariableW(L"V3PERF_UP_COPY",option,8)){
        if(option[0]!=L'1' || option[1] || !fused())return false;
        force_copy=true;
    }
    for(auto& s:sites)if(std::memcmp(image+s.off,s.bytes,24))return false;
    base=image;
    for(unsigned k=0;k<Count;k++){
        if(!(selection&(1u<<k)))continue;
        v3_up_resume[k]=image+resume[k];
        if(MH_CreateHook(image+sites[k].off,reinterpret_cast<void*>(begin[k]),&v3_up_original[k])!=MH_OK)
            return false;
        if(verification() && MH_CreateHook(image+sites[Count+k].off,
              reinterpret_cast<void*>(end[k]),&v3_up_finish[k])!=MH_OK)return false;
    }
    return true;
}
void start() noexcept{
    if(!base)return;
    wchar_t path[32768]{};
    const auto n=GetEnvironmentVariableW(L"V3PERF_TEST_TRACE",path,32768);
    if(!n || n>32750){failure=-6;return;}
    std::memcpy(path+n,L".upstream",sizeof(L".upstream"));
    logfile=CreateFileW(path,GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(logfile==INVALID_HANDLE_VALUE){failure=-7;return;}
    if(mode==Cpu){online=true;return;}
    wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!wake){failure=-8;return;}
    auto h=CreateThread(nullptr,0,service,nullptr,0,nullptr);
    if(!h)failure=-9;else CloseHandle(h);
}
void report() noexcept{
    if(logfile==INVALID_HANDLE_VALUE)return;
    char buf[2048];
    int n=std::snprintf(buf,sizeof(buf),"mode=%u mask=%u pid=%lu active=%u fail=%d stale=%llu h2d=%llu d2h=%llu",
        unsigned(mode),selection,GetCurrentProcessId(),unsigned(online.load()),failure.load(),
        epochs.load(),h2d.load(),d2h.load());
    const char* names[]={"market","navy","stats","world","growth","modifier"};
    for(unsigned i=0;i<Count && n>0 && unsigned(n)<sizeof(buf);i++){
        auto& t=totals[i];
        n+=std::snprintf(buf+n,sizeof(buf)-n," %s=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu",
            names[i],t.seen.load(),t.checked.load(),t.rejected.load(),t.cpu.load(),t.gpu.load(),
            t.compared.load(),t.mismatch.load(),t.rows.load(),t.work.load(),t.reuse.load(),t.timeout.load());
    }
    if(n<=0 || unsigned(n)>=sizeof(buf)-1)return;
    n+=std::snprintf(buf+n,sizeof(buf)-n," factor_hits=%llu page_hits=%llu waves=%llu grouped=%llu "
        "largest=%llu skipped=%llu tail=%llu mapped=%llu market_ns=%llu navy_ns=%llu stats_ns=%llu world_ns=%llu "
        "ordinal=%u uses_mapping=%u\n",
        factor_hits.load(),page_hits.load(),waves.load(),grouped.load(),largest.load(),skipped.load(),
        tail_words.load(),mapped_bytes.load(),delay[0].load(),delay[1].load(),delay[2].load(),delay[3].load(),
        ordinal,unsigned(mapped_active.load()));
    if(n<=0 || unsigned(n)>=sizeof(buf))return;
    DWORD done{};
    if(!WriteFile(logfile,buf,n,&done,nullptr) || done!=unsigned(n))failure=-5;
}
} // namespace v3::upstream
