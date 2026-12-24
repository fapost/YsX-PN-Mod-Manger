#include "ysx_combat_preview.h"
#include <cassert>
#include <cstdio>
#ifdef COMPARE_BLUE
#include "blue_baseline.inc"
#endif
using namespace ysx::combat;
int main(){
    Preview sim;
    Contact h{1,10,2,0,20,true,true,false,true,.1f,.2f};
    sim.enter(1);
    auto other=h;other.source=11;other.blue=false;
    assert(sim.resolve(other)==Outcome::Native);
    auto restricted=h;restricted.flashAllowed=false;
    assert(sim.resolve(restricted)==Outcome::Miss&&!sim.state(20).critical);
    assert(sim.resolve(h)==Outcome::Miss);
    ++h.segment;
    assert(sim.resolve(h)==Outcome::Perfect);
    assert(sim.state(20).critical&&!sim.state(21).critical&&sim.state(10).speed==.15f);
    sim.tick(5,true);assert(sim.resolve(other)==Outcome::Immune);
    auto second=sim.grant(1,{11,20,10,8,.5f,true,false});
    sim.tick(4,false);
    assert(sim.state(10).speed==.5f&&!sim.state(20).critical&&sim.state(20).immunity);
    assert(sim.revoke(second)&&!sim.revoke(second)&&sim.state(10).speed==1);
    ++h.cast;h.manual=false;h.guard=true;
    assert(sim.resolve(h)==Outcome::Break&&sim.resolve(h)==Outcome::Miss);
    ++h.segment;h.guard=false;assert(sim.resolve(h)==Outcome::Hit);
    auto a=sim.grant(1,{10,20,10,8,.15f,true,true});
    auto b=sim.grant(1,{11,20,10,4,.5f,true,false});
    assert(sim.revoke(b)&&sim.state(10).speed==.15f);
    sim.enter(2);
    assert(!sim.revoke(a)&&sim.resolve(h)==Outcome::Native&&!sim.state(20).immunity);
    puts("PASS duplicate segments, actors, blocked reward, pause, effect stacking, stale scene");
#ifdef COMPARE_BLUE
    unsigned cases=0;
    for(bool guard:{false,true})for(bool manual:{false,true})
    for(float window:{0.f,.1f,.18f,.24f})
    for(float age:{0.f,.05f,.1f,.179998f,.18f,.24f,.3f}){
        baseline::Battle old{};
        old.track(20,manual,0,window);old.track(20,manual,age,window);old.arm(10);
        sim.enter(1);
        Contact c{1,10,2,0,20,true,manual,guard,true,age,window};
        for(int i=0;i<2;++i){
            assert(int(sim.resolve(c))==int(old.resolve(20,10,guard)));
            ++cases;
        }
    }
    printf("PASS %u original Blue contact comparisons\n",cases);
#endif
}
