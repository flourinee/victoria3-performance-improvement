#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "census_runtime.hpp"
#include "census_sites.hpp"
#include "dual_policy.hpp"
#include "../cuda/census_driver.hpp"
#include "../cuda/census_bank_driver.hpp"
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <memory>

extern "C" {
void dual_3();void dual_end_3();void dual_11();void dual_14();void dual_end_14();
extern void* v3_dual_original[18];
extern void* v3_dual_finish[18];
extern void* v3_dual_resume[18];
}

namespace v3::census {
namespace {
using B=unsigned char;
using P=B*;
using A=std::atomic<U>;
using dual::Registers;
template<class T> T get(P p,std::ptrdiff_t off=0){return market_delta_fast::load_pod<T>(p+off);}
template<class T> void put(P p,T x){market_delta_fast::store_pod(p,x);}
using Invoke=U(WINAPI*)(P,P,P,P);
using Update=U(WINAPI*)(P);
using Resolve=P(WINAPI*)(const unsigned*);
Invoke setup{},execute{};
Update update{};
P image{};
Mode mode{};
bool masked(){return mode>=MaskCheck;}
bool audit(){return mode==Check || mode==MaskCheck;}
unsigned ordinal{};
bool copy{};
std::atomic<int> error{};
std::atomic<bool> online{};
A luid{},mapping{};
U frequency{};
U now(){LARGE_INTEGER t;QueryPerformanceCounter(&t);return U(t.QuadPart);}
U ns(U t){return (now()-t)*1000000000/frequency;}
bool live(U gen){
    return online.load() && !error.load() && session_reset::generation()==gen &&
        !__atomic_load_n(image+0x5c9d578,__ATOMIC_ACQUIRE);
}
struct Counters {
    A setup{},ranges{},states{},omitted{},packs{},rows{},values{},waves{},wide{},peak{},state_peak{},
      waits{},timeouts{},pack_ns{},driver_ns{},wait_ns{},bytes_in{},bytes_out{},stale{},
      seen{},prefix{},vectors{},classified{},selected{},rounded{},invalid{},checked{},mismatch{},
      candidates{},trimmed{},zero{},repair{},helpers{},parallel{},directory_ns{},dense_in{},dense_out{},sent_states{};
    A delta_words{},run_count{},spans{},type_hits{},read_rows{},suffix_rows{},qual_changed{};
    A saved_in{},saved_out{},alloc_failed{},cached{},patched{},reused{},retained{},skipped_jobs{},growth{},device_peak{};
} c;
void peak(A& a,U n){
    auto old=a.load();while(old<n && !a.compare_exchange_weak(old,n)){}
}
struct Batch {
    dual::Page lease;
    std::atomic<unsigned> token{},started{},finished{};
    unsigned serial{};
    U gen{},version{};
    P* list{};
    Input* in{};
    Output* out{};
    HANDLE wake{},done{};
} batch;
struct Compact {
    sparse::Hints hints;
    sparse::Work work;
    U hint_epoch{},started{},rows{},values{};
    struct Group {P lists;unsigned length;};
    struct Node {
        State state{};
        struct Span {P* data;unsigned length;};
        std::vector<Span> spans;
        bank::Part part;
        std::vector<Row> row;
        std::vector<unsigned> columns;
        std::vector<Prefix> reference;
        std::vector<I> rounded;
    };
    std::vector<Node> parts;
    P store{};P* list{};
    const unsigned* active{};
    P *sizes{},*categories{},*vectors{};
    U limit{};
    A original{},dropped{},zeros{},skipped{};
} compact;
// The preparation callback only issues a version. Read nothing until
// the first execution shard, when the actual state span is available.
U WINAPI issue(P a,P b,P d,P e){
    ++batch.token;++c.setup;
    return setup(a,b,d,e);
}

// Plain numeric columns of the already populated pop store. Never visit
// +0x1238 or +0x12c8 here: another shard can be rebuilding those right now.
P cell(P db,unsigned key,unsigned off,unsigned stride){
    auto chunks=get<P*>(db,off);
    if(!chunks || !chunks[key>>10])return nullptr;
    return chunks[key>>10]+U(key&1023)*stride;
}
bool read_row(Row& r,State& s,P pop,P db,P& raw){
    if(!pop || get<unsigned>(pop,0x40)!=s.id)return false;
    auto id=get<unsigned>(pop,8),key=id&0xffffff;
    auto bits=get<unsigned*>(db);
    if(!bits || key>=get<U>(db,0x18) || !(bits[key>>5]&(1u<<(key&31))))return false;
    auto size=cell(db,key,0x80,16),cat=cell(db,key,0x38,8),v=cell(db,key,0xf8,24);
    auto def=get<P>(pop,16);
    if(!size || !cat || !get<P>(cat) || !def || !v)return false;
    const auto category=get<unsigned>(get<P>(cat),0x100),type=get<unsigned>(def,16);
    if(category>=3 || type>=INT32_MAX || (!masked() && type>=types))return false;
    if(type>=s.columns)s.columns=type+1;
    auto n=get<unsigned>(v,12);
    raw=get<P>(v);
    if(n>INT32_MAX || (!masked() && n>types) || (n && !raw))return false;
    r={get<I>(size),get<I>(size,8),get<I>(pop,0x38),id,type,category,0,n};
    return true;
}
bool append(Input& in,State& s,P pop,P db){
    P raw{};
    if(in.rows==max_rows || !read_row(in.row[in.rows],s,pop,db,raw))return false;
    auto& r=in.row[in.rows++];
    if(r.length>max_values-in.values)return false;
    r.first=in.values;
    if(r.length)std::memcpy(in.x+in.values,raw,r.length*sizeof(I));
    in.values+=r.length;
    return true;
}
bool lookup_groups(State& s,P st,P store,Compact::Group& result){
    if(!st)return false;
    s.id=get<unsigned>(st,8);
    auto key=s.id&0xffffff;
    auto lookup=get<P>(store,0xa8),entries=get<P>(store,0xc0);
    if(!lookup || !entries || key>=get<unsigned>(store,0xb4))return false;
    auto slot=lookup+8*key;
    auto i=get<unsigned>(slot,4);
    if(get<unsigned>(slot)!=s.id || i>=get<unsigned>(store,0xcc))return false;
    auto entry=entries+U(i)*32;
    auto lists=get<P>(entry);
    auto groups=get<unsigned>(entry,12);
    if(!get<B>(entry,24) || !lists || groups>INT32_MAX || (!masked() && groups>types))return false;
    result={lists,groups};
    return true;
}
bool collect(Input& in,State& s,P st,P store,P db){
    Compact::Group source{};
    if(!lookup_groups(s,st,store,source))return false;
    auto lists=source.lists;auto groups=source.length;
    for(unsigned j=0;j<groups;j++){
        auto head=lists+24*j;
        auto n=get<unsigned>(head,12);
        auto pops=get<P*>(head);
        if(n>max_rows-in.rows || (n && !pops))return false;
        for(unsigned k=0;k<n;k++)if(!append(in,s,pops[k],db))return false;
    }
    return true;
}
P world_store(P* list,unsigned n,P& db){
    auto root=get<P>(image,0x5c70d70);db=get<P>(image,0x5cacfa0);
    if(!db || !root || !get<P>(root,0x608))return nullptr;
    auto world=get<P>(get<P>(root,0x608),0x120);
    if(!world || get<P*>(world,0x1c78)!=list || get<unsigned>(world,0x1c84)!=n)return nullptr;
    return world+0x1580;
}
bool pack(P* list,unsigned n){
    P db{};
    auto store=world_store(list,n,db);
    if(!store)return false;
    auto& in=*batch.in;
    in.states=n;in.rows=in.values=0;
    for(unsigned j=0;j<n;j++){
        auto& s=in.state[j];s={0,in.rows,0,0};
        unsigned before=in.values;
        if(!collect(in,s,list[j],store,db)){
            in.rows=s.first;in.values=before;s.columns=0;
            ++c.omitted;continue;
        }
        s.count=in.rows-s.first;
        peak(c.state_peak,s.count);
    }
    return in.valid();
}
void complete(bool ok){
    auto id=batch.serial;
    batch.lease.finish(batch.version,ok && live(batch.gen) && batch.token==id);
    batch.finished=id;SetEvent(batch.done);
}
// The lease covers this directory, the staging copies and all engine
// readers. Only the claimed state's owner builds its local columns.
bool directory(P* list,unsigned n,U gen){
    auto& m=compact;
    P db{};
    m.store=world_store(list,n,db);
    if(!m.store)return false;
    m.list=list;m.active=get<unsigned*>(db);m.limit=get<U>(db,0x18);
    m.sizes=get<P*>(db,0x80);m.categories=get<P*>(db,0x38);m.vectors=get<P*>(db,0xf8);
    if(!m.active || !m.limit || !m.sizes || !m.categories || !m.vectors)return false;
    if(gen!=m.hint_epoch){m.hints.clear();m.hint_epoch=gen;}
    m.original=0;m.dropped=0;m.zeros=0;m.skipped=0;
    m.parts.resize(n);
    return true;
}
struct Counts {
    U original{},dropped{},zeros{},skipped{},largest{};
    U spans{},type_hits{},read_rows{},delta_words{},suffix_rows{},qual_changed{};
};
bool gather(unsigned j,Counts& totals){
    auto& m=compact;
    auto& b=m.parts[j];
    auto& s=b.state;
    auto& p=b.part;
    s={};b.spans.clear();
    struct Release {Compact::Node& node;~Release(){node.spans.clear();}} release{b};
    Compact::Group groups{};
    if(!lookup_groups(s,m.list[j],m.store,groups))return false;
    // The owner reads each native header once. There is no serial pre-walk.
    for(unsigned k=0;k<groups.length;++k){
        auto head=groups.lists+24*U(k);
        auto length=get<unsigned>(head,12);
        if(!length)continue;
        auto list=get<P*>(head);
        if(!list || length>INT32_MAX-s.count)return false;
        b.spans.push_back({list,length});s.count+=length;
    }
    p.reset(s.id,s.count);
    b.row.resize(s.count);b.columns.clear();
    if(!s.count)return true;
    unsigned pos=0;
    U full=0,dropped=0;
    unsigned active_word=~0u,active_bits=0,page=~0u;
    P sizes{},categories{},vectors{};
    for(auto span:b.spans){
        ++totals.spans;
        P last_def{};unsigned type=0;bool excluded=false;
        for(unsigned i=0;i<span.length;++i,++pos){
            auto pop=span.data[i];
            if(!pop || get<unsigned>(pop,0x40)!=s.id)return false;
            const unsigned id=get<unsigned>(pop,8),key=id&0xffffff;
            if(key>=m.limit)return false;
            if(active_word!=key/32){active_word=key/32;active_bits=m.active[active_word];}
            if(!(active_bits&(1u<<(key&31))))return false;
            if(page!=key/1024){
                page=key/1024;sizes=m.sizes[page];categories=m.categories[page];vectors=m.vectors[page];
                if(!sizes || !categories || !vectors)return false;
            }
            auto def=get<P>(pop,16);
            if(!def)return false;
            if(last_def!=def){
                last_def=def;type=get<unsigned>(def,16);
                if(type>=groups.length)return false;
                excluded=(get<B>(def,0x40)&2)!=0;
                s.columns=std::max(s.columns,type+1);
            }else ++totals.type_hits;
            const auto slot=key%1024;
            auto category=get<P>(categories,slot*8);
            if(!category)return false;
            auto cat=get<unsigned>(category,0x100);
            auto vector=vectors+slot*24;
            const auto length=get<unsigned>(vector,12);
            if(cat>=3 || length>INT32_MAX)return false;
            auto size=sizes+slot*16;
            auto& r=b.row[pos];
            r={get<I>(size),get<I>(size,8),get<I>(pop,0x38),id,type,cat,unsigned(b.columns.size()),length};
            p.encode(pos,r);++totals.read_rows;
            auto mask=m.hints.candidates(id,length,excluded);
            full+=length;
            dropped+=std::min(64u,length)-sparse::count(mask);
            if(excluded){if(length>64)dropped+=length-64;continue;}
            if(!mask && length<=64)continue;
            P raw=get<P>(vector);if(!raw)return false;
            auto keep=[&](unsigned col){
                I value=get<I>(raw,8*U(col));
                if(!sparse::nonzero(value))return;
                b.columns.push_back(col);p.append(value);
            };
            while(mask)keep(sparse::take(mask));
            // The hint is never a limit on the native vector length.
            for(unsigned col=64;col<r.length;++col)keep(col);
            if(b.columns.size()>UINT32_MAX)return false;
        }
    }
    if(pos!=s.count || !p.seal() || !p.valid())return false;
    unsigned first=s.count;
    for(unsigned f=0;f<4;++f){
        auto& d=p.fields[f];totals.delta_words+=d.changed;
        if(f!=3 && d.changed)first=std::min(first,d.ranges.front().first);
    }
    totals.suffix_rows+=s.count-first;totals.qual_changed+=p.fields[3].changed;
    if(mode==MaskCpu)p.cpu();
    if(mode==MaskCheck)p.calculate(b.reference,b.rounded);
    totals.original+=full;totals.dropped+=dropped;totals.zeros+=full-dropped-p.values;
    if(s.count>totals.largest)totals.largest=s.count;
    return true;
}
void seal(){
    auto& m=compact;
    const auto builders=m.work.builders.load();
    c.helpers+=builders;if(builders>1)++c.parallel;
    U rows=0,values=0;
    for(auto& b:m.parts){rows+=b.part.rows;values+=b.part.values;}
    m.rows=rows;m.values=values;
    auto full=m.original.load();
    c.pack_ns+=ns(m.started);
    if(!rows || !live(batch.gen) || batch.token!=batch.serial){
        complete(false);return;
    }
    c.omitted+=m.skipped.load();
    c.candidates+=full;c.trimmed+=m.dropped.load();c.zero+=m.zeros.load();
    c.dense_in+=offsetof(Input,state)+m.parts.size()*sizeof(State)+rows*sizeof(Row)+full*sizeof(I);
    c.dense_out+=rows*sizeof(Prefix)+full*sizeof(I);
    ++c.packs;c.rows+=rows;c.values+=values;peak(c.peak,rows);
    if(mode==MaskCpu)complete(true);
    else SetEvent(batch.wake);
}
void help(unsigned id){
    bool joined=false;
    unsigned first;
    while(compact.work.claim(id,first)){
        if(!joined){++compact.work.builders;joined=true;}
        Counts totals;
        for(unsigned j=first;j<first+sparse::Work::chunk && j<compact.parts.size();++j){
            bool ok=false;
            try {ok=gather(j,totals);}catch(...){++c.alloc_failed;}
            if(!ok){
                auto& b=compact.parts[j];
                b.state.count=b.part.rows=b.part.values=0;
                ++totals.skipped;
            }
        }
        c.spans+=totals.spans;c.type_hits+=totals.type_hits;c.read_rows+=totals.read_rows;
        c.delta_words+=totals.delta_words;c.suffix_rows+=totals.suffix_rows;c.qual_changed+=totals.qual_changed;
        compact.original+=totals.original;compact.dropped+=totals.dropped;
        compact.zeros+=totals.zeros;compact.skipped+=totals.skipped;peak(c.state_peak,totals.largest);
        if(compact.work.finish()){seal();return;}
    }
}
bool verify_sparse(){
    for(const auto& b:compact.parts){
        const auto& p=b.part;
        if(!p.rows)continue;
        if(std::memcmp(b.reference.data(),p.prefix.data(),sizeof(Prefix)*p.rows) ||
           (p.values && std::memcmp(b.rounded.data(),p.rounded.data(),sizeof(I)*p.values)))return false;
    }
    return true;
}
DWORD resident_service(){
    bank::Resident a;
    if(!a.init(ordinal,copy)){error=a.device.d.error?a.device.d.error:-10;return 1;}
    luid=a.device.luid;mapping=a.device.mapped;online=true;
    for(;;){
        WaitForSingleObject(batch.wake,INFINITE);
        auto t=now();
        bool ok=false;
        try {ok=a.run(compact.parts,batch.gen);}catch(...){++c.alloc_failed;}
        c.driver_ns+=ns(t);
        if(!ok)error=a.device.d.error?a.device.d.error:-12;
        else{
            const auto& stats=a.stats;
            if(stats.jobs){++c.waves;if(compact.rows>4096)++c.wide;}
            else ++c.cached;
            c.sent_states+=stats.jobs;c.bytes_in+=stats.bytes_in;c.bytes_out+=stats.bytes_out;
            c.run_count+=stats.runs;
            c.saved_in+=stats.saved_in;c.saved_out+=stats.saved_out;
            c.patched+=stats.patched;c.reused+=stats.reused;c.retained+=stats.retained;
            c.skipped_jobs+=stats.skipped;c.growth+=stats.growth;peak(c.device_peak,stats.allocated);
            if(mode==MaskCheck && !verify_sparse()){++c.mismatch;error=-13;ok=false;}
        }
        complete(ok);
        if(!ok)return 1;
    }
}

DWORD WINAPI service(void*){
    if(masked())return resident_service();
    Adapter a;
    if(!a.init(ordinal,copy)){
        error=a.device.d.error?a.device.d.error:-10;return 1;
    }
    std::unique_ptr<Output> check;
    if(mode==Check){
        check.reset(new(std::nothrow) Output);
        if(!check){error=-11;return 1;}
    }
    luid=a.device.luid;mapping=a.device.mapped;
    batch.in=&a.input();batch.out=&a.output();
    online=true;
    for(;;){
        WaitForSingleObject(batch.wake,INFINITE);
        auto& in=a.input();const auto& out=a.output();
        auto t=now();
        bool ok=a.run();
        c.driver_ns+=ns(t);
        if(!ok)error=a.device.d.error?a.device.d.error:-12;
        else{
            ++c.waves;if(in.rows>4096)++c.wide;
            c.bytes_in+=in.bytes();c.bytes_out+=Output::bytes(in);
            if(check){
                cpu(in,*check);
                if(std::memcmp(check->sum,out.sum,in.rows*sizeof(Prefix)) ||
                   std::memcmp(check->rounded,out.rounded,in.values*sizeof(I))){
                    ++c.mismatch;error=-13;ok=false;
                }
            }
        }
        complete(ok);
        if(!ok)return 1;
    }
}
void begin(P* list,unsigned n,U gen,unsigned id){
    auto was=batch.started.load();
    if(was>=id || !batch.started.compare_exchange_strong(was,id))return;
    auto v=batch.lease.begin(gen,id);
    if(!v){++c.stale;return;}
    ResetEvent(batch.done);
    batch.list=list;batch.serial=id;batch.gen=gen;batch.version=v;
    U t=now();
    if(masked()){
        compact.started=t;
        bool ready=false;
        try {ready=directory(list,n,gen);}catch(...){++c.alloc_failed;}
        if(!ready || !live(gen) || batch.token!=id){complete(false);return;}
        c.directory_ns+=ns(t);
        compact.work.open(id,n);
        return;
    }
    if(!pack(list,n) || !live(gen) || batch.token!=id){complete(false);return;}
    c.pack_ns+=ns(t);++c.packs;c.rows+=batch.in->rows;c.values+=batch.in->values;
    peak(c.peak,batch.in->rows);
    if(mode==Cpu){
        cpu(*batch.in,*batch.out);complete(true);
    }else SetEvent(batch.wake);
}

struct Shard {
    U gen;
    unsigned serial,first,last;
    P* list;
    bool acquired;
};
thread_local Shard* current{};
U WINAPI invoke(P fn,P context,P span,P extra){
    const U gen=session_reset::generation();
    if(!live(gen) || !fn || !span || current)return execute(fn,context,span,extra);
    auto list=get<P*>(fn,16);U end=get<U>(fn,24);
    auto first=get<unsigned>(span),last=get<unsigned>(span,4);
    if(!list || end<=U(list) || (end-U(list))%8 || (end-U(list))/8>(masked()?unsigned(INT32_MAX):max_states) ||
       first>=last || last>(end-U(list))/8)return execute(fn,context,span,extra);
    auto n=unsigned((end-U(list))/8);
    ++c.ranges;
    Shard shard{gen,batch.token.load(),first,last,list,false};
    if(mode!=Local && shard.serial){
        begin(list,n,gen,shard.serial);
        if(masked()){
            auto t=now();
            while((compact.work.available.load()>>32)!=shard.serial &&
                  batch.finished.load()!=shard.serial && live(gen) && batch.token==shard.serial){
                if(ns(t)>=1000000)break;
                YieldProcessor();
            }
            help(shard.serial);
        }
        // One CUDA event per complete input. Shards share its publication;
        // no row or state ever makes a CUDA call or waits for another row.
        if(batch.finished.load()!=shard.serial){
            auto t=now();++c.waits;
            while(batch.finished.load()!=shard.serial && live(gen) && batch.token==shard.serial){
                if(ns(t)>=20000000){++c.timeouts;break;}
                if(WaitForSingleObject(batch.done,1)==WAIT_OBJECT_0)SwitchToThread();
            }
            c.wait_ns+=ns(t);
        }
        U version{};
        if(batch.finished.load()==shard.serial && batch.lease.acquire(gen,shard.serial,version)){
            if(batch.list==list && (masked()?compact.parts.size():batch.in->states)==n)shard.acquired=true;
            else batch.lease.release();
        }
    }
    current=&shard;
    auto result=execute(fn,context,span,extra);
    current=nullptr;
    if(shard.acquired)batch.lease.release();
    return result;
}
struct Cursor {
    P state,stats,pop;
    unsigned next,end;
    bool aligned;
    I category[3],type[types],pos,neg;
    const Row* row;
    U seen,prefix,vectors,classified,selected,rounded,invalid,checked,repair;
    U pending,mask,observed;
    P dest[5],vector;
    I answer[5],expected[types];
    unsigned width;
    Compact::Node* node;
    std::vector<I> large_type,large_expected;
    std::vector<unsigned char> selected_bits,observed_bits;
};
thread_local Cursor* cursor{};
U WINAPI state_update(P st){
    auto sh=current;
    if(!sh || !st || cursor || __builtin_return_address(0)!=image+0xe39f7c ||
       sh->first>=sh->last || sh->list[sh->first]!=st || !live(sh->gen))return update(st);
    auto index=sh->first++;
    Cursor z{};z.state=st;z.stats=st+0x1238;
    if(sh->acquired && sh->serial==batch.token){
        if(masked())z.node=&compact.parts[index];
        auto& s=z.node?z.node->state:batch.in->state[index];
        z.next=s.first;z.end=z.next+s.count;z.aligned=s.count && s.id==get<unsigned>(st,8);
        if(z.aligned && s.columns>types){
            try {z.large_type.resize(s.columns);}
            catch(...){z.aligned=false;++c.alloc_failed;}
        }
    }
    cursor=&z;
    U result=update(st);
    cursor=nullptr;
    ++c.states;c.seen+=z.seen;c.prefix+=z.prefix;c.vectors+=z.vectors;
    c.classified+=z.classified;c.selected+=z.selected;c.rounded+=z.rounded;
    c.invalid+=z.invalid;c.checked+=z.checked;
    if(masked())c.repair+=z.repair;
    return result;
}
void mismatch(int code){++c.mismatch;error=code;}
bool prefix(Cursor& z,Registers& r){
    ++z.seen;z.pop=P(r.r12);z.row=nullptr;
    if(!z.aligned || z.next>=z.end)return false;
    auto i=z.next++;auto& a=z.node?z.node->row[i]:batch.in->row[i];
    auto t=r.rdi,k=r.rdx;
    auto x=get<P>(z.stats,0xd0),y=get<P>(z.stats,0xe8);
    if(!x || !y || x==y || (t>=types && t>=z.large_type.size()) || k>=3 || t>=get<unsigned>(z.stats,0xdc) ||
       k>=get<unsigned>(z.stats,0xf4) ||
       !matches(a,get<unsigned>(z.pop,8),unsigned(t),unsigned(k),I(r.r13),get<I>(z.pop,0x38))){
        ++z.invalid;z.aligned=false;return false;
    }
    z.row=&a;
    if(masked())compact.hints.remember(a.id,0);
    auto& by_type=t<types?z.type[t]:z.large_type[t];
    auto p=z.node?z.node->part.prefix[i]:batch.out->sum[i];
    z.dest[0]=z.stats+8+k*8;z.dest[1]=z.stats+32;z.dest[2]=z.stats+40;
    z.dest[3]=x+8*t;z.dest[4]=y+8*k;
    // Check the whole old prefix before making the first store. A missed
    // row, changed length or intervening write invalidates this suffix.
    if(get<I>(z.dest[0])!=z.category[k] || get<I>(z.dest[1])!=z.neg || get<I>(z.dest[2])!=z.pos ||
       get<I>(z.dest[3])!=by_type || get<I>(z.dest[4])!=z.category[k]){
        ++z.invalid;z.aligned=false;return false;
    }
    z.answer[0]=z.category[k]=p.category;z.answer[1]=z.neg=p.negative;
    z.answer[2]=z.pos=p.positive;z.answer[3]=by_type=p.type;z.answer[4]=p.category;
    if(audit()){z.pending=r.sp;return false;}
    if(!live(current->gen) || current->serial!=batch.token)return false;
    for(unsigned j=0;j<5;j++)put(z.dest[j],z.answer[j]);
    auto b=P(r.rbp);
    put(b+0x6f,get<unsigned>(z.pop,0x48));put(b-1,r.rdx);put(b-0x19,U(0));
    r.r9=r.rbp+0x6f;r.r15=0;
    ++z.prefix;
    return true;
}
// Called only after the real qualification branch, page lookup and length
// comparison. Keep the same-type exception separate from all other types.
bool vector(Cursor& z,Registers& r){
    if(masked() && (r.r15 || r.rbx))return false;
    ++z.vectors;
    P pop=P(r.r12),v=P(r.rsi),defs=P(r.r13);
    const auto n=unsigned(r.rdi);
    if(!n || n>INT32_MAX || (!masked() && n>types) || r.rdi!=n || r.r15 || r.rbx || !v || !defs || !pop ||
       n!=get<unsigned>(v,12) || n!=get<unsigned>(z.stats,0x124) ||
       n!=get<unsigned>(defs,0x8c) || !get<P>(image,0x5cac5b8) || !get<P>(image,0x5c3fa90))return false;
    auto list=get<P*>(defs,0x80);
    auto src=get<P>(v),dst=get<P>(z.stats,0x118),own=get<P>(pop,16);
    if(!src || !dst || !list || !own || (U(src)<U(dst)+8*U(n) && U(dst)<U(src)+8*U(n)))return false;
    auto job_id=get<unsigned>(pop,0x44),st_id=get<unsigned>(pop,0x40);
    auto job=reinterpret_cast<Resolve>(image+0x98bb30)(&job_id);
    auto st=reinterpret_cast<Resolve>(image+0x735760)(&st_id);
    if(!job || st!=z.state || get<unsigned>(st,8)!=st_id || !get<P>(job,0xf0))return false;
    auto kind=get<P>(get<P>(job,0xf0),0x168);
    if(!kind)return false;
    auto cutoff=threshold(get<I>(job,0x138),get<I>(st,0x12c8),get<I>(own,0x80));
    bool same_bit=get<B>(kind,0x40)&64;
    auto row=z.row;
    bool packed=row && pop==z.pop && row->length==n && current->serial==batch.token &&
        row->id==get<unsigned>(pop,8);
    if(packed && !masked())packed=!std::memcmp(src,batch.in->x+row->first,8*n);
    unsigned offset=packed?row->first:0,limit=0;
    if(packed && z.node)limit=z.next<z.end?z.node->row[z.next].first:z.node->part.values;
    I* expected=z.expected;
    if(n>types){
        try {
            z.large_expected.resize(n);expected=z.large_expected.data();
            z.selected_bits.assign(n,0);z.observed_bits.assign(n,0);
        }catch(...){++c.alloc_failed;return false;}
    }
    U mask=0;unsigned count=0;
    for(unsigned j=0;j<n;j++){
        if(!list[j])return false;
        I value=get<I>(dst,8*U(j));
        bool included=offset<limit && z.node->columns[offset]==j;
        if(allowed(own==list[j],same_bit,cutoff,get<I>(list[j],0x80))){
            if(j<types)mask|=U(1)<<j;
            if(n>types)z.selected_bits[j]=1;
            ++count;
            I raw=get<I>(src,8*U(j)),delta{};
            if(masked()){
                if(sparse::nonzero(raw)){
                    if(included && z.node->part.use(offset,raw,delta))
                        ++z.rounded;
                    else{++z.repair;delta=round_100k(raw);}
                }
            }else delta=packed?batch.out->rounded[row->first+j]:round_100k(raw);
            value=plus(value,delta);
        }
        offset+=included;
        expected[j]=value;
    }
    z.classified+=n;z.selected+=count;
    if(masked()){
        if(packed)compact.hints.remember(get<unsigned>(pop,8),mask);
    }else if(packed)z.rounded+=count;
    if(audit()){
        z.pending=r.sp;z.vector=dst;z.mask=mask;z.observed=0;z.width=n;
        return false;
    }
    if(!live(current->gen) || current->serial!=batch.token)return false;
    for(unsigned j=0;j<n;j++)if(n>types?z.selected_bits[j]:(mask&(U(1)<<j)))put(dst+8*U(j),expected[j]);
    r.rbx=8*n;r.r15=n;r.rdi=get<U>(P(r.rbp),7);
    return true;
}
} // namespace

int boundary(unsigned cut,Registers& r,unsigned after) noexcept{
    auto z=cursor;
    if(!z || P(r.r14)!=z->stats || r.rbp!=r.sp+0x49 ||
       get<P>(P(r.sp),0xa8)!=image+0xdcde1f || !live(current->gen))return 0;
    if(after){
        if(z->pending!=r.sp)return 0;
        z->pending=0;
        if(cut==3){
            for(unsigned j=0;j<5;j++)if(get<I>(z->dest[j])!=z->answer[j]){mismatch(-20);return 0;}
            ++z->checked;
        }else if(cut==14){
            bool large=z->width>types;
            if(z->observed!=z->mask || (large && z->observed_bits!=z->selected_bits) ||
               std::memcmp(z->vector,large?z->large_expected.data():z->expected,8*U(z->width)))mismatch(-21);
        }
        return 0;
    }
    if(cut==11){
        if(z->pending==r.sp){
            if(r.r15<types)z->observed|=U(1)<<r.r15;
            if(z->width>types && r.r15<z->width)z->observed_bits[r.r15]=1;
        }
        return 0;
    }
    if(cut==3)return prefix(*z,r);
    if(cut==14)return vector(*z,r);
    return 0;
}

bool prepare(P base,unsigned option,unsigned mask,unsigned device,bool force_copy) noexcept{
    if(mask!=4 || option<Check || option>MaskGpu ||
       (force_copy && (option==Local || option==Cpu || option==MaskCpu)))return false;
    LARGE_INTEGER hz{};
    if(!QueryPerformanceFrequency(&hz) || hz.QuadPart<=0)return false;
    frequency=U(hz.QuadPart);image=base;mode=Mode(option);ordinal=device;copy=force_copy;
    for(auto& s:signatures)if(std::memcmp(base+s.rva,s.bytes,24))return false;
    auto attach=[&](unsigned off,auto hook,auto& original){
        return MH_CreateHook(base+off,reinterpret_cast<void*>(hook),reinterpret_cast<void**>(&original))==MH_OK;
    };
    v3_dual_resume[3]=base+0xe959b1;v3_dual_resume[14]=base+0xe95fcf;
    return attach(0xe06950,issue,setup) && attach(0xe39f40,invoke,execute) &&
        attach(0xdcdd60,state_update,update) &&
        (mode==Local || attach(0xe9593d,dual_3,v3_dual_original[3])) &&
        attach(0xe95f60,dual_14,v3_dual_original[14]) &&
        (!audit() || (attach(0xe959b1,dual_end_3,v3_dual_finish[3]) &&
         attach(0xe95fb4,dual_11,v3_dual_original[11]) &&
         attach(0xe95fcf,dual_end_14,v3_dual_finish[14])));
}
void start() noexcept{
    if(mode==Local){online=true;return;}
    batch.done=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(!batch.done){error=-1;return;}
    if(mode==MaskCpu){online=true;return;}
    if(mode==Cpu){
        batch.in=new(std::nothrow) Input;batch.out=new(std::nothrow) Output;
        if(!batch.in || !batch.out){error=-2;return;}
        online=true;return;
    }
    batch.wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!batch.wake){error=-3;return;}
    auto thread=CreateThread(nullptr,0,service,nullptr,0,nullptr);
    if(!thread)error=-4;else CloseHandle(thread);
}
void report(void* file) noexcept{
    char line[2048];
    int n=std::snprintf(line,sizeof(line),
        "ms=%llu pid=%lu mode=%u mask=4 ordinal=%u uses_mapping=%llu active=%u fail=%d luid=%llu"
        " setup=%llu ranges=%llu states=%llu omitted=%llu packs=%llu rows=%llu values=%llu"
        " waves=%llu wide=%llu peak=%llu state_peak=%llu waits=%llu timeouts=%llu pack_ns=%llu"
        " driver_ns=%llu wait_ns=%llu bytes_in=%llu bytes_out=%llu stale=%llu seen=%llu prefix=%llu"
        " vectors=%llu classified=%llu selected=%llu rounded=%llu invalid=%llu checked=%llu mismatch=%llu",
        GetTickCount64(),GetCurrentProcessId(),unsigned(mode),ordinal,mapping.load(),unsigned(online.load()),
        error.load(),luid.load(),
        c.setup.load(),c.ranges.load(),c.states.load(),c.omitted.load(),c.packs.load(),c.rows.load(),c.values.load(),
        c.waves.load(),c.wide.load(),c.peak.load(),c.state_peak.load(),c.waits.load(),c.timeouts.load(),c.pack_ns.load(),
        c.driver_ns.load(),c.wait_ns.load(),c.bytes_in.load(),c.bytes_out.load(),c.stale.load(),c.seen.load(),c.prefix.load(),
        c.vectors.load(),c.classified.load(),c.selected.load(),c.rounded.load(),c.invalid.load(),c.checked.load(),c.mismatch.load());
    if(masked() && n>0 && unsigned(n)<sizeof(line)){
        n+=std::snprintf(line+n,sizeof(line)-n,
            " candidates=%llu trimmed=%llu zero=%llu repair=%llu helpers=%llu parallel=%llu"
            " directory_ns=%llu dense_in=%llu dense_out=%llu sent_states=%llu"
            " cached=%llu patched=%llu reused=%llu retained=%llu skipped_jobs=%llu"
            " growth=%llu device_peak=%llu alloc_failed=%llu saved_in=%llu saved_out=%llu"
            " delta_words=%llu run_count=%llu spans=%llu type_hits=%llu read_rows=%llu"
            " suffix_rows=%llu qual_changed=%llu",
            c.candidates.load(),c.trimmed.load(),c.zero.load(),c.repair.load(),c.helpers.load(),
            c.parallel.load(),c.directory_ns.load(),c.dense_in.load(),c.dense_out.load(),c.sent_states.load(),
            c.cached.load(),c.patched.load(),c.reused.load(),c.retained.load(),c.skipped_jobs.load(),
            c.growth.load(),c.device_peak.load(),c.alloc_failed.load(),c.saved_in.load(),c.saved_out.load(),
            c.delta_words.load(),c.run_count.load(),c.spans.load(),c.type_hits.load(),c.read_rows.load(),
            c.suffix_rows.load(),c.qual_changed.load());
    }
    if(n<=0 || unsigned(n)>=sizeof(line)-1)return;
    line[n++]='\n';DWORD written{};
    if(!WriteFile(file,line,n,&written,nullptr) || written!=unsigned(n))error=-5;
}
} // namespace v3::census
