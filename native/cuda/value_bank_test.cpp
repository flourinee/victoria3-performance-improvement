#include "value_bank.hpp"
#include <cassert>
#include <memory>
using namespace v3::value_study;
int main(){
    auto p=std::make_unique<Bank>();
    Patch change[16]{};
    Job j{},old{};
    Row r{};
    r.base.good=r.definition.id=11;
    r.definition.base=320000;
    r.base.access=25000;
    assert(evaluate(r.definition,r.base,{})==400000);
    p->begin();
    assert(p->add(r,old,change) && p->writes==1 && p->refresh);
    assert(p->add(r,j,change) && p->writes==1 && p->repeated[Trade]==1);
    r.base.owner+=slots;
    assert(p->add(r,j,change) && p->writes==2 && j.index!=old.index);
    r.base.owner=0;
    p->begin();
    assert(p->add(r,j,change) && j.index==old.index && p->retained[Trade]==1 && !p->refresh);
    r.base.kind=World;
    r.base.state.num=12;
    assert(p->add(r,j,change) && j.index!=old.index && evaluate(r.definition,r.base,{7,0})==19);
    r.base.kind=Investment;
    r.base.access=0;
    r.base.state={200000,100000};
    assert(p->add(r,j,change) && p->used[11]==7);
    assert(evaluate(r.definition,r.base,{0,100000})==100000);
    assert(evaluate(r.definition,r.base,{100000,0})==300000);
    assert(evaluate(r.definition,r.base,{0,-100000})==100000);
    r.definition.local=1;
    assert(!p->add(r,j,change));
    r.base.good=128;
    assert(!p->add(r,j,change));
}
