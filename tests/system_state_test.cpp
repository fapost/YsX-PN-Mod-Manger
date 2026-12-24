#include "ysx_system_policy.h"
#include <cassert>
#include <cstdio>
using namespace ysx::systems;
int main(){
    Ability wall{"mod_test_arena","system.wall_run","movement.vertical"};
    auto key=wall.identity();
    Context::Providers providers{{key,wall}};
    Context c;
    const Keys bell{key};
    auto field=c.enter(1,{});
    assert(c.resolve(field,wall,false).reason==Reason::locked);
    assert(c.start(field,wall,true,true));
    Rule puzzle{"puzzle",Policy::deny_external};
    Rule training{"training",Policy::allow_list};
    training.allow=training.grants=training.required=bell;
    assert(c.update(field,"puzzle",&puzzle));
    assert(c.revoke(field,providers,bell,true)==bell);
    assert(c.revoke(field,providers,bell,true).empty());
    assert(c.update(field,"training",&training));
    assert(!c.start(field,wall,true,true));
    assert(c.unmet(field,providers,bell)==bell);
    assert(c.update(field,"puzzle",nullptr));
    assert(c.resolve(field,wall,false).temporary);
    assert(c.start(field,wall,false,true));
    assert(c.update(field,"training",nullptr));
    assert(c.revoke(field,providers,{},true)==bell);
    assert(c.reset().empty());
    auto trainingMap=c.enter(2,training);
    assert(!c.update(field,"old",&puzzle));
    assert(c.unmet(trainingMap,{},{} )==bell);
    assert(c.unmet(trainingMap,providers,{}).empty());
    assert(c.start(trainingMap,wall,false,true));
    assert(c.revoke(trainingMap,providers,{},false)==bell);
    assert(!c.start(trainingMap,wall,false,false));
    Rule deny;
    deny.deny_categories.insert("movement.vertical");
    assert(c.update(trainingMap,"ledge",&deny));
    assert(!c.resolve(trainingMap,wall,true).allowed());
    assert(c.update(trainingMap,"ledge",nullptr));
    wall.enabled=false;
    assert(!c.start(trainingMap,wall,true,true));
    wall.enabled=true;
    assert(c.start(trainingMap,wall,false,true));
    assert(c.reset()==bell);
    assert(c.reset().empty());
    auto again=c.enter(3,{});
    assert(!c.resolve(again,wall,false).allowed());
    assert(c.resolve(again,wall,true).allowed());
    assert(c.resolve(trainingMap,wall,true).reason==Reason::stale);
    puts("PASS system permission, overlapping zones, temporary unlock, required provider, reset and stale events");
}
