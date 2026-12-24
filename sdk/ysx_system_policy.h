#pragma once
// P2 policy engine. Pure decisions, no game writes or save ownership.
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace ysx::systems {
using Keys = std::set<std::string>;
enum class Policy { inherit, deny_external, allow_list };
enum class Reason { allowed, provider, user, context, denied, locked, stale };
struct Ability {
    std::string owner, key, category;
    bool ready=true, enabled=true, requires_unlock=true;
    std::string identity() const {return owner+"/"+key;}
};
struct Rule {
    std::string owner;
    Policy policy=Policy::inherit;
    Keys allow, deny, deny_categories, grants, required;
    bool permits(const Ability& a) const {
        if (deny.count(a.identity()) || deny_categories.count(a.category)) return false;
        switch(policy){
        case Policy::deny_external: return owner==a.owner;
        case Policy::allow_list: return allow.count(a.identity())!=0;
        case Policy::inherit: return true;
        }
        return false;
    }
};
struct Token {
    uint64_t session, generation;
    bool operator==(Token b) const {return session==b.session && generation==b.generation;}
};
struct Decision {
    Reason reason;
    bool temporary=false;
    bool allowed() const {return reason==Reason::allowed;}
};
class Context {
    Token instance{};
    Rule scene;
    bool active=false;
    std::map<std::string,Rule> zones;
    Keys running;
public:
    // All transitions run on the owner thread. Each returned key requires
    // one provider cleanup before the next input can be processed.
    Keys reset(){
        active=false;
        ++instance.generation;
        zones.clear();
        scene={};
        return std::exchange(running,Keys{});
    }
    Token enter(uint64_t session,Rule rule){
        if(active)return {}; // reset and release previous effects first
        ++instance.generation;
        instance.session=session;
        scene=std::move(rule);
        active=true;
        return instance;
    }
    bool update(Token t,const std::string& id,const Rule* rule){
        if(!active || !(t==instance) || id.empty())return false;
        if(rule)zones.insert_or_assign(id,*rule);
        else zones.erase(id);
        return true;
    }
    Decision resolve(Token t,const Ability& a,bool unlocked,bool playable=true) const {
        if(!active || !(t==instance))return {Reason::stale};
        if(!a.ready)return {Reason::provider};
        if(!a.enabled)return {Reason::user};
        if(!playable)return {Reason::context};
        if(!scene.permits(a))return {Reason::denied};
        bool granted=scene.grants.count(a.identity())!=0;
        for(auto& kv:zones){
            if(!kv.second.permits(a))return {Reason::denied};
            granted|=kv.second.grants.count(a.identity())!=0;
        }
        if(unlocked || !a.requires_unlock)return {Reason::allowed};
        return granted?Decision{Reason::allowed,true}:Decision{Reason::locked};
    }
    bool start(Token t,const Ability& a,bool unlocked,bool playable){
        return resolve(t,a,unlocked,playable).allowed() && running.insert(a.identity()).second;
    }
    bool stop(Token t,const std::string& key){
        return t==instance && running.erase(key)!=0;
    }
    using Providers=std::map<std::string,Ability>;
    Keys revoke(Token t,const Providers& providers,const Keys& unlocked,bool playable){
        Keys ended;
        if(!(t==instance))return ended;
        for(auto it=running.begin();it!=running.end();){
            auto found=providers.find(*it);
            if(found==providers.end()||!resolve(t,found->second,unlocked.count(*it)!=0,playable).allowed()){
                ended.insert(*it);
                it=running.erase(it);
            }else ++it;
        }
        return ended;
    }
    Keys unmet(Token t,const Providers& providers,const Keys& unlocked) const {
        Keys required=scene.required,missing;
        for(auto& kv:zones)required.insert(kv.second.required.begin(),kv.second.required.end());
        for(auto& key:required){
            auto i=providers.find(key);
            if(i==providers.end()||!resolve(t,i->second,unlocked.count(key)!=0).allowed())missing.insert(key);
        }
        return missing;
    }
};
}
