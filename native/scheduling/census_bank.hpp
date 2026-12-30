#pragma once
#include "census.hpp"

// Device ABI. Offsets for the two staging buffers are in 64-bit words.
// A state owns an independent device region, never an engine address.
namespace v3::census::bank {
enum Field:unsigned { Size=1, Balance=2, Kind=4, Qualification=8, Population=7 };
struct Run {unsigned first,count;};
struct Job {
    I* page;
    U src,dst;
    unsigned rows,values,columns,dirty;
    unsigned pitch,people,money,spare;
    // Zero for a dense field. An unchanged field has its dirty bit clear.
    unsigned runs[4];
};
static_assert(sizeof(Job)==72);
#ifdef __CUDACC__
#define CB_HD __host__ __device__
#else
#define CB_HD
#endif
// Low four flags indicate modified numeric columns. The next four
// describe lossless signed 32-bit inputs. Prefix flags are independent.
constexpr unsigned small_size=1u<<8,small_money=1u<<9,small_result=1u<<10;
CB_HD inline U join32(I a,I b){
    return unsigned(a)|(U(unsigned(b))<<32);
}
CB_HD inline I extract32(U value,unsigned lane){
    return I(std::int32_t(value>>(32*(lane&1))));
}
CB_HD inline U wire(U n,bool narrow){return narrow?(n+1)/2:n;}
CB_HD inline U prefix_words(const Job& j){
    return wire(2*U(j.rows-j.people),j.dirty&small_size)
         + wire(2*U(j.rows-j.money),j.dirty&small_money);
}
CB_HD inline Run decode(U bits){return {unsigned(bits),unsigned(bits>>32)};}
CB_HD inline void patch(const Job& j,const I* src,I* result,unsigned t,unsigned stride){
    auto pos=j.src;
    for(unsigned f=0;f<4;++f){
        if(!(j.dirty&(1u<<f)))continue;
        const bool small=j.dirty&(16u<<f);
        const bool narrow=j.dirty&small_result;
        auto q=result+j.dst+prefix_words(j);
        const U pitch=j.pitch;
        for(unsigned k=0;k<(j.runs[f]?j.runs[f]:1);++k){
            Run span=j.runs[f]?decode(U(src[pos++])):Run{0,f==3?j.values:j.rows};
            auto dest=j.page+U(f==3?7:f)*pitch+U(span.first)*(f==3?2:1);
            if(f==3){
                // Each lane owns a disjoint pair. A raw value's result has
                // no prefix dependency. No readback for unchanged intervals.
                for(U i=2*U(t);i<span.count;i+=2*U(stride)){
                    I first=small?extract32(U(src[pos+i/2]),0):src[pos+i];
                    auto a=round_100k(first);I b=0;
                    dest[2*i]=first;dest[2*i+1]=a;
                    if(i+1<span.count){
                        I second=small?extract32(U(src[pos+i/2]),1):src[pos+i+1];
                        b=round_100k(second);
                        dest[2*i+2]=second;dest[2*i+3]=b;
                    }
                    if(narrow)q[i/2]=I(join32(a,b));
                    else {q[i]=a;if(i+1<span.count)q[i+1]=b;}
                }
                q+=wire(span.count,narrow);
            }else if(small){
                for(U i=t;i<wire(span.count,true);i+=stride){
                    U pair=U(src[pos+i]);
                    dest[2*i]=extract32(pair,0);
                    if(2*i+1<span.count)dest[2*i+1]=extract32(pair,1);
                }
            }else for(U i=t;i<span.count;i+=stride)dest[i]=src[pos+i];
            pos+=wire(span.count,small);
        }
    }
}
// Keep the original population order. The last earlier occurrence of a
// type/category stores exactly the carry needed by its first changed row.
CB_HD inline void compute(const Job& j,unsigned t,unsigned stride){
    if(!(j.dirty&Population))return;
    const U n=j.rows,pitch=j.pitch;
    auto prefix=j.page+3*pitch;
    auto keys=j.page+2*pitch;
    for(U lane=t;lane<U(j.columns)+5;lane+=stride){
        const bool money=lane==3 || lane==4;
        const U start=money?j.money:j.people;
        if(start>=n)continue;
        const unsigned offset=money?unsigned(lane)-2:(lane<3?0:3);
        I acc=0;
        if(money){
            if(start)acc=prefix[4*(start-1)+offset];
        }else{
            for(U k=start;k;--k){
                auto v=U(keys[k-1]);
                if(lane==(v&255) || lane==(v>>8)+5){acc=prefix[4*(k-1)+offset];break;}
            }
        }
        for(U i=start;i<n;++i){
            I delta;
            if(money){
                I v=j.page[pitch+i];if(lane==3)v=I(0-U(v));
                delta=v>0?v:0;
            }else{
                U key=U(keys[i]);
                if(lane!=(key&255) && lane!=(key>>8)+5)continue;
                delta=j.page[i];
            }
            acc=plus(acc,delta);
            prefix[4*i+offset]=acc;
        }
    }
}
CB_HD inline void emit(const Job& j,I* result,unsigned t,unsigned stride){
    auto prefix=j.page+3*U(j.pitch);
    auto dst=result+j.dst;
    for(unsigned group=0;group<2;++group){
        const auto start=group?j.money:j.people;
        bool small=j.dirty&(group?small_money:small_size);
        for(U i=t;i<j.rows-start;i+=stride){
            auto a=prefix[4*(i+start)+(group?1:0)],b=prefix[4*(i+start)+(group?2:3)];
            if(small)dst[i]=I(join32(a,b));
            else {dst[2*i]=a;dst[2*i+1]=b;}
        }
        dst+=wire(2*U(j.rows-start),small);
    }
}
#undef CB_HD
} // namespace v3::census::bank
