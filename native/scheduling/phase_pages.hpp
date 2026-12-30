#pragma once
#include "phase_columns.hpp"
#include <atomic>
#include <memory>
#include <new>

namespace v3::phase {
// Independent row and term watermarks. Only add pages, never relocate
// storage that a delayed reader could still reference.
struct PagePool {
    struct Rows {
        needs::Row row[rows];
        Sizes delta[rows];
        I total[rows];
    };
    struct Terms {needs::Item item[items];};
    struct Private {unsigned handle[rows];I reference[rows];};
    std::unique_ptr<Private> host[page_count-1];
    std::unique_ptr<Rows> cpu_rows[page_count-1];
    std::unique_ptr<Terms> cpu_items[page_count-1];
    Paged<unsigned,rows> handles{};
    std::atomic<U> requested_rows{},requested_items{};
    std::atomic<unsigned> nrows{rows},nitems{items};
    void request(unsigned n,unsigned m){
        requested_rows.fetch_add(n,std::memory_order_relaxed);
        requested_items.fetch_add(m,std::memory_order_relaxed);
    }
    void reset(){
        requested_rows=0;requested_items=0;
    }
    // Called by a single owner. The table entries for each page are
    // visible before the release-store of its updated capacity.
    template<class Allocate> bool grow(In& in,Out& out,Out& shadow,Allocate allocate){
        const U r=requested_rows.load(),m=requested_items.load();
        while(nrows.load()<r && nrows.load()<page_count*rows){
            const auto i=nrows.load()/rows-1;
            auto h=std::unique_ptr<Private>(new(std::nothrow) Private);
            if(!h)return false;
            Rows *p=nullptr,*d=nullptr;
            if(!allocate(cpu_rows[i],p,d))return false;
            host[i]=std::move(h);
            in.row.extra[i]={p->row,d->row};
            in.delta.extra[i]={p->delta,d->delta};
            handles.extra[i]={host[i]->handle,nullptr};
            out.total.extra[i]={p->total,d->total};
            if(&out!=&shadow)shadow.total.extra[i]={host[i]->reference,nullptr};
            nrows.store((i+2)*rows,std::memory_order_release);
        }
        while(nitems.load()<m && nitems.load()<page_count*items){
            const auto i=nitems.load()/items-1;
            Terms *p=nullptr,*d=nullptr;
            if(!allocate(cpu_items[i],p,d))return false;
            in.item.extra[i]={p->item,d->item};
            nitems.store((i+2)*items,std::memory_order_release);
        }
        return true;
    }
    bool grow_host(In& in,Out& out){
        return grow(in,out,out,[]<class T>(std::unique_ptr<T>& slot,T*& p,T*& device){
            slot.reset(new(std::nothrow) T);
            device=p=slot.get();
            return p!=nullptr;
        });
    }
};
}
