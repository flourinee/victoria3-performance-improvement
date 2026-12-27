// Build the same harness with -I<checkout>/native for each revision.
// No game calls. Synthetic queries/edits are explicitly separate from snapshot builds.
#include <economy/queue_eval_fast.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace q = v3::queue_eval_fast;
using Byte = unsigned char;
using Clock = std::chrono::steady_clock;
struct Row { Byte data[q::kQueueEntryStride]; };
struct Owner {
    alignas(16) Byte raw[0xd00]{};
    std::vector<Row> rows[2];
    std::vector<unsigned> investors;
    Byte* queue(unsigned k) { return raw + (k ? 0xba0 : 0xb28); }
    void bind() {
        for (unsigned k : {0u,1u}) {
            q::store_pod<const void*>(queue(k)+0x60, rows[k].data());
            q::store_pod<int>(queue(k)+0x6c, int(rows[k].size()));
        }
        q::store_pod<const void*>(raw+0x300, investors.data());
        q::store_pod<int>(raw+0x30c, int(investors.size()));
    }
};
struct Key { unsigned state; const void* type; };
Key key(const Row& row) {
    return {q::load_pod<unsigned>(row.data), q::load_pod<const void*>(row.data+8)};
}
static_assert(sizeof(Row)==q::kQueueEntryStride);
alignas(64) Byte types[8192][32];
q::QueueCountIndex queues;
q::MultiOwnerCountIndex owners;
volatile unsigned sink;

void require(bool ok) { if (!ok) throw std::runtime_error("fixture or differential check failed"); }

struct Fixture {
    std::vector<Owner> countries;
    unsigned items{}, active{}, segments{}, longest{}, edits{};
    explicit Fixture(const char* file) {
        std::ifstream f(file);
        std::string version;
        unsigned countries_n=0;
        f >> version >> countries_n;
        require(f && version=="V3Q1" && countries_n && countries_n<=4096);
        countries.resize(countries_n);
        for (auto& c : countries) {
            for (auto& seq : c.rows) {
                unsigned size=0;
                f >> size;
                require(f && size<=1000000-items);
                seq.resize(size);
                items+=size;
                longest=std::max(longest,size);
                unsigned last=0, t=0;
                bool have=false;
                for (auto& row : seq) {
                    unsigned sid=0, type=0, on=0;
                    f >> sid >> type >> on;
                    require(f && type<8192 && on<=1);
                    q::store_pod<unsigned>(row.data,sid);
                    q::store_pod<const void*>(row.data+8,types[type]);
                    row.data[0x40]=Byte(on);
                    if (on) {
                        ++active;
                        if (!have || last!=sid || t!=type) ++segments;
                        have=true; last=sid; t=type;
                    }
                }
                edits+=2*((size+15)/16);
            }
            c.bind();
        }
        f >> std::ws;
        require(f.eof() && items);
    }

    // One empty generation per country; government/private counts share their index.
    // Reference keys use the stored ordinal, not pointer hashing.
    template<bool Verify, bool Updates>
    unsigned round(unsigned epoch) {
        unsigned total=0;
        queues.reset_for_epoch(0,0);
        owners.reset_for_epoch(0,0);
        for (auto& c : countries) {
            ++epoch;
            bool built=false;
            require(owners.ensure_owner(epoch,1,c.raw,[](const unsigned*) -> const Byte* {return nullptr;},built));
            require(built);
            for (unsigned k : {0u,1u}) {
                auto* queue=c.queue(k);
                auto& seq=c.rows[k];
                require(queues.ensure_queue(epoch,1,queue,built) && built);
                if constexpr (Verify) {
                    using Counts=std::map<std::pair<unsigned,unsigned>,unsigned>;
                    Counts local, merged;
                    for (unsigned l : {0u,1u}) for (const auto& row:c.rows[l]) {
                        auto v=key(row);
                        auto id=std::pair(v.state,unsigned((std::uintptr_t(v.type)-std::uintptr_t(types))/32));
                        merged[id]+=row.data[0x40];
                        if (l==k) local[id]+=row.data[0x40];
                    }
                    for (auto [id,value]:local) {
                        require(queues.lookup_count(queue,id.first,types[id.second])==value);
                        require(owners.lookup_count(c.raw,id.first,types[id.second])==merged[id]);
                    }
                }
                total+=queues.map_used+owners.map_used;
                if constexpr (Updates) {
                    for (size_t j=0;j<seq.size();j+=16) {
                        const auto& row=seq[j];
                        auto v=key(row);
                        unsigned before=queues.lookup_count(queue,v.state,v.type);
                        unsigned all=owners.lookup_count(c.raw,v.state,v.type);
                        total+=before+all;
                        bool active_now=row.data[0x40]!=0;
                        for (bool make_active:{!active_now,active_now}) {
                            require(queues.apply_entry_flip(epoch,1,row.data,make_active));
                            require(owners.apply_entry_flip(epoch,1,row.data,make_active));
                            const unsigned change=(make_active==active_now)?0u:(make_active?1u:unsigned(-1));
                            unsigned now=queues.lookup_count(queue,v.state,v.type);
                            unsigned sum=owners.lookup_count(c.raw,v.state,v.type);
                            require(now==before+change && sum==all+change);
                            total+=now+sum;
                        }
                    }
                }
            }
        }
        return total;
    }
};

// Synthetic overlapping foreign ownership. Repeat the same span, then churn
// between addresses to expose both cache hits and misses. No timing inference
// about which pattern occurs in the game.
double ranges(bool churn) {
    std::array<Owner,16> all{};
    Owner root;
    for (unsigned i=0;i<all.size();i++) {
        all[i].rows[0].resize(32);
        for (auto& r:all[i].rows[0]) {
            q::store_pod<unsigned>(r.data,i);
            q::store_pod<const void*>(r.data+8,types[i]);
            r.data[64]=1;
        }
        all[i].bind();
        root.investors.insert(root.investors.end(),4,i);
    }
    root.bind();
    bool built=false;
    owners.reset_for_epoch(1,1);
    require(owners.ensure_owner(1,1,root.raw,[&](const unsigned* i){return all[*i].raw;},built));
    unsigned sum=0;
    const auto t=Clock::now();
    for(unsigned j=0;j<65536;j++) {
        const unsigned id=(churn?j:j/32)%all.size();
        const auto* row=all[id].rows[0][(churn?j/16:j)%32].data;
        require(owners.apply_entry_flip(1,1,row,false));
        require(owners.lookup_count(root.raw,id,types[id])==124);
        require(owners.apply_entry_flip(1,1,row,true));
        auto value=owners.lookup_count(root.raw,id,types[id]);
        require(value==128);
        sum+=value;
    }
    sink=sum;
    return std::chrono::duration<double,std::micro>(Clock::now()-t).count();
}

template<bool Updates>
double measure(Fixture& f, int reps) {
    unsigned check=0;
    const auto t=Clock::now();
    for(int i=0;i<reps;i++) check+=f.round<false,Updates>(unsigned(i));
    sink=check;
    return std::chrono::duration<double,std::micro>(Clock::now()-t).count()/reps;
}
}

int main(int argc,char** argv) try {
    if (argc!=6) throw std::runtime_error("pass exactly five .rows paths");
    for(int i=1;i<argc;i++) {
        Fixture f(argv[i]);
        unsigned checksum=f.round<true,true>(1);
        int reps=std::max(50,2000000/int(f.items));
        measure<true>(f,3);
        const double build=measure<false>(f,reps);
        const double mixed=measure<true>(f,reps);
        std::printf("%u,%u,%u,%u,%u,%u,%.6f,%.6f\n", f.items,f.active,f.segments,
                    f.longest,f.edits,checksum,build,mixed);
    }
    const auto local=ranges(false);
    const auto churn=ranges(true);
    std::printf("%.3f,%.3f\n",local,churn);
    return 0;
} catch (const std::exception& ex) {
    std::fprintf(stderr,"%s\n",ex.what());
    return 1;
}
