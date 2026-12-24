#pragma once
// P3.1 shadow model. Never writes gameplay state. Time advances only on a
// battle tick. All IDs identify instances in one encounter, not actor types.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <tuple>
namespace ysx::combat {
using Id=uint64_t;
enum class Outcome {Native,Immune,Miss,Perfect,Break,Hit};
struct Contact {
    Id scene,source,cast,segment,target;
    bool blue,manual,guard,flashAllowed;
    float dodgeAge,parryWindow;
};
struct Effect {
    Id source,beneficiary,slowTarget;
    double seconds;
    float speed;
    bool immunity,critical;
};
struct State {
    float speed=1;
    bool immunity=false,critical=false;
};
class Preview {
    Id scene=0,serial=0;
    std::set<std::tuple<Id,Id,Id,Id>> received;
    std::map<Id,Effect> effects;
public:
    void enter(Id epoch){scene=epoch;received.clear();effects.clear();}
    Id grant(Id epoch,Effect e){
        if(!scene||epoch!=scene||!e.source||!e.beneficiary||!(e.seconds>0)||
           !std::isfinite(e.seconds)||!(e.speed>0&&e.speed<=1))return 0;
        effects.emplace(++serial,e);return serial;
    }
    bool revoke(Id handle){return effects.erase(handle)!=0;}
    void tick(double dt,bool paused){
        if(paused||!(dt>0)||!std::isfinite(dt))return;
        for(auto i=effects.begin();i!=effects.end();)
            if((i->second.seconds-=dt)<=1e-8)i=effects.erase(i);else ++i;
    }
    State state(Id actor)const{
        State result;
        if(!actor)return result;
        for(auto& kv:effects){
            const auto& e=kv.second;
            if(e.slowTarget==actor)result.speed=std::min(result.speed,e.speed);
            if(e.beneficiary==actor){
                result.immunity|=e.immunity;
                result.critical|=e.critical;
            }
        }
        return result;
    }
    Outcome resolve(const Contact& h){
        if(!scene||h.scene!=scene||!h.source||!h.target||!h.cast)return Outcome::Native;
        if(state(h.target).immunity)return Outcome::Immune;
        if(!h.blue)return Outcome::Native;
        if(!received.emplace(h.source,h.cast,h.segment,h.target).second)return Outcome::Miss;
        if(!h.manual)return h.guard?Outcome::Break:Outcome::Hit;
        if(!h.flashAllowed||!(h.dodgeAge>=0&&h.dodgeAge+1e-6f<h.parryWindow)||
           !std::isfinite(h.parryWindow))return Outcome::Miss;
        grant(scene,{h.source,h.target,h.source,4,.15f,true,true});
        return Outcome::Perfect;
    }
};
}
